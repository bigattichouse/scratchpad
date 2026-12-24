#include "scratchpad/domain/vm/vm_configuration.hpp"
#include "scratchpad/errors.hpp"
#include <algorithm>
#include <filesystem>
#include <cctype>
#include <set>

namespace scratchpad {

VMConfiguration::VMConfiguration()
    : memory_(MemoryAmount::megabytes(512))
    , disk_size_(DiskSize::gigabytes(10))
    , disk_mode_(DiskMode::Ephemeral)
    , base_image_(ImageType::Ubuntu)
    , cpu_cores_(2)
    , enable_acceleration_(true)
    , enable_networking_(true)
    , enable_ssh_(true)
    , enable_vnc_(false) {
    
    // Set default network configuration
    network_config_.ssh_port = 0; // Will be allocated automatically
    network_config_.enable_port_forwarding = true;
}

VMConfiguration::VMConfiguration(const VMId& vm_id, ImageType base_image)
    : VMConfiguration() {
    vm_id_ = vm_id;
    base_image_ = base_image;
}

void VMConfiguration::set_memory(const MemoryAmount& memory) {
    if (memory.bytes == 0) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument, 
                      "Memory allocation cannot be zero", vm_id_.value());
    }
    
    // Minimum 64MB, maximum 64GB for safety
    static const uint64_t MIN_MEMORY = 64ULL * 1024 * 1024;
    static const uint64_t MAX_MEMORY = 64ULL * 1024 * 1024 * 1024;
    
    if (memory.bytes < MIN_MEMORY) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument,
                      "Memory allocation must be at least 64MB", vm_id_.value());
    }
    
    if (memory.bytes > MAX_MEMORY) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument,
                      "Memory allocation cannot exceed 64GB", vm_id_.value());
    }
    
    memory_ = memory;
}

void VMConfiguration::set_disk_size(const DiskSize& disk_size) {
    if (disk_size.bytes == 0) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument,
                      "Disk size cannot be zero", vm_id_.value());
    }
    
    // Minimum 1GB, maximum 1TB for safety
    static const uint64_t MIN_DISK = 1ULL * 1024 * 1024 * 1024;
    static const uint64_t MAX_DISK = 1024ULL * 1024 * 1024 * 1024;
    
    if (disk_size.bytes < MIN_DISK) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument,
                      "Disk size must be at least 1GB", vm_id_.value());
    }
    
    if (disk_size.bytes > MAX_DISK) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument,
                      "Disk size cannot exceed 1TB", vm_id_.value());
    }
    
    disk_size_ = disk_size;
}

void VMConfiguration::set_cpu_cores(uint32_t cores) {
    if (cores == 0) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument,
                      "CPU cores cannot be zero", vm_id_.value());
    }
    
    if (cores > 32) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument,
                      "CPU cores cannot exceed 32", vm_id_.value());
    }
    
    cpu_cores_ = cores;
}

void VMConfiguration::set_network_configuration(const NetworkConfiguration& config) {
    // Validate SSH port (must be in valid range). An SSH-less VM has no
    // SSH port, so 0 ("none") is accepted only when SSH is disabled.
    const bool no_ssh_port = !enable_ssh_ && config.ssh_port == 0;
    if (!no_ssh_port && config.ssh_port < 1024) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument,
                      "SSH port must be between 1024 and 65535", vm_id_.value());
    }
    
    if (config.vnc_port.has_value()) {
        auto vnc_port = config.vnc_port.value();
        if (vnc_port < 5900) {
            THROW_VM_ERROR(ErrorCode::InvalidArgument,
                          "VNC port must be between 5900 and 5999", vm_id_.value());
        }
    }
    
    network_config_ = config;
}

void VMConfiguration::add_package(const std::string& package) {
    if (package.empty()) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument,
                      "Package name cannot be empty", vm_id_.value());
    }
    
    // Check if package already exists
    auto it = std::find(packages_.begin(), packages_.end(), package);
    if (it == packages_.end()) {
        packages_.push_back(package);
    }
}

void VMConfiguration::remove_package(const std::string& package) {
    packages_.erase(
        std::remove(packages_.begin(), packages_.end(), package),
        packages_.end()
    );
}

void VMConfiguration::set_packages(const PackageList& packages) {
    // Validate all package names
    for (const auto& package : packages) {
        if (package.empty()) {
            THROW_VM_ERROR(ErrorCode::InvalidArgument,
                          "Package name cannot be empty", vm_id_.value());
        }
    }
    
    packages_ = packages;
}

void VMConfiguration::add_environment_variable(const std::string& name, const std::string& value) {
    if (name.empty()) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument,
                      "Environment variable name cannot be empty", vm_id_.value());
    }
    
    environment_variables_[name] = value;
}

void VMConfiguration::remove_environment_variable(const std::string& name) {
    environment_variables_.erase(name);
}

void VMConfiguration::add_custom_command(const std::string& command) {
    if (command.empty()) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument,
                      "Custom command cannot be empty", vm_id_.value());
    }
    
    custom_commands_.push_back(command);
}

void VMConfiguration::set_work_directory(const std::string& directory) {
    if (!directory.empty()) {
        // Basic validation - should be absolute path
        if (directory[0] != '/') {
            THROW_VM_ERROR(ErrorCode::InvalidArgument,
                          "Work directory must be an absolute path", vm_id_.value());
        }
    }
    
    work_directory_ = directory;
}

bool VMConfiguration::validate() const {
    std::vector<std::string> errors;
    
    // Validate VM ID
    if (vm_id_.empty()) {
        errors.push_back("VM ID is required");
    }
    
    // Validate memory (already validated in setter, but double-check)
    if (memory_.bytes == 0) {
        errors.push_back("Memory allocation must be greater than zero");
    }
    
    // Validate disk size
    if (disk_size_.bytes == 0) {
        errors.push_back("Disk size must be greater than zero");
    }
    
    // Validate CPU cores
    if (cpu_cores_ == 0) {
        errors.push_back("CPU cores must be greater than zero");
    }
    
    // Validate network configuration
    if (enable_ssh_ && enable_networking_) {
        if (network_config_.ssh_port != 0) {
            if (network_config_.ssh_port < 1024) {
                errors.push_back("SSH port must be between 1024 and 65535");
            }
        }
    }
    
    if (enable_vnc_ && network_config_.vnc_port.has_value()) {
        auto vnc_port = network_config_.vnc_port.value();
        if (vnc_port < 5900) {
            errors.push_back("VNC port must be between 5900 and 5999");
        }
    }
    
    // Validate packages
    for (const auto& package : packages_) {
        if (package.empty()) {
            errors.push_back("Package names cannot be empty");
            break;
        }
    }
    
    // Validate environment variables
    for (const auto& [name, value] : environment_variables_) {
        if (name.empty()) {
            errors.push_back("Environment variable names cannot be empty");
            break;
        }
    }
    
    // Validate work directory
    if (!work_directory_.empty()) {
        if (work_directory_[0] != '/') {
            errors.push_back("Work directory must be an absolute path");
        }
    }
    
    collect_os_dev_errors(errors);

    if (!errors.empty()) {
        std::string combined_errors;
        for (const auto& error : errors) {
            if (!combined_errors.empty()) combined_errors += "; ";
            combined_errors += error;
        }
        THROW_VM_ERROR(ErrorCode::ConfigurationError,
                      "VM configuration validation failed: " + combined_errors,
                      vm_id_.value());
    }
    
    return true;
}

namespace {

// sockaddr_un::sun_path is 108 bytes on Linux, including the terminating NUL.
constexpr size_t MAX_UNIX_SOCKET_PATH = 107;

bool is_channel_name_char(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-';
}

} // namespace

void VMConfiguration::add_disk(const DiskAttachment& disk) {
    if (disk.path.empty()) {
        THROW_VM_ERROR(ErrorCode::InvalidArgument, "Disk path cannot be empty", vm_id_.value());
    }
    disks_.push_back(disk);
}

NetworkMode VMConfiguration::network_mode() const {
    if (!enable_networking_) {
        return NetworkMode::None;
    }
    return network_config_.mode.value_or(NetworkMode::User);
}

void VMConfiguration::collect_os_dev_errors(std::vector<std::string>& errors) const {
    namespace fs = std::filesystem;

    // Boot
    switch (boot_config_.mode) {
        case BootMode::Direct:
            if (boot_config_.kernel_path.empty()) {
                errors.push_back("Direct boot requires a kernel path");
            } else if (!fs::is_regular_file(boot_config_.kernel_path)) {
                errors.push_back("Kernel not found: " + boot_config_.kernel_path);
            }
            if (!boot_config_.initrd_path.empty() && !fs::is_regular_file(boot_config_.initrd_path)) {
                errors.push_back("Initrd not found: " + boot_config_.initrd_path);
            }
            break;
        case BootMode::Iso:
            if (boot_config_.iso_path.empty()) {
                errors.push_back("ISO boot requires an ISO path");
            } else if (!fs::is_regular_file(boot_config_.iso_path)) {
                errors.push_back("ISO not found: " + boot_config_.iso_path);
            }
            break;
        case BootMode::Disk:
            break;
    }
    if (boot_config_.mode != BootMode::Direct &&
        (!boot_config_.initrd_path.empty() || !boot_config_.kernel_cmdline.empty())) {
        errors.push_back("An initrd or kernel command line needs direct boot");
    }
    if (!boot_config_.ovmf_vars_path.empty() && boot_config_.ovmf_code_path.empty()) {
        errors.push_back("UEFI vars need UEFI code (ovmf_code_path)");
    }
    if (!boot_config_.ovmf_code_path.empty() && !boot_config_.bios_path.empty()) {
        errors.push_back("Use either a BIOS or UEFI firmware, not both");
    }
    for (const auto* firmware : {&boot_config_.bios_path, &boot_config_.ovmf_code_path,
                                 &boot_config_.ovmf_vars_path}) {
        if (!firmware->empty() && !fs::is_regular_file(*firmware)) {
            errors.push_back("Firmware not found: " + *firmware);
        }
    }

    // Disks
    std::set<std::string> disk_ids;
    for (const auto& disk : disks_) {
        if (disk.path.empty()) {
            errors.push_back("Disk path cannot be empty");
        } else if (!fs::exists(disk.path)) {
            errors.push_back("Disk not found: " + disk.path);
        }
        if (!disk.id.empty() && !disk_ids.insert(disk.id).second) {
            errors.push_back("Duplicate disk id: " + disk.id);
        }
        if (disk.format == DiskFormat::Iso && disk.snapshot) {
            errors.push_back("An ISO disk is read-only and cannot use snapshot");
        }
    }

    const auto sata_count = std::count_if(disks_.begin(), disks_.end(), [](const DiskAttachment& d) {
        return d.interface == DiskInterface::Sata;
    });
    if (sata_count > 6) {
        errors.push_back("At most 6 SATA disks (one AHCI controller)");
    }

    // Channels
    int vsock_count = 0;
    std::set<std::string> channel_names;
    for (const auto& channel : channels_) {
        if (channel.kind == ChannelKind::Vsock) {
            ++vsock_count;
            if (channel.guest_cid < 3) {
                errors.push_back("Vsock guest CID must be 3 or more (0, 1 and 2 are reserved)");
            }
            continue;
        }
        if (channel.name.empty() ||
            !std::all_of(channel.name.begin(), channel.name.end(), is_channel_name_char)) {
            errors.push_back("Virtio-serial name must be non-empty and use only [A-Za-z0-9._-]: " +
                             channel.name);
        } else if (!channel_names.insert(channel.name).second) {
            errors.push_back("Duplicate virtio-serial name: " + channel.name);
        }
        if (channel.host_socket_path.empty()) {
            errors.push_back("Virtio-serial channel needs a host socket path");
        } else if (channel.host_socket_path.size() > MAX_UNIX_SOCKET_PATH) {
            errors.push_back("Socket path is longer than 107 bytes (AF_UNIX limit): " +
                             channel.host_socket_path);
        }
        if (channel.wait_for_client && !channel.is_server) {
            errors.push_back("wait_for_client needs is_server");
        }
    }
    if (vsock_count > 1) {
        errors.push_back("At most one vsock device per VM");
    }

    // Serial
    if (serial_config_) {
        const auto& serial = *serial_config_;
        switch (serial.mode) {
            case SerialMode::File:
            case SerialMode::UnixSocket:
                if (serial.path.empty()) {
                    errors.push_back("Serial file or socket mode needs a path");
                }
                // The legacy -serial syntax has no escape for ','.
                if (serial.path.find(',') != std::string::npos) {
                    errors.push_back("Serial path cannot contain ','");
                }
                if (serial.mode == SerialMode::UnixSocket && serial.path.size() > MAX_UNIX_SOCKET_PATH) {
                    errors.push_back("Socket path is longer than 107 bytes (AF_UNIX limit): " +
                                     serial.path);
                }
                break;
            case SerialMode::TcpSocket:
                if (serial.port == 0) {
                    errors.push_back("Serial TCP mode needs a port");
                }
                if (serial.host_addr.empty() || serial.host_addr.find(',') != std::string::npos) {
                    errors.push_back("Serial TCP mode needs a host address without ','");
                }
                break;
            default:
                break;
        }
        if (!serial.ready_pattern.empty() && serial.mode != SerialMode::File) {
            errors.push_back("A serial ready pattern needs serial File mode");
        }
    }

    // Network
    for (const auto& fwd : network_config_.port_forwards) {
        if (fwd.protocol != "tcp" && fwd.protocol != "udp") {
            errors.push_back("Port forward protocol must be tcp or udp");
        }
        if (fwd.host_port == 0 || fwd.guest_port == 0) {
            errors.push_back("Port forward needs host and guest ports");
        }
        if (fwd.host_addr.empty() || fwd.host_addr.find_first_of(",:-") != std::string::npos) {
            errors.push_back("Port forward host address must be an IPv4 address: " + fwd.host_addr);
        }
    }
    if (!network_config_.port_forwards.empty() && network_mode() == NetworkMode::None) {
        errors.push_back("Port forwards need networking");
    }

    // Machine
    if (machine_config_.arch != Architecture::X86_64) {
        errors.push_back("Only the x86_64 architecture is supported for now");
    }
}

VMConfiguration VMConfiguration::create_direct_boot(const VMId& vm_id,
                                                    const std::string& kernel_path,
                                                    const std::string& initrd_path,
                                                    const std::string& kernel_cmdline) {
    VMConfiguration config;
    config.set_vm_id(vm_id);
    config.set_ssh_enabled(false);
    config.set_networking_enabled(false);
    config.set_vnc_enabled(false);

    BootConfiguration boot;
    boot.mode = BootMode::Direct;
    boot.kernel_path = kernel_path;
    boot.initrd_path = initrd_path;
    boot.kernel_cmdline = kernel_cmdline;
    boot.direct_diskless = true;
    config.set_boot_configuration(boot);
    return config;
}

VMConfiguration VMConfiguration::create_minimal(const VMId& vm_id, ImageType base_image) {
    VMConfiguration config(vm_id, base_image);
    config.set_memory(MemoryAmount::megabytes(256));
    config.set_disk_size(DiskSize::gigabytes(5));
    config.set_cpu_cores(1);
    config.set_disk_mode(DiskMode::Ephemeral);
    return config;
}

VMConfiguration VMConfiguration::create_for_linux(const VMId& vm_id,
                                                  const std::string& image_name,
                                                  const MemoryAmount& memory,
                                                  const DiskSize& disk_size,
                                                  uint32_t cpu_cores) {
    VMConfiguration config(vm_id, image_type_from_string(image_name));
    config.set_memory(memory);
    config.set_disk_size(disk_size);
    config.set_cpu_cores(cpu_cores);
    return config;
}

VMConfiguration VMConfiguration::create_development(const VMId& vm_id, ImageType base_image) {
    VMConfiguration config(vm_id, base_image);
    config.set_memory(MemoryAmount::gigabytes(2));
    config.set_disk_size(DiskSize::gigabytes(20));
    config.set_cpu_cores(4);
    config.set_disk_mode(DiskMode::Persistent);
    
    // Add common development packages
    if (base_image == ImageType::Ubuntu || base_image == ImageType::Ubuntu2204) {
        config.add_package("curl");
        config.add_package("wget");
        config.add_package("git");
        config.add_package("vim");
        config.add_package("build-essential");
    } else if (base_image == ImageType::Alpine || base_image == ImageType::Alpine317) {
        config.add_package("curl");
        config.add_package("wget");
        config.add_package("git");
        config.add_package("vim");
        config.add_package("build-base");
    } else {
        // Default packages for other distributions
        config.add_package("curl");
        config.add_package("wget");
        config.add_package("git");
        config.add_package("vim");
    }
    
    return config;
}

VMConfiguration VMConfiguration::create_testing(const VMId& vm_id, ImageType base_image) {
    VMConfiguration config(vm_id, base_image);
    config.set_memory(MemoryAmount::megabytes(512));
    config.set_disk_size(DiskSize::gigabytes(10));
    config.set_cpu_cores(2);
    config.set_disk_mode(DiskMode::Ephemeral); // Always ephemeral for testing
    
    // Add testing-specific environment
    config.add_environment_variable("NODE_ENV", "test");
    config.add_environment_variable("PYTHONPATH", "/opt/test");
    
    return config;
}

MemoryAmount VMConfiguration::get_recommended_memory_for_image(ImageType image_type) {
    switch (image_type) {
        case ImageType::Alpine:
        case ImageType::Alpine317:
            return MemoryAmount::megabytes(256);
        case ImageType::Ubuntu:
        case ImageType::Ubuntu2204:
            return MemoryAmount::megabytes(512);
        case ImageType::Debian:
            return MemoryAmount::megabytes(512);
        case ImageType::CentOS8:
            return MemoryAmount::megabytes(768);
        case ImageType::WindowsServer2022:
            return MemoryAmount::gigabytes(2);
        default:
            return MemoryAmount::megabytes(512);
    }
}

DiskSize VMConfiguration::get_recommended_disk_for_image(ImageType image_type) {
    switch (image_type) {
        case ImageType::Alpine:
        case ImageType::Alpine317:
            return DiskSize::gigabytes(5);
        case ImageType::Ubuntu:
        case ImageType::Ubuntu2204:
            return DiskSize::gigabytes(10);
        case ImageType::Debian:
            return DiskSize::gigabytes(10);
        case ImageType::CentOS8:
            return DiskSize::gigabytes(15);
        case ImageType::WindowsServer2022:
            return DiskSize::gigabytes(50);
        default:
            return DiskSize::gigabytes(10);
    }
}

} // namespace scratchpad