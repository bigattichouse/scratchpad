# Scratchpad — Generic OS Development Support (Design)

Status: **Implemented (cpp/) 2026-12-23** — deviations are recorded in [os-dev-log.md](os-dev-log.md).  
Scope: `cpp/` (primary) and `node/` (parity subset).  
Compatibility: Additive and backwards-compatible with existing cloud-image / SSH workflows.

---

## 1. Goal

Extend Scratchpad from an SSH-driven cloud-image sandbox into a general-purpose QEMU testbed for building, booting, and testing custom operating systems, kernels, initramfs images, embedded images, and minimal appliances—without breaking the existing ephemeral/persistent VM workflow.

Every feature added here is generic virtualization plumbing:

- **Direct kernel/initrd boot** (with optional kernel command line and diskless boot).
- **Flexible storage** (multiple disks, `qcow2`/`raw`/`iso`, read-only disks, virtio/NVMe/AHCI/USB interfaces).
- **Isolated / air-gapped networking** (explicit `none`, `user` with optional custom port forwards, and user-mode restricted egress).
- **First-class serial console** (interactive stdio, log file, Unix socket, TCP) and **SSH-less VM lifecycle** so minimal images with no SSH daemon can boot, run, and be tested.
- **Host↔guest IPC channels** (`virtio-vsock` and `virtio-serial` chardev sockets) for structured communication without opening TCP/IP in the guest.
- **Machine, architecture, and firmware selection** (`pc`/`q35`, UEFI `pflash` or custom BIOS, future `aarch64`/`riscv64` `virt`).
- **Optional virtual devices** (RNG, watchdog, audio, framebuffer/GPU, USB HID/storage) for driver and peripheral testing.

---

## 2. Current Gaps (Baseline)

Inspected in the current repository:

| Area | `cpp/` today | `node/` today |
|---|---|---|
| Direct boot | Not supported (`-boot c` and optional `-bios` only) | Not supported |
| Storage | Single `qcow2` virtio disk (+ optional read-only cloud-init raw image) | Single `qcow2` virtio disk |
| Networking | Supports `-netdev none` when `networking_enabled()` is false; otherwise `user` with SSH/VNC forwards | Always `user` with SSH forward |
| Host↔guest channels | 9p `virtfs` workdir only | 9p `virtfs` workdir only |
| Serial console | `null`, `stdio`, or `file:<path>` (no Unix socket / TCP / interactive mux) | `mon:stdio` (interactive) or `null` |
| Lifecycle without SSH | `VMManagerImpl::start_vm()` unconditionally calls `establish_ssh_connection()` | `ScratchpadCLI::run()` unconditionally calls `connectSSH()` |
| Machine / arch / firmware | `-machine pc`, `qemu-system-x86_64`, `-bios` only | `-machine pc`, `qemu-system-x86_64` |
| `QemuOptions::extra_args` | Declared in `qemu_adapter.hpp`, never emitted in `build_command_line()` | N/A |
| Process execution safety | `qemu_adapter.cpp` builds shell strings passed to `std::system()` / `popen()` | Uses `spawn()` with argv array |

---

## 3. Architecture & Domain Model Changes (`cpp/`)

All additions are **optional fields with existing defaults**, so existing callers (`create_minimal`, `create_development`, `create_testing`, `create_for_linux`) behave identically unless opted in.

### 3.1 Boot Configuration (`BootConfiguration`)

New value object attached to `VMConfiguration` (default: `BootMode::Disk`):

```cpp
enum class BootMode {
    Disk,    // Existing behavior: -boot c (+ optional cloud-init)
    Direct,  // -kernel <path> [-initrd <path>] [-append <cmdline>]
    Iso      // -cdrom <path> -boot d (installer / live image testing)
};

struct BootConfiguration {
    BootMode mode = BootMode::Disk;
    std::string kernel_path;      // Required when mode == Direct
    std::string initrd_path;      // Optional
    std::string kernel_cmdline;   // Optional (-append)
    std::string bios_path;        // Optional legacy -bios
    std::string ovmf_code_path;   // Optional UEFI pflash (readonly)
    std::string ovmf_vars_path;   // Optional UEFI pflash (rw copy)
    bool direct_diskless = false; // Allow Direct boot with zero drives
};
```

Validation rules:
- `Direct` requires a non-empty, existing `kernel_path`; `initrd_path` (if set) must exist.
- `Iso` requires an existing disk/ISO path.
- `ovmf_vars_path` without `ovmf_code_path` is a validation error.
- `direct_diskless = false` preserves the existing disk-required assumption for disk/ISO modes.
- `kernel_cmdline` is passed as a single argv entry to `-append` (no shell interpretation).

### 3.2 Storage Attachments (`DiskAttachment`)

Replace the implicit single-drive model in `QemuAdapter::add_disk_configuration()` with a list (keeping `QemuOptions::disk_image_path` mapped as disk #0 for compatibility):

```cpp
enum class DiskFormat { Qcow2, Raw, Iso };
enum class DiskInterface { Virtio, Nvme, Sata, Ide, Usb };

struct DiskAttachment {
    std::string path;
    DiskFormat format = DiskFormat::Qcow2;
    DiskInterface interface = DiskInterface::Virtio;
    bool read_only = false;
    bool snapshot = false;     // Ephemeral overlay in RAM/tmp
    std::string serial;        // Optional device serial / label
    std::string id;            // Optional QEMU blockdev/drive id
};
```

Notes:
- Allows attaching a persistent data disk, an ephemeral root disk, a read-only test fixture image, or a simulated USB thumb drive (`if=none` + `usb-storage`) in the same VM.
- NVMe and AHCI/SATA emit proper `-drive if=none` + `-device nvme` / `-device ich9-ahci` + `-device ide-hd` stanzas.
- Ephemeral `DiskMode::Ephemeral` sets `snapshot = true` on the primary writable disk automatically.

### 3.3 Network Modes (`NetworkMode`)

Extend `NetworkConfiguration` (preserving `ssh_port`, `vnc_port`, `enable_port_forwarding`):

```cpp
enum class NetworkMode {
    None,           // -netdev none (air-gapped)
    User,           // -netdev user (SLIRP, full outbound)
    UserRestricted  // -netdev user,restrict=on (loopback/hostfwd only, no outbound)
};

struct PortForward {
    std::string protocol = "tcp"; // "tcp" or "udp"
    PortNumber host_port = 0;
    PortNumber guest_port = 0;
    std::string host_addr = "127.0.0.1";
};
```

- Default remains `NetworkMode::User` when `networking_enabled()` is true, and `NetworkMode::None` when false.
- `UserRestricted` lets guests talk to host-forwarded services or DHCP without internet access—useful for reproducible tests.
- Host-side forwards bind to `127.0.0.1` by default (never `0.0.0.0` unless explicitly requested).

### 3.4 Host↔Guest IPC Channels (`VirtioChannel`)

A generic, protocol-agnostic abstraction for talking to a guest without TCP/IP:

```cpp
enum class ChannelKind {
    Vsock,        // -device vhost-vsock-pci,guest-cid=<cid>
    VirtioSerial  // -chardev socket,... -device virtserialport,name=<name>
};

struct VirtioChannel {
    ChannelKind kind;
    // Vsock fields:
    uint32_t guest_cid = 0;       // Must be >= 3 (0, 1, 2 reserved)
    // VirtioSerial fields:
    std::string name;             // Guest sees /dev/virtio-ports/<name>
    std::string host_socket_path; // Existing or server-created AF_UNIX path
    bool is_server = false;       // true: QEMU listens; false: connects
    bool wait_for_client = false; // QEMU waits on startup when server=true
};
```

Design notes:
- Scratchpad only configures the QEMU device—it stays **agnostic** to whatever protocol runs over the byte stream.
- **Vsock** is recommended for multi-connection, reconnectable host↔guest services (paired with whatever host-side `AF_VSOCK` listener/relay the user runs).
- **Virtio-serial** requires no host `vhost_vsock` kernel module and is ideal for single-stream consoles, telemetry, or smoke tests.
- A single `virtio-serial-pci` bus is emitted once if any `VirtioSerial` channels are declared, with one `virtserialport` per channel.
- Optional capability probe checks `/dev/vhost-vsock` existence before emitting `vhost-vsock-pci` (clear error instead of cryptic QEMU failure).

### 3.5 Serial Console Modes (`SerialConfig`)

```cpp
enum class SerialMode {
    None,       // -serial null
    Stdio,      // -serial stdio
    MonStdio,   // -serial mon:stdio (interactive monitor escape)
    File,       // -serial file:<path>
    UnixSocket, // -serial unix:<path>,server=on,wait=off
    TcpSocket   // -serial tcp:127.0.0.1:<port>,server=on,wait=off
};
```

- `UnixSocket` and `TcpSocket` allow external expect/harness scripts to drive a guest console cleanly and assert on serial output deterministically.
- `File` supports capturing boot logs for CI artifacts.
- `QMP` control socket (optional future addition) is separate from `-serial` so console I/O stays clean.

### 3.6 Machine, Architecture, and Optional Devices

```cpp
enum class Architecture { X86_64, Aarch64, Riscv64 };

struct MachineConfiguration {
    Architecture arch = Architecture::X86_64;
    std::string machine_type; // Default: "pc" on x86_64, "virt" on arm64/riscv64
    std::string cpu_model;    // Default: "host" (accel) / "qemu64" (TCG)
    bool enable_rng = false;  // -device virtio-rng-pci
    bool enable_watchdog = false; // -device i6300esb (x86_64) or wdt
    bool enable_audio = false;    // -device virtio-sound-pci (or intel-hda)
    bool enable_gpu = false;      // -device virtio-gpu-pci
    bool enable_usb = false;      // -device qemu-xhci
};
```

- `x86_64` remains the default and only architecture required in initial CI; `Aarch64` and `Riscv64` map cleanly to `qemu-system-aarch64` / `qemu-system-riscv64` with `-machine virt`.
- `q35` is recommended when using NVMe, PCIe, or UEFI `pflash`.
- Extra QEMU arguments (`QemuOptions::extra_args`) are wired up at the end of `build_command_line()` for power users testing flags not yet modeled.

### 3.7 SSH-less Lifecycle (`connect_ssh`)

In `VMManagerImpl::start_vm()`:
- Existing behavior (`ssh_enabled() == true`): launch QEMU, wait for SSH readiness, transition `Starting → Running`.
- New behavior (`ssh_enabled() == false`): launch QEMU, verify the process stays alive past a brief startup window (or optional readiness probe on serial/monitor), transition `Starting → Running` without calling `establish_ssh_connection()`.
- `execute_command()` / `copy_to` / `copy_from` fail fast with a clear error when SSH is disabled (pointing users to the serial console or attached virtio channel).
- `stop_vm()` sends `SIGTERM` (and graceful QMP `system_powerdown` later) cleanly without requiring SSH `sudo poweroff`.

---

## 4. Security & Reliability Hygiene

Because OS development flags accept arbitrary host paths (`--kernel`, `--initrd`, `--disk`, `--serial`, `--virtio-serial`), command execution must be safe by construction:

1. **Eliminate shell interpolation in `QemuAdapter`.** Replace `std::system()` / `popen()` string concatenation (`create_overlay_disk`, `validate_disk_image`, `get_disk_info`, `detect_qemu_executable`, `get_qemu_version`) with direct argv execution (`posix_spawn` / `fork`+`execvp`).
2. **Validate host paths & bind addresses.**
   - Default TCP listeners (`hostfwd`, serial TCP, VNC) to `127.0.0.1` unless explicitly overridden.
   - Reject negative/reserved `vsock` CIDs (`< 3`) and duplicate channel names or duplicate disk IDs.
   - Validate QEMU `-device` option strings against characters that act as QEMU option separators (`,`) unless escaped properly (`,`, `=`).
3. **Host socket hygiene.** For `virtio-serial` / serial Unix sockets created by QEMU, advise/document placing them inside a `0700` runtime directory.
4. **No privileged defaults.** Never require `sudo` or TAP/bridge networking for normal OS testing.

---

## 5. Proposed CLI Surface

### `cpp/` CLI (additive flags)

```text
# Direct kernel/initrd boot (disk optional, SSH optional)
scratchpad boot \
  --kernel path/to/bzImage \
  [--initrd path/to/initramfs.cpio.zst] \
  [--append "console=ttyS0 quiet"] \
  [--disk path/to/data.qcow2[,format=qcow2|raw|iso,if=virtio|nvme|sata|usb,ro]] \
  [--memory 512M] [--cpus 2] \
  [--machine pc|q35|virt] [--arch x86_64|aarch64|riscv64] \
  [--net none|user|restricted] \
  [--port-fwd tcp:127.0.0.1:8080:8080] \
  [--serial stdio|mon:stdio|null|file:boot.log|unix:/tmp/s.sock|tcp:127.0.0.1:4444] \
  [--vsock <cid>] \
  [--virtio-serial <name>:<socket-path>[,server][,wait]] \
  [--bios path] [--ovmf-code path --ovmf-vars path] \
  [--rng] [--watchdog] [--audio] [--gpu] [--usb] \
  [--dry-run] [--extra-arg <arg>]
```

- `--dry-run` prints the exact QEMU argv and exits `0`—valuable for debugging boot setups and for unit/smoke testing without launching QEMU.
- Existing commands (`create`, `start`, `stop`, `execute`, `images`, ...) remain unchanged.

### `node/` CLI (minimal parity subset)

Add optional flags to `node/scratchpad-cli.js` (e.g., `boot` mode or flags on `run`):
- `--kernel`, `--initrd`, `--append`, `--disk`, `--net none|user|restricted`, `--serial`, `--vsock`, `--virtio-serial`, `--dry-run`.
- Skip `connectSSH()` and `mountWorkDirectory()` when running in direct/no-SSH mode.
- Note: keep `node/*.js` passing `node --check` in CI (note `package.json` is currently in `.gitignore`, as documented in `cpp/IMPLEMENTATION_STATUS.md` Phase 6c).

---

## 6. Out of Scope (Non-Goals)

- Application-specific guest protocols, agents, or LLM adapters.
- Building kernels, root filesystems, or OS images (Scratchpad boots what you give it).
- TAP/bridge networking, PCIe/VFIO GPU passthrough, or nested hypervisor orchestration (power users can pass `--extra-arg` if needed).
- Expect-style test assertions inside Scratchpad itself (external harnesses connect over serial Unix/TCP socket or `stdio`).
