#include "infrastructure/qemu/qemu_adapter.hpp"
#include "scratchpad/errors.hpp"
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <thread>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <nlohmann/json.hpp>

extern char** environ;

namespace scratchpad::infrastructure {

namespace {

bool is_executable_file(const std::string& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) && ::access(path.c_str(), X_OK) == 0;
}

// Resolve a program name against PATH without a shell. Names that contain
// a '/' are returned unchanged if they are executable.
std::string find_in_path(const std::string& name) {
    if (name.find('/') != std::string::npos) {
        return is_executable_file(name) ? name : std::string{};
    }
    const char* path_env = std::getenv("PATH");
    std::string path = path_env ? path_env : "/usr/local/bin:/usr/bin:/bin";
    size_t begin = 0;
    while (begin <= path.size()) {
        size_t end = path.find(':', begin);
        if (end == std::string::npos) end = path.size();
        std::string dir = path.substr(begin, end - begin);
        if (dir.empty()) dir = ".";
        std::string candidate = dir + "/" + name;
        if (is_executable_file(candidate)) {
            return candidate;
        }
        begin = end + 1;
    }
    return {};
}

std::vector<char*> to_c_argv(const std::vector<std::string>& argv) {
    std::vector<char*> result;
    result.reserve(argv.size() + 1);
    for (const auto& arg : argv) {
        result.push_back(const_cast<char*>(arg.c_str()));
    }
    result.push_back(nullptr);
    return result;
}

const char* disk_format_name(DiskFormat format) {
    switch (format) {
        case DiskFormat::Qcow2: return "qcow2";
        case DiskFormat::Raw:   return "raw";
        case DiskFormat::Iso:   return "raw";
    }
    return "raw";
}

// file=...,format=... plus the read-only/snapshot flags shared by all drives
std::string drive_spec(const DiskAttachment& disk) {
    std::string spec = "file=" + QemuAdapter::escape_option_value(disk.path);
    spec += ",format=";
    spec += disk_format_name(disk.format);
    if (disk.read_only || disk.format == DiskFormat::Iso) {
        spec += ",readonly=on";
    }
    if (disk.snapshot) {
        spec += ",snapshot=on";
    }
    return spec;
}

} // namespace

QemuAdapter::QemuAdapter() {
    detect_qemu_capabilities();
}

std::vector<std::string> QemuAdapter::build_command_line(const VMConfiguration& config,
                                                         const QemuOptions& options) {
    std::vector<std::string> cmd;
    const auto& machine = config.machine_config();
    
    // Base executable
    if (!options.qemu_executable.empty()) {
        cmd.push_back(options.qemu_executable);
    } else if (!capabilities_.qemu_executable.empty()) {
        cmd.push_back(capabilities_.qemu_executable);
    } else {
        cmd.push_back(detect_qemu_executable());
    }
    
    // VM name
    cmd.push_back("-name");
    cmd.push_back(config.vm_id().value());
    
    // Machine type
    cmd.push_back("-machine");
    cmd.push_back(machine.machine_type.empty() ? "pc" : machine.machine_type);
    
    // Memory
    cmd.push_back("-m");
    cmd.push_back(config.memory().to_string());
    
    // CPU configuration
    add_cpu_configuration(cmd, config, options);
    
    // Acceleration
    add_acceleration_configuration(cmd, options.acceleration_type);
    
    // Disk configuration
    add_disk_configuration(cmd, config, options);
    add_extra_disks(cmd, config);
    
    // Network configuration
    add_network_configuration(cmd, config, options);
    
    // Display configuration
    add_display_configuration(cmd, config, options);
    
    // Serial and monitor configuration
    add_serial_configuration(cmd, config, options);
    
    // Boot configuration (and firmware)
    add_boot_configuration(cmd, config, options);
    
    // Host-to-guest channels and optional devices
    add_channel_configuration(cmd, config);
    add_device_configuration(cmd, config);
    
    // Work directory mounting
    if (config.has_work_directory()) {
        add_virtfs_configuration(cmd, config.work_directory(), options);
    }
    
    // Cloud-init configuration
    if (!options.cloud_init_iso_path.empty()) {
        add_cloud_init_configuration(cmd, options.cloud_init_iso_path);
    }
    
    // Flags not modelled above, verbatim and last so they can override
    cmd.insert(cmd.end(), options.extra_args.begin(), options.extra_args.end());
    
    return cmd;
}

std::string QemuAdapter::detect_qemu_executable() {
    static const char* name = "qemu-system-x86_64";
    if (auto found = find_in_path(name); !found.empty()) {
        return found;
    }
    
    static const std::vector<std::string> fallback_locations = {
        "/usr/bin/qemu-system-x86_64",
        "/usr/local/bin/qemu-system-x86_64",
        "/opt/homebrew/bin/qemu-system-x86_64",  // macOS ARM Homebrew
        "/usr/libexec/qemu-system-x86_64"
    };
    
    for (const auto& executable : fallback_locations) {
        if (is_executable_file(executable)) {
            return executable;
        }
    }
    
    THROW_SYSTEM_ERROR(ErrorCode::QemuNotFound, "QEMU executable not found", 0);
}

bool QemuAdapter::is_qemu_available() {
    try {
        return !detect_qemu_executable().empty();
    } catch (const ScratchpadError&) {
        // detect_qemu_executable() throws when nothing is found; for a
        // availability probe that is an answer, not an error.
        return false;
    }
}

QemuOptions QemuAdapter::build_options(const VMConfiguration& config) {
    return QemuOptions::create_for_vm(config);
}

AccelerationType QemuAdapter::detect_best_acceleration() {
    // Try accelerations in order of preference
    if (is_acceleration_available(AccelerationType::KVM)) {
        return AccelerationType::KVM;
    }
    
    if (is_acceleration_available(AccelerationType::HVF)) {
        return AccelerationType::HVF;
    }
    
    if (is_acceleration_available(AccelerationType::WHPX)) {
        return AccelerationType::WHPX;
    }
    
    // Fall back to TCG (always available)
    return AccelerationType::TCG;
}

bool QemuAdapter::is_acceleration_available(AccelerationType accel_type) {
    switch (accel_type) {
        case AccelerationType::KVM:
            // /dev/kvm must exist *and* be usable by this user (kvm group);
            // otherwise QEMU fails with "Could not access KVM kernel module".
            return std::filesystem::is_character_file("/dev/kvm") &&
                   ::access("/dev/kvm", R_OK | W_OK) == 0;
            
        case AccelerationType::HVF:
            // Check if running on macOS with HVF support
            #ifdef __APPLE__
            // TODO: Add proper HVF detection
            return true; // Assume available on macOS for now
            #else
            return false;
            #endif
            
        case AccelerationType::WHPX:
            // Check if running on Windows with WHPX support
            #ifdef _WIN32
            // TODO: Add proper WHPX detection
            return true; // Assume available on Windows for now
            #else
            return false;
            #endif
            
        case AccelerationType::TCG:
            return true; // TCG is always available
    }
    
    return false;
}

void QemuAdapter::detect_qemu_capabilities() {
    // A missing QEMU is reported by is_qemu_available() and at command-line
    // build time; constructing the adapter (e.g. for --dry-run) still works.
    try {
        capabilities_.qemu_executable = detect_qemu_executable();
    } catch (const ScratchpadError&) {
        capabilities_.qemu_executable.clear();
    }
    capabilities_.best_acceleration = detect_best_acceleration();
    
    // Detect supported accelerations
    for (auto accel : {AccelerationType::KVM, AccelerationType::HVF, 
                       AccelerationType::WHPX, AccelerationType::TCG}) {
        if (is_acceleration_available(accel)) {
            capabilities_.supported_accelerations.push_back(accel);
        }
    }
    
    // Detect other capabilities
    capabilities_.supports_virtfs = detect_virtfs_support();
    capabilities_.supports_vnc = detect_vnc_support();
    capabilities_.supports_usb = detect_usb_support();
    capabilities_.supports_vsock = std::filesystem::exists("/dev/vhost-vsock");
    
    // Get version information
    capabilities_.version = get_qemu_version();
}

void QemuAdapter::add_cpu_configuration(std::vector<std::string>& cmd,
                                        const VMConfiguration& config,
                                        const QemuOptions& options) {
    // CPU type
    cmd.push_back("-cpu");
    if (!config.machine_config().cpu_model.empty()) {
        cmd.push_back(config.machine_config().cpu_model);
    } else if (options.acceleration_type == AccelerationType::TCG) {
        cmd.push_back("qemu64"); // Generic CPU for TCG
    } else {
        cmd.push_back("host"); // Use host CPU features with acceleration
    }
    
    // SMP configuration
    cmd.push_back("-smp");
    cmd.push_back(std::to_string(config.cpu_cores()));
}

void QemuAdapter::add_acceleration_configuration(std::vector<std::string>& cmd,
                                                 AccelerationType accel_type) {
    cmd.push_back("-accel");
    
    switch (accel_type) {
        case AccelerationType::KVM:
            cmd.push_back("kvm");
            break;
        case AccelerationType::HVF:
            cmd.push_back("hvf");
            break;
        case AccelerationType::WHPX:
            cmd.push_back("whpx");
            break;
        case AccelerationType::TCG:
            cmd.push_back("tcg");
            break;
    }
}

void QemuAdapter::add_disk_configuration(std::vector<std::string>& cmd,
                                         const VMConfiguration& config,
                                         const QemuOptions& options) {
    const auto& boot = config.boot_config();
    if (boot.mode != BootMode::Disk &&
        (options.disk_image_path.empty() || (boot.mode == BootMode::Direct && boot.direct_diskless))) {
        return; // Direct and ISO boots may run without a primary disk
    }
    
    cmd.push_back("-drive");
    
    std::string drive_config = "file=" + escape_option_value(options.disk_image_path);
    drive_config += ",format=qcow2";
    drive_config += ",if=virtio";
    
    // Add snapshot option for ephemeral mode
    if (config.disk_mode() == DiskMode::Ephemeral) {
        drive_config += ",snapshot=on";
    }
    
    cmd.push_back(drive_config);
}

void QemuAdapter::add_extra_disks(std::vector<std::string>& cmd,
                                  const VMConfiguration& config) {
    const auto& disks = config.disks();
    auto uses = [&](DiskInterface iface) {
        return std::any_of(disks.begin(), disks.end(),
                           [iface](const DiskAttachment& d) { return d.interface == iface; });
    };
    
    // Controllers must exist before the devices that sit on them.
    if (uses(DiskInterface::Usb) || config.machine_config().enable_usb) {
        cmd.push_back("-device");
        cmd.push_back("qemu-xhci,id=xhci");
    }
    if (uses(DiskInterface::Sata)) {
        cmd.push_back("-device");
        cmd.push_back("ich9-ahci,id=ahci");
    }
    
    int sata_port = 0;
    for (size_t i = 0; i < disks.size(); ++i) {
        const auto& disk = disks[i];
        const std::string id = disk.id.empty() ? "disk" + std::to_string(i + 1) : disk.id;
        const bool is_cd = disk.format == DiskFormat::Iso;
        std::string spec = drive_spec(disk);
        
        switch (disk.interface) {
            case DiskInterface::Virtio:
            case DiskInterface::Ide:
                spec += disk.interface == DiskInterface::Virtio ? ",if=virtio" : ",if=ide";
                if (is_cd && disk.interface == DiskInterface::Ide) spec += ",media=cdrom";
                spec += ",id=" + escape_option_value(id);
                if (!disk.serial.empty()) spec += ",serial=" + escape_option_value(disk.serial);
                cmd.push_back("-drive");
                cmd.push_back(spec);
                break;
                
            case DiskInterface::Nvme:
            case DiskInterface::Sata:
            case DiskInterface::Usb: {
                cmd.push_back("-drive");
                cmd.push_back(spec + ",if=none,id=" + escape_option_value(id));
                std::string device;
                if (disk.interface == DiskInterface::Nvme) {
                    // NVMe controllers require a serial number.
                    device = "nvme,drive=" + escape_option_value(id) + ",serial=" +
                             escape_option_value(disk.serial.empty() ? id : disk.serial);
                } else if (disk.interface == DiskInterface::Sata) {
                    device = std::string(is_cd ? "ide-cd" : "ide-hd") + ",drive=" +
                             escape_option_value(id) + ",bus=ahci." + std::to_string(sata_port++);
                } else {
                    device = "usb-storage,bus=xhci.0,drive=" + escape_option_value(id);
                    if (!disk.serial.empty()) device += ",serial=" + escape_option_value(disk.serial);
                }
                cmd.push_back("-device");
                cmd.push_back(device);
                break;
            }
        }
    }
}

void QemuAdapter::add_network_configuration(std::vector<std::string>& cmd,
                                            const VMConfiguration& config,
                                            const QemuOptions& options) {
    const NetworkMode mode = config.network_mode();
    if (mode == NetworkMode::None) {
        // "-netdev none" is not a valid netdev; "-nic none" removes the
        // default NIC so the guest has no network device at all.
        cmd.push_back("-nic");
        cmd.push_back("none");
        return;
    }
    
    // Network device
    cmd.push_back("-netdev");
    std::string netdev_config = "user,id=net0";
    if (mode == NetworkMode::UserRestricted) {
        netdev_config += ",restrict=on";
    }
    
    // Host forwards bind to loopback only, so a VM is never exposed on the LAN by default.
    // SSH port forwarding
    if (config.ssh_enabled() && options.ssh_port != 0) {
        netdev_config += ",hostfwd=tcp:127.0.0.1:" + std::to_string(options.ssh_port) + "-:22";
    }
    
    // VNC port forwarding (if enabled)
    if (config.vnc_enabled() && options.vnc_port != 0) {
        netdev_config += ",hostfwd=tcp:127.0.0.1:" + std::to_string(options.vnc_port) + "-:5900";
    }
    
    for (const auto& fwd : config.network_config().port_forwards) {
        netdev_config += ",hostfwd=" + fwd.protocol + ":" + fwd.host_addr + ":" +
                         std::to_string(fwd.host_port) + "-:" + std::to_string(fwd.guest_port);
    }
    
    cmd.push_back(netdev_config);
    
    // Network interface
    cmd.push_back("-device");
    cmd.push_back("virtio-net-pci,netdev=net0");
}

void QemuAdapter::add_display_configuration(std::vector<std::string>& cmd,
                                           const VMConfiguration& config,
                                           const QemuOptions& options) {
    if (config.vnc_enabled() && options.vnc_port != 0) {
        cmd.push_back("-vnc");
        int display_num = options.vnc_port - 5900;
        cmd.push_back("127.0.0.1:" + std::to_string(display_num));
    } else {
        cmd.push_back("-display");
        cmd.push_back("none");
    }
}

void QemuAdapter::add_serial_configuration(std::vector<std::string>& cmd,
                                          const VMConfiguration& config,
                                          const QemuOptions& options) {
    cmd.push_back("-serial");
    if (const auto& serial = config.serial_config()) {
        switch (serial->mode) {
            case SerialMode::None:       cmd.push_back("null"); break;
            case SerialMode::Stdio:      cmd.push_back("stdio"); break;
            case SerialMode::MonStdio:   cmd.push_back("mon:stdio"); break;
            case SerialMode::File:       cmd.push_back("file:" + serial->path); break;
            case SerialMode::UnixSocket:
                cmd.push_back("unix:" + serial->path + ",server=on,wait=off");
                break;
            case SerialMode::TcpSocket:
                cmd.push_back("tcp:" + serial->host_addr + ":" + std::to_string(serial->port) +
                              ",server=on,wait=off");
                break;
        }
    } else if (options.enable_serial_output) {
        if (!options.serial_log_path.empty()) {
            cmd.push_back("file:" + options.serial_log_path);
        } else {
            cmd.push_back("stdio");
        }
    } else {
        cmd.push_back("null");
    }
    
    // Monitor
    cmd.push_back("-monitor");
    cmd.push_back("none");
}

void QemuAdapter::add_boot_configuration(std::vector<std::string>& cmd,
                                        const VMConfiguration& config,
                                        const QemuOptions& options) {
    const auto& boot = config.boot_config();
    switch (boot.mode) {
        case BootMode::Disk:
            cmd.push_back("-boot");
            cmd.push_back("c"); // Boot from hard disk
            break;
        case BootMode::Direct:
            // Each value is one argv entry: no shell or option-list parsing.
            cmd.push_back("-kernel");
            cmd.push_back(boot.kernel_path);
            if (!boot.initrd_path.empty()) {
                cmd.push_back("-initrd");
                cmd.push_back(boot.initrd_path);
            }
            if (!boot.kernel_cmdline.empty()) {
                cmd.push_back("-append");
                cmd.push_back(boot.kernel_cmdline);
            }
            break;
        case BootMode::Iso:
            cmd.push_back("-drive");
            cmd.push_back("file=" + escape_option_value(boot.iso_path) +
                          ",format=raw,media=cdrom,readonly=on,if=ide");
            cmd.push_back("-boot");
            cmd.push_back("d");
            break;
    }
    
    add_firmware_configuration(cmd, config, options);
}

void QemuAdapter::add_firmware_configuration(std::vector<std::string>& cmd,
                                             const VMConfiguration& config,
                                             const QemuOptions& options) {
    const auto& boot = config.boot_config();
    if (!boot.ovmf_code_path.empty()) {
        cmd.push_back("-drive");
        cmd.push_back("if=pflash,format=raw,unit=0,readonly=on,file=" +
                      escape_option_value(boot.ovmf_code_path));
        if (!boot.ovmf_vars_path.empty()) {
            cmd.push_back("-drive");
            cmd.push_back("if=pflash,format=raw,unit=1,file=" +
                          escape_option_value(boot.ovmf_vars_path));
        }
        return;
    }
    
    // BIOS/UEFI configuration
    const std::string& bios = !boot.bios_path.empty() ? boot.bios_path : options.firmware_path;
    if (!bios.empty()) {
        cmd.push_back("-bios");
        cmd.push_back(bios);
    }
}

void QemuAdapter::add_channel_configuration(std::vector<std::string>& cmd,
                                            const VMConfiguration& config) {
    bool serial_bus_added = false;
    int port_index = 0;
    for (const auto& channel : config.channels()) {
        if (channel.kind == ChannelKind::Vsock) {
            cmd.push_back("-device");
            cmd.push_back("vhost-vsock-pci,guest-cid=" + std::to_string(channel.guest_cid));
            continue;
        }
        
        if (!serial_bus_added) {
            cmd.push_back("-device");
            cmd.push_back("virtio-serial-pci,id=vser0");
            serial_bus_added = true;
        }
        const std::string chardev_id = "vserport" + std::to_string(port_index++);
        std::string chardev = "socket,id=" + chardev_id + ",path=" +
                              escape_option_value(channel.host_socket_path);
        if (channel.is_server) {
            chardev += channel.wait_for_client ? ",server=on,wait=on" : ",server=on,wait=off";
        }
        cmd.push_back("-chardev");
        cmd.push_back(chardev);
        cmd.push_back("-device");
        cmd.push_back("virtserialport,bus=vser0.0,chardev=" + chardev_id + ",name=" + channel.name);
    }
}

void QemuAdapter::add_device_configuration(std::vector<std::string>& cmd,
                                           const VMConfiguration& config) {
    const auto& machine = config.machine_config();
    if (machine.enable_rng) {
        cmd.push_back("-object");
        cmd.push_back("rng-random,id=rng0,filename=/dev/urandom");
        cmd.push_back("-device");
        cmd.push_back("virtio-rng-pci,rng=rng0");
    }
    if (machine.enable_watchdog) {
        cmd.push_back("-device");
        cmd.push_back("i6300esb");
    }
    if (machine.enable_audio) {
        // A null audio backend: the guest sees a sound card, the host plays nothing.
        cmd.push_back("-audiodev");
        cmd.push_back("none,id=snd0");
        cmd.push_back("-device");
        cmd.push_back("intel-hda");
        cmd.push_back("-device");
        cmd.push_back("hda-duplex,audiodev=snd0");
    }
    if (machine.enable_gpu) {
        cmd.push_back("-device");
        cmd.push_back("virtio-gpu-pci");
    }
    // enable_usb's controller is emitted with the disks, before any USB device.
}

void QemuAdapter::add_virtfs_configuration(std::vector<std::string>& cmd,
                                          const std::string& host_path,
                                          const QemuOptions& options) {
    if (!capabilities_.supports_virtfs) {
        return; // Skip if not supported
    }
    
    cmd.push_back("-virtfs");
    
    std::string virtfs_config = "local,path=" + escape_option_value(host_path);
    virtfs_config += ",mount_tag=workdir";
    virtfs_config += ",security_model=mapped-xattr";
    virtfs_config += ",id=workdir";
    
    cmd.push_back(virtfs_config);
}

void QemuAdapter::add_cloud_init_configuration(std::vector<std::string>& cmd,
                                               const std::string& cloud_init_path) {
    cmd.push_back("-drive");
    cmd.push_back("file=" + escape_option_value(cloud_init_path) + ",format=raw,if=virtio,readonly=on");
}

bool QemuAdapter::detect_virtfs_support() {
    // VirtFS requires 9p support in QEMU
    // For simplicity, assume it's supported if QEMU is modern enough
    std::string version = get_qemu_version();
    
    // Parse version and check if >= 4.0 (when 9p became stable)
    // This is a simplified check
    return !version.empty();
}

bool QemuAdapter::detect_vnc_support() {
    // VNC is generally supported in all QEMU builds
    return true;
}

bool QemuAdapter::detect_usb_support() {
    // USB is generally supported in all QEMU builds
    return true;
}

std::string QemuAdapter::get_qemu_version() {
    if (capabilities_.qemu_executable.empty()) {
        return "unknown";
    }
    std::string output;
    if (run_program({capabilities_.qemu_executable, "--version"}, &output) != 0) {
        return "unknown";
    }
    // Extract version from first line
    size_t newline = output.find('\n');
    if (newline != std::string::npos) {
        output = output.substr(0, newline);
    }
    return output;
}

// ========== Process Execution ==========

int QemuAdapter::run_program(const std::vector<std::string>& argv, std::string* output) {
    if (argv.empty()) {
        return -1;
    }
    
    int pipe_fds[2] = {-1, -1};
    if (output && ::pipe(pipe_fds) != 0) {
        return -1;
    }
    
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    if (output) {
        posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
        posix_spawn_file_actions_addclose(&actions, pipe_fds[0]);
        posix_spawn_file_actions_addclose(&actions, pipe_fds[1]);
    } else {
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    }
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    
    auto c_argv = to_c_argv(argv);
    pid_t pid = 0;
    int rc = ::posix_spawnp(&pid, c_argv[0], &actions, nullptr, c_argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    
    if (output) {
        ::close(pipe_fds[1]);
        if (rc == 0) {
            char buffer[4096];
            ssize_t n;
            while ((n = ::read(pipe_fds[0], buffer, sizeof(buffer))) > 0 ||
                   (n < 0 && errno == EINTR)) {
                if (n > 0) output->append(buffer, static_cast<size_t>(n));
            }
        }
        ::close(pipe_fds[0]);
    }
    if (rc != 0) {
        return -1;
    }
    
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

ProcessId QemuAdapter::launch(const std::vector<std::string>& argv, const std::string& log_path) {
    if (argv.empty()) {
        THROW_SYSTEM_ERROR(ErrorCode::InvalidArgument, "Cannot launch an empty command line", 0);
    }
    
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    if (log_path.empty()) {
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    } else {
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, log_path.c_str(),
                                         O_WRONLY | O_CREAT | O_APPEND, 0600);
    }
    posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    
    auto c_argv = to_c_argv(argv);
    pid_t pid = 0;
    int rc = ::posix_spawnp(&pid, c_argv[0], &actions, nullptr, c_argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    
    if (rc != 0) {
        THROW_SYSTEM_ERROR(ErrorCode::ProcessStartFailed, "Failed to start " + argv[0], rc);
    }
    return static_cast<ProcessId>(pid);
}

bool QemuAdapter::is_process_alive(ProcessId pid, int* exit_status) {
    int status = 0;
    pid_t rc = ::waitpid(static_cast<pid_t>(pid), &status, WNOHANG);
    if (rc == 0) {
        return true;
    }
    if (rc == static_cast<pid_t>(pid)) {
        if (exit_status) *exit_status = status;
        return false;
    }
    // Not our child (or already reaped): fall back to a signal-0 probe.
    return errno == ECHILD && ::kill(static_cast<pid_t>(pid), 0) == 0;
}

bool QemuAdapter::terminate(ProcessId pid, std::chrono::milliseconds grace) {
    if (!is_process_alive(pid)) {
        return false;
    }
    ::kill(static_cast<pid_t>(pid), SIGTERM);
    
    auto deadline = std::chrono::steady_clock::now() + grace;
    while (std::chrono::steady_clock::now() < deadline) {
        if (!is_process_alive(pid)) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    
    ::kill(static_cast<pid_t>(pid), SIGKILL);
    int status = 0;
    while (::waitpid(static_cast<pid_t>(pid), &status, 0) < 0 && errno == EINTR) {
    }
    return true;
}

std::string QemuAdapter::escape_option_value(const std::string& value) {
    std::string escaped;
    escaped.reserve(value.size());
    for (char c : value) {
        escaped += c;
        if (c == ',') {
            escaped += ',';
        }
    }
    return escaped;
}

std::vector<std::string> QemuAdapter::check_launch_requirements(const VMConfiguration& config) const {
    std::vector<std::string> problems;
    for (const auto& channel : config.channels()) {
        if (channel.kind == ChannelKind::Vsock && !capabilities_.supports_vsock) {
            problems.push_back("vsock channel needs /dev/vhost-vsock (load the vhost_vsock module "
                               "and check its permissions)");
        }
        if (channel.kind == ChannelKind::VirtioSerial && !channel.is_server &&
            !std::filesystem::exists(channel.host_socket_path)) {
            problems.push_back("virtio-serial channel '" + channel.name +
                               "' connects to a socket that does not exist: " +
                               channel.host_socket_path);
        }
    }
    return problems;
}

std::string QemuAdapter::create_overlay_disk(const std::string& base_image_path,
                                           const std::string& overlay_path) {
    int result = run_program({"qemu-img", "create", "-f", "qcow2", "-b", base_image_path,
                              "-F", "qcow2", overlay_path});
    if (result != 0) {
        THROW_SYSTEM_ERROR(ErrorCode::FileSystemError,
                          "Failed to create overlay disk: " + overlay_path, errno);
    }
    
    return overlay_path;
}

void QemuAdapter::remove_overlay_disk(const std::string& overlay_path) {
    try {
        std::filesystem::remove(overlay_path);
    } catch (const std::filesystem::filesystem_error& e) {
        THROW_SYSTEM_ERROR(ErrorCode::FileSystemError,
                          "Failed to remove overlay disk: " + std::string(e.what()), errno);
    }
}

bool QemuAdapter::validate_disk_image(const std::string& image_path) {
    if (!std::filesystem::exists(image_path)) {
        return false;
    }
    
    return run_program({"qemu-img", "info", image_path}) == 0;
}

QemuAdapter::DiskInfo QemuAdapter::get_disk_info(const std::string& image_path) {
    DiskInfo info;
    info.path = image_path;
    info.exists = std::filesystem::exists(image_path);
    
    if (!info.exists) {
        return info;
    }
    
    std::error_code ec;
    auto file_size = std::filesystem::file_size(image_path, ec);
    info.size_bytes = ec ? 0 : file_size;
    
    std::string json_output;
    if (run_program({"qemu-img", "info", "--output=json", image_path}, &json_output) == 0) {
        auto parsed = nlohmann::json::parse(json_output, nullptr, /*allow_exceptions=*/false);
        if (parsed.is_object() && parsed.contains("format") && parsed["format"].is_string()) {
            info.format = parsed["format"].get<std::string>();
        }
    }
    info.valid = !info.format.empty();
    
    return info;
}

// QemuOptions implementation

QemuOptions QemuOptions::create_default() {
    QemuOptions options;
    options.acceleration_type = AccelerationType::TCG; // Safe default
    options.ssh_port = 0; // Will be allocated
    options.vnc_port = 0; // Will be allocated
    options.enable_serial_output = false;
    return options;
}

QemuOptions QemuOptions::create_for_vm(const VMConfiguration& config) {
    QemuOptions options = create_default();
    
    // Set acceleration based on system capabilities, unless the VM opted out
    options.acceleration_type = config.acceleration_enabled()
        ? QemuAdapter::detect_best_acceleration()
        : AccelerationType::TCG;
    
    // The allocated SSH port; it was previously never passed through, so
    // no hostfwd was emitted and SSH could not reach the guest.
    options.ssh_port = config.network_config().ssh_port;
    if (config.vnc_enabled() && config.network_config().vnc_port) {
        options.vnc_port = *config.network_config().vnc_port;
    }
    
    return options;
}

bool QemuOptions::validate() const {
    // Check required paths exist
    if (!disk_image_path.empty() && !std::filesystem::exists(disk_image_path)) {
        return false;
    }
    
    if (!cloud_init_iso_path.empty() && !std::filesystem::exists(cloud_init_iso_path)) {
        return false;
    }
    
    if (!firmware_path.empty() && !std::filesystem::exists(firmware_path)) {
        return false;
    }
    
    // Validate port numbers
    if (ssh_port != 0 && (ssh_port < 1024 || ssh_port > 65535)) {
        return false;
    }
    
    if (vnc_port != 0 && (vnc_port < 5900 || vnc_port > 5999)) {
        return false;
    }
    
    return true;
}

} // namespace scratchpad::infrastructure