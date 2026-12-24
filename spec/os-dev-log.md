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
