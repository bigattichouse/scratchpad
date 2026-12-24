# Scratchpad — Generic OS Development Implementation Plan

Status: **M1–M6 implemented 2026-12-23 (local commits, not pushed) — see [os-dev-log.md](os-dev-log.md) for decisions and deviations.**  
Design reference: [os-dev-design.md](os-dev-design.md).  
CI baseline: `gcc-13`, `gcc-14`, `gcc-15`, `clang-18`, `test_vm_domain`, `test_process_domain`, and `node --check node/*.js` must stay green on every milestone.

---

## Milestones

### M1 — Safe Process Execution & `extra_args` Cleanup

**Goal:** Remove shell-string construction before accepting new OS-dev path/flag inputs, and wire up the already-declared `extra_args`.

- **Files:**
  - `cpp/src/lib/infrastructure/qemu/qemu_adapter.cpp`
  - `cpp/src/lib/infrastructure/qemu/qemu_adapter.hpp`
- **Changes:**
  - Replace `std::system()` / `popen()` command strings in `detect_qemu_executable`, `get_qemu_version`, `create_overlay_disk`, `validate_disk_image`, and `get_disk_info` with a small argv-based subprocess helper (`posix_spawn` or `fork`/`execvp` + pipe).
  - Escape QEMU option-list delimiters (`,`) when embedding host paths into `-drive`, `-virtfs`, `-chardev`.
  - Append `options.extra_args` in `build_command_line()`.
- **Verification:**
  - Existing `test_vm_domain` and `test_process_domain` pass.
  - Unit check for option escaping and path-with-spaces handling.

### M2 — Direct Boot, Multi-Disk, and Network Isolation (Domain + Adapter)

**Goal:** Let `VMConfiguration` and `QemuAdapter` describe and emit direct kernel/initrd boot, arbitrary disk attachments, and `none`/`user`/`restricted` networking without breaking defaults.

- **Files:**
  - `cpp/include/scratchpad/types.hpp` (add `BootMode`, `DiskFormat`, `DiskInterface`, `NetworkMode`, `PortForward`, `Architecture`, `SerialMode`, `ChannelKind`)
  - `cpp/include/scratchpad/domain/vm/vm_configuration.hpp` & `cpp/src/lib/domain/vm/vm_configuration.cpp` (optional `BootConfiguration`, `std::vector<DiskAttachment>`, `MachineConfiguration`, `std::vector<VirtioChannel>`, `SerialConfig`, validation, factory helper `create_direct_boot()`)
  - `cpp/src/lib/infrastructure/qemu/qemu_adapter.hpp` & `qemu_adapter.cpp` (emit `-kernel`/`-initrd`/`-append`, UEFI `pflash`, multi-disk with `virtio`/`nvme`/`sata`/`usb`, `NetworkMode::UserRestricted`, `127.0.0.1` default binds, machine/arch selection)
- **Compatibility:**
  - Default `BootMode::Disk` produces identical QEMU flags to today.
  - Existing `test_vm_domain` tests stay unchanged and green.
- **Verification:**
  - Add domain tests in `cpp/tests/unit/domain/test_vm_configuration.cpp` for direct boot validation, diskless boot, multi-disk validation, `UserRestricted` networking, and reserved `vsock` CID rejection (`< 3`).
  - Add a small argv-generation test target (or extend `test_process_domain`) verifying emitted QEMU flags for each mode.

### M3 — Host↔Guest Virtio Channels, Serial Modes, and Optional Devices

**Goal:** Support `virtio-vsock`, `virtio-serial`, rich serial console backends, and common optional virtual devices.

- **Files:**
  - `cpp/src/lib/infrastructure/qemu/qemu_adapter.hpp` & `qemu_adapter.cpp`
  - Add capability detection for `/dev/vhost-vsock` (`supports_vsock`).
  - Emit:
    - `-device vhost-vsock-pci,guest-cid=<cid>` (validating CID `>= 3` and `/dev/vhost-vsock` availability).
    - Single shared `-device virtio-serial-pci` + per-channel `-chardev socket,...` and `-device virtserialport,...`.
    - Serial modes: `None`, `Stdio`, `MonStdio`, `File`, `UnixSocket`, `TcpSocket`.
    - Optional devices: RNG (`virtio-rng-pci`), watchdog, audio (`virtio-sound-pci` / `intel-hda`), GPU (`virtio-gpu-pci`), USB (`qemu-xhci`).
- **Verification:**
  - Argv tests verifying single `virtio-serial-pci` bus with multiple ports, proper escaping, invalid CID rejection, and default `127.0.0.1` bind on TCP serial.
  - Manual QEMU smoke check on Linux with `/dev/vhost-vsock` (if available) and with `virtio-serial` Unix socket.

### M4 — SSH-less VM Lifecycle

**Goal:** Allow `VMManager` to start, monitor, and stop VMs that have no SSH daemon (e.g., direct-boot minimal kernels and initramfs images).

- **Files:**
  - `cpp/src/lib/application/vm_manager_impl.cpp`
  - `cpp/src/lib/domain/process/qemu_process.cpp` (only if extra command-line accessors are useful, e.g. `has_direct_boot()`)
- **Changes:**
  - Skip `establish_ssh_connection()` when `!config.ssh_enabled()`.
  - Keep a short startup liveness check (confirm child process didn't immediately exit with an error) before reporting `VMStatus::Running`.
  - Return a clear error from `execute_command()` / `copy_to` / `copy_from` when SSH is disabled.
  - Ensure `stop_vm()` shuts down cleanly via process signal without calling SSH `poweroff`.
- **Verification:**
  - Boot a minimal diskless kernel+initrd (or mock argv test) with `ssh_enabled = false` and `networking = None`; confirm clean start and stop.

### M5 — CLI Surface (`boot` Command + `--dry-run`) & `node/` Parity

**Goal:** Expose the new capabilities cleanly in both the C++ CLI and (lightly) in the Node CLI.

- **Files:**
  - `cpp/src/cli/scratchpad_cli.hpp` & `cpp/src/cli/scratchpad_cli.cpp`
    - Add `scratchpad boot` command with all flags from [os-dev-design.md §5](os-dev-design.md#5-proposed-cli-surface).
    - Add `--dry-run` to print exact QEMU argv without spawning.
  - `node/scratchpad-cli.js`
    - Add minimal flags (`--kernel`, `--initrd`, `--append`, `--disk`, `--net none|user|restricted`, `--serial`, `--vsock`, `--virtio-serial`, `--dry-run`).
    - Bypass SSH/9p mount when running in direct/no-SSH mode.
- **Verification:**
  - CLI smoke tests in CI (`scratchpad boot --kernel ... --dry-run` on stub file; `node --check node/*.js`).
  - Interactive manual test booting a minimal kernel + initramfs to serial console (`console=ttyS0`).

### M6 — Docs, CI, and Cleanup

**Goal:** Make the public repo accurate and self-documenting.

- **Files:**
  - `README.md` (add concise "OS Development / Direct Boot" section with generic examples — e.g. booting a Linux `bzImage` + `initramfs` with `-net none` and a serial/vsock channel).
  - `cpp/IMPLEMENTATION_STATUS.md` (record completed milestones and accurate test counts).
  - `.github/workflows/ci.yml` (add new unit tests and `--dry-run` CLI smoke check).

---

## Decisions Recorded (2026-12-23)

1. **`cpp/` first; `node/` deferred:** focus exclusively on the C++
   implementation. `node/` parity and `package.json` tracking are left
   out of scope for now.
2. **`x86_64` only for now:** keep the `Architecture` enum extensible,
   but implement and test `x86_64` only until non-x86 test images are
   available.
3. **Optional standalone `vsock-unix-relay` helper:** include a small,
   generic, standalone `vsock-unix-relay` tool (buildable as an optional
   CMake target) for bridging `AF_VSOCK` guest connections to a host
   `AF_UNIX` socket. No protocol-specific assumptions.
4. **Belt-and-suspenders readiness on SSH-less boot:** combine a
   process-liveness check (confirm QEMU stays alive past startup) with
   an optional serial `ready_pattern` matcher (regex + timeout) so
   callers can verify real guest boot progress when capturing serial
   output.
5. **QMP as a next step:** track QMP (`-qmp unix:<path>`,
   `system_powerdown`, device hotplug) under Next Steps rather than
   blocking M1–M5.

## Next Steps (Post-M6)

- **QMP control socket** (`-qmp unix:<path>,server=on,wait=off`) for
  graceful ACPI `system_powerdown`, status queries, and optional device
  hotplug without SSH.
- **Additional architectures** (`aarch64`, `riscv64` with `-machine virt`)
  once test images are available.
- **`node/` CLI parity** and `package.json` tracking decision if needed.
