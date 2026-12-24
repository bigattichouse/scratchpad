# Scratchpad OS-dev — Requirements & Decisions Log

Working log for the M1–M6 work in [os-dev-plan.md](os-dev-plan.md).
Started 2026-12-23 while the owner was away ("make best-practice / solid
design choices and log requirements; we'll review"). Everything here is
open for review; nothing is pushed.

## Scope

- Primary use case: boot a custom kernel/initramfs and reach the guest from
  the host over a serial text console or forwarded web/SSH ports, with no
  SSH-dependent tooling and optionally no guest network.
- `--gpu` / `enable_gpu` is QEMU's *emulated* virtio-gpu display device; it
  runs on the CPU and needs no host GPU.

## Requirements (EARS style)

Boot
- REQ-OSD-001 When `BootMode::Direct` is set, the adapter shall emit
  `-kernel <path>` and, if set, `-initrd <path>` and `-append <cmdline>`,
  each value as one argv entry.
- REQ-OSD-002 When direct boot is configured, validation shall reject a
  missing kernel or initrd file.
- REQ-OSD-003 When `BootMode::Iso` is set, the adapter shall attach the ISO
  as a read-only CD-ROM and emit `-boot d`.
- REQ-OSD-004 When `BootMode::Disk` is set and no OS-dev field is used, the
  adapter shall emit the same flags as before, except for the security
  fixes in REQ-OSD-020 and REQ-OSD-021.
- REQ-OSD-005 Validation shall reject UEFI vars without UEFI code, and a
  BIOS together with UEFI code.

Storage
- REQ-OSD-010 The adapter shall attach each extra disk on its interface
  (virtio, ide, nvme, sata, usb), adding the controller (AHCI, xHCI) once,
  before its devices.
- REQ-OSD-011 An NVMe disk shall always get a serial (its id when unset).
- REQ-OSD-012 Validation shall reject duplicate disk ids, missing disk
  files, more than 6 SATA disks, and snapshot on an ISO.

Network
- REQ-OSD-020 Host-side forwards (SSH, VNC, custom) shall bind to
  127.0.0.1 unless the caller names another address.
- REQ-OSD-021 When the network mode is `None`, the adapter shall emit
  `-nic none` (the previous `-netdev none` is rejected by QEMU).
- REQ-OSD-022 When the mode is `UserRestricted`, the adapter shall emit
  `restrict=on` so the guest has no outbound access but host forwards work.
- REQ-OSD-023 Validation shall reject port forwards when networking is off.

Channels and serial
- REQ-OSD-030 Validation shall reject a vsock guest CID below 3 and more
  than one vsock device.
- REQ-OSD-031 The adapter shall emit one `virtio-serial-pci` bus and one
  `virtserialport` per virtio-serial channel.
- REQ-OSD-032 Validation shall reject virtio-serial names outside
  `[A-Za-z0-9._-]` and duplicate names.
- REQ-OSD-033 Before launch, the adapter shall report a vsock channel when
  `/dev/vhost-vsock` is missing, and a client-mode virtio-serial channel
  whose socket does not exist.
- REQ-OSD-034 Serial modes none/stdio/mon:stdio/file/unix/tcp shall map to
  `-serial`; TCP serial binds to 127.0.0.1 by default.

Process safety
- REQ-OSD-040 The adapter shall run helper programs (qemu-img, QEMU
  version probe) with argv vectors, never through a shell.
- REQ-OSD-041 Host paths embedded in QEMU option lists shall have ','
  escaped as ',,'. Paths in the legacy `-serial` syntax, which has no
  escape, shall be rejected if they contain ','.
- REQ-OSD-042 `extra_args` shall be appended last, verbatim.

Lifecycle (M4)
- REQ-OSD-050 When SSH is disabled, `start_vm` shall not open SSH, and shall
  report Running once QEMU has stayed alive for the startup window and, if a
  serial ready pattern is set, the serial log has matched it.
- REQ-OSD-051 When QEMU exits during startup, `start_vm` shall fail with
  `VMStartupFailed`, naming the exit code and the QEMU log if one was set.
- REQ-OSD-052 `execute_command`/`copy_*` on an SSH-less VM shall fail with a
  message that points at the serial console or a virtio channel.
- REQ-OSD-053 `stop_vm` shall stop QEMU with SIGTERM, then SIGKILL after a
  grace period, without SSH.
- REQ-OSD-054 An SSH-less VM shall not be allocated an SSH port.
- REQ-OSD-055 KVM shall be selected only when `/dev/kvm` is accessible.

CLI (M5)
- REQ-OSD-060 `scratchpad boot` shall run QEMU in the foreground with the
  serial console on the terminal by default.
- REQ-OSD-061 Without `--net` or `--port-fwd`, the guest shall have no
  network device. With only `--port-fwd`, the mode shall be restricted.
- REQ-OSD-062 `--dry-run` shall print exactly one line on stdout: the
  shell-quoted QEMU command. Diagnostics go to stderr.
- REQ-OSD-063 Validation shall reject AF_UNIX socket paths over 107 bytes.

Relay
- REQ-OSD-070 `vsock-unix-relay` shall create listening Unix sockets with
  mode 0600 and shall not replace a path that is not a socket.
- REQ-OSD-071 The relay shall propagate half-close and survive a peer that
  closes early (no SIGPIPE).

## Decisions

D-01 **Fix `-netdev none`.** It fails at QEMU startup ("Parameter 'id' is
missing"); `-nic none` is the working form. Found while checking flags.

D-02 **Loopback binds for existing SSH/VNC forwards too.** The design said
"identical flags to today" *and* "bind 127.0.0.1 by default". Security wins
(security by default): `hostfwd=tcp::P-:22` listened on every interface,
exposing a fresh VM's SSH to the LAN. Local SSH is unaffected. VNC also now
listens on 127.0.0.1.

D-03 **The library never launched QEMU.** `QemuProcess::start()/stop()` are
placeholders and `VMManagerImpl` built `QemuProcess` with PID 0, which the
constructor rejects — so `start_vm` always threw. `QemuOptions` also never
received the allocated SSH port. M4 therefore adds real spawning:
`QemuAdapter::launch` (posix_spawnp, stdin `/dev/null`, output to a 0600 log
or `/dev/null`), `is_process_alive` (waitpid WNOHANG), `terminate` (SIGTERM,
grace, SIGKILL, reap). `IMPLEMENTATION_STATUS.md` claimed spawning existed;
corrected there.

D-04 **The adapter builds without QEMU installed.** Capability detection no
longer throws; a missing binary is reported by `is_qemu_available()` (still
checked by `VMManagerImpl`) and when building a command line.
`QemuOptions::qemu_executable` overrides detection, which lets argv tests
run in the gcc-15 CI container that has no QEMU.

D-05 **`build_command_line` stays pure.** Host checks (vsock device, socket
existence) live in `check_launch_requirements()`, so `--dry-run` works on
any machine and still prints the exact argv.

D-06 **Non-x86_64 architectures are rejected by validation** for now (plan
decision 2), rather than emitting untested `qemu-system-aarch64` lines.

D-07 **Audio uses intel-hda + hda-duplex on a null audiodev.** intel-hda is
the most widely supported guest audio target for driver testing;
the null backend keeps CI and headless hosts silent.

D-08 **qemu-img output is parsed with nlohmann::json** (already a
dependency) instead of substring matching.

D-09 **SSH port 0 is allowed only when SSH is disabled.** An existing test
requires `set_network_configuration` to reject port 0; an SSH-less VM has
no port, so the rule became "0 means none, only without SSH".

D-10 **`scratchpad boot` execs QEMU** instead of managing it through
`VMManager`. The C++ CLI keeps VMs in memory per process (a later
`scratchpad start` cannot find them), so a foreground boot is the honest
model; exec gives QEMU the terminal and signals directly. Background,
managed boots are available through the library (`CreateParams::configuration`).
The serial `ready_pattern` is a library feature, not a CLI flag, for the
same reason.

D-11 **`boot` requires `--kernel` or `--iso`.** Disk-image boots stay with
`create`/`start`. A `--disk` value cannot contain ',' (use the library API).

D-12 **Logs moved to stderr; `-q`/`-v` apply before services start.** Needed
for REQ-OSD-062, and it also keeps `create`'s printed VM ID clean.

D-13 **Monitor threads wake on shutdown** (condition variable instead of
sleep). `VMManager` waited out a 5 s poll and `ResourceManager` 10 s, so
every CLI command took ~10 s to exit; now ~20 ms.

D-14 **Relay endpoints are generic** (`unix:` or `vsock:` on either side)
rather than a fixed vsock→unix direction. This covers guest→host services
(e.g. a local inference or RPC service) and host→guest services (e.g. SSH over vsock with no guest
network), and makes the full listen→connect path testable over AF_UNIX on
hosts without vsock loopback.

## Verification (2026-12-23, this machine)

- gcc 15.2 and clang-18: `test_vm_domain` 79, `test_process_domain` 20,
  `test_qemu_argv` 22, `test_boot_options` 6, `test_vsock_relay` 4 — all pass.
  System clang 21 cannot build the pinned `fmt` (pre-existing, unrelated).
- `test_os_dev_boot` with Alpine 3.21 `vmlinuz-virt` + `initramfs-virt`
  (TCG; this sandbox cannot open `/dev/kvm`): both pass.
- CLI: booted Alpine with `--serial unix:SOCK --port-fwd 18080:80`; drove
  the guest shell over the socket (`echo MARK-$((6*7)); uname -sr` →
  `MARK-42`, `Linux 6.12.115-0-virt`); the forward listened on
  127.0.0.1:18080 only.
- Release build with CI flags: library, CLI, relay, examples all build.
  CI's dry-run smoke step run locally: passes.
- **Not verified**: a guest↔host vsock round trip through the relay (no
  vsock client in the Alpine test initramfs); the gcc-15 container job
  itself (not run here; its tests do not need QEMU by design).
- libssh-dev is not installed on this machine; builds used a copy unpacked
  into the session scratchpad. `sudo apt install libssh-dev` makes that
  unnecessary.

## Open for the owner

1. Push these local commits when reviewed.
2. Image-based VMs through `VMManager` still never get a disk path
   (`QemuOptions::disk_image_path` is never set) — pre-existing, out of scope.
3. QMP control socket and `node/` parity remain next steps (plan decisions 1, 5).
