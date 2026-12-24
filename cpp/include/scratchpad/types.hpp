#pragma once

#include "scratchpad/domain/vm/vm_id.hpp"

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <chrono>
#include <compare>
#include <cstdint>
#include <functional>
#include <optional>

namespace scratchpad {

// Forward declarations
class VirtualMachine;
class VMConfiguration;
class BaseImage;
class PreparedImage;
class QemuProcess;
class SSHConnection;

// VMId is defined in domain/vm/vm_id.hpp, included above: the resource types
// below store it by value and so need the complete type, not a declaration.
using ProcessId = uint32_t;
using PreparedImageId = std::string;
using PortNumber = uint16_t;

// Resource types
struct MemoryAmount {
    uint64_t bytes = 0;
    
    // Default constructor
    MemoryAmount() = default;
    MemoryAmount(uint64_t b) : bytes(b) {}
    
    static MemoryAmount from_string(const std::string& str);
    static MemoryAmount from_bytes(uint64_t bytes) { return {bytes}; }
    std::string to_string() const;
    
    // Common constructors
    static MemoryAmount megabytes(uint64_t mb) { return {mb * 1024 * 1024}; }
    static MemoryAmount gigabytes(uint64_t gb) { return {gb * 1024 * 1024 * 1024}; }

    MemoryAmount& operator+=(const MemoryAmount& other) { bytes += other.bytes; return *this; }
    MemoryAmount& operator-=(const MemoryAmount& other) { bytes -= other.bytes; return *this; }
    friend MemoryAmount operator+(MemoryAmount a, const MemoryAmount& b) { return a += b; }
    friend bool operator==(const MemoryAmount& a, const MemoryAmount& b) { return a.bytes == b.bytes; }
    friend auto operator<=>(const MemoryAmount& a, const MemoryAmount& b) { return a.bytes <=> b.bytes; }
};

struct DiskSize {
    uint64_t bytes = 0;
    
    // Default constructor
    DiskSize() = default;
    DiskSize(uint64_t b) : bytes(b) {}
    
    static DiskSize from_string(const std::string& str);
    static DiskSize from_bytes(uint64_t bytes) { return {bytes}; }
    std::string to_string() const;
    
    // Common constructors
    static DiskSize megabytes(uint64_t mb) { return {mb * 1024 * 1024}; }
    static DiskSize gigabytes(uint64_t gb) { return {gb * 1024 * 1024 * 1024}; }

    DiskSize& operator+=(const DiskSize& other) { bytes += other.bytes; return *this; }
    DiskSize& operator-=(const DiskSize& other) { bytes -= other.bytes; return *this; }
    friend DiskSize operator+(DiskSize a, const DiskSize& b) { return a += b; }
    friend bool operator==(const DiskSize& a, const DiskSize& b) { return a.bytes == b.bytes; }
    friend auto operator<=>(const DiskSize& a, const DiskSize& b) { return a.bytes <=> b.bytes; }
};

// Port range for resource allocation
struct PortRange {
    PortNumber start = 0;
    PortNumber end = 0;
    
    // Default constructor
    PortRange() = default;
    PortRange(PortNumber s, PortNumber e) : start(s), end(e) {}
    
    bool contains(PortNumber port) const noexcept {
        return port >= start && port <= end;
    }
    
    size_t size() const noexcept {
        return end - start + 1;
    }
};

// VM execution modes
enum class DiskMode {
    Ephemeral,   // Changes discarded on shutdown
    Persistent   // Changes saved to disk
};

enum class VMStatus {
    Stopped,
    Starting,
    Running,
    Stopping,
    Crashed,
    Error
};

enum class AccelerationType {
    KVM,    // Linux KVM
    HVF,    // macOS Hypervisor Framework
    WHPX,   // Windows Hypervisor Platform
    TCG     // QEMU TCG (software emulation)
};

enum class ImageType {
    Ubuntu,
    Ubuntu2204,
    Alpine,
    Alpine317,
    Debian,
    CentOS8,
    WindowsServer2022
};

/**
 * Human-readable name for an image type, e.g. "ubuntu-22.04"
 */
std::string image_type_to_string(ImageType type);

/**
 * Parse an image name back to its type
 * @throws ValidationError if the name is not recognised
 */
ImageType image_type_from_string(const std::string& name);

// Command execution results
struct CommandResult {
    int exit_code;
    std::string stdout_output;
    std::string stderr_output;
    std::chrono::milliseconds execution_time;
    
    bool success() const noexcept {
        return exit_code == 0;
    }
};

// Guest network modes
enum class NetworkMode {
    None,           // No network device at all (air-gapped)
    User,           // SLIRP user networking with full outbound access
    UserRestricted  // SLIRP with restrict=on: host forwards only, no outbound
};

// Host-to-guest port forward on user networking
struct PortForward {
    std::string protocol = "tcp";        // "tcp" or "udp"
    std::string host_addr = "127.0.0.1"; // Never 0.0.0.0 unless asked for
    PortNumber host_port = 0;
    PortNumber guest_port = 0;
};

// Network configuration
struct NetworkConfiguration {
    PortNumber ssh_port = 0;
    std::optional<PortNumber> vnc_port;
    bool enable_port_forwarding = true;
    // Unset keeps the historical behavior: User when networking is enabled.
    std::optional<NetworkMode> mode;
    std::vector<PortForward> port_forwards;
};

// ========== OS development: boot, storage, channels, serial, machine ==========

enum class BootMode {
    Disk,    // -boot c from the primary disk
    Direct,  // -kernel [-initrd] [-append]
    Iso      // Boot from a CD-ROM image
};

struct BootConfiguration {
    BootMode mode = BootMode::Disk;
    std::string kernel_path;      // Required when mode == Direct
    std::string initrd_path;      // Optional
    std::string kernel_cmdline;   // Optional, one argv entry to -append
    std::string iso_path;         // Required when mode == Iso
    std::string bios_path;        // Optional legacy -bios
    std::string ovmf_code_path;   // Optional UEFI code (read-only pflash)
    std::string ovmf_vars_path;   // Optional UEFI vars (writable pflash)
    bool direct_diskless = false; // Direct boot without the primary disk
};

enum class DiskFormat { Qcow2, Raw, Iso };
enum class DiskInterface { Virtio, Nvme, Sata, Ide, Usb };

struct DiskAttachment {
    std::string path;
    DiskFormat format = DiskFormat::Qcow2;
    DiskInterface interface = DiskInterface::Virtio;
    bool read_only = false;
    bool snapshot = false;  // Writes are discarded when QEMU exits
    std::string serial;     // Optional device serial
    std::string id;         // Optional drive id; generated when empty
};

enum class ChannelKind {
    Vsock,        // vhost-vsock-pci with a guest CID
    VirtioSerial  // virtserialport backed by a host AF_UNIX socket
};

struct VirtioChannel {
    ChannelKind kind = ChannelKind::VirtioSerial;
    uint32_t guest_cid = 0;       // Vsock: must be >= 3 (0, 1, 2 are reserved)
    std::string name;             // VirtioSerial: /dev/virtio-ports/<name>
    std::string host_socket_path; // VirtioSerial: AF_UNIX path on the host
    bool is_server = false;       // QEMU listens instead of connecting
    bool wait_for_client = false; // With is_server: block startup until a client connects

    static VirtioChannel vsock(uint32_t cid) {
        VirtioChannel c;
        c.kind = ChannelKind::Vsock;
        c.guest_cid = cid;
        return c;
    }
    static VirtioChannel virtio_serial(const std::string& name, const std::string& socket_path,
                                       bool server = false, bool wait = false) {
        VirtioChannel c;
        c.kind = ChannelKind::VirtioSerial;
        c.name = name;
        c.host_socket_path = socket_path;
        c.is_server = server;
        c.wait_for_client = wait;
        return c;
    }
};

enum class SerialMode {
    None,       // -serial null
    Stdio,      // -serial stdio
    MonStdio,   // -serial mon:stdio (Ctrl-A c for the monitor)
    File,       // -serial file:<path>
    UnixSocket, // -serial unix:<path>,server=on,wait=off
    TcpSocket   // -serial tcp:<addr>:<port>,server=on,wait=off
};

struct SerialConfig {
    SerialMode mode = SerialMode::None;
    std::string path;                    // File and UnixSocket
    std::string host_addr = "127.0.0.1"; // TcpSocket
    PortNumber port = 0;                 // TcpSocket
    // SSH-less readiness: with File mode, wait until the log matches this
    // ECMAScript regex. Empty means a process-liveness check only.
    std::string ready_pattern;
    std::chrono::milliseconds ready_timeout{30000};
};

enum class Architecture { X86_64, Aarch64, Riscv64 };

struct MachineConfiguration {
    Architecture arch = Architecture::X86_64;
    std::string machine_type;      // Empty: "pc" on x86_64
    std::string cpu_model;         // Empty: "host" with acceleration, "qemu64" on TCG
    bool enable_rng = false;       // virtio-rng-pci fed from /dev/urandom
    bool enable_watchdog = false;  // i6300esb
    bool enable_audio = false;     // intel-hda + hda-duplex on a null backend
    bool enable_gpu = false;       // virtio-gpu-pci
    bool enable_usb = false;       // qemu-xhci
};

// Resource limits and usage
struct ResourceLimits {
    MemoryAmount max_memory = MemoryAmount::gigabytes(8);
    DiskSize max_disk_size = DiskSize::gigabytes(100);
    DiskSize max_disk = DiskSize::gigabytes(100); // Alias for compatibility
    uint32_t max_cpu_cores = 4;
    PortRange port_range = {2222, 9999};
    uint32_t max_vms = 10;
    uint32_t max_ports = 1000;
};

struct ResourceUsage {
    MemoryAmount memory_used;
    DiskSize disk_used;
    double cpu_percent = 0.0;
    uint64_t network_rx_bytes = 0;
    uint64_t network_tx_bytes = 0;
    uint32_t active_processes = 0;
    std::vector<PortNumber> allocated_ports;

    uint32_t running_vms = 0;
    uint32_t total_vms = 0;
    // Per-VM activity counters, reported by VMManager::get_vm_info()
    uint64_t commands_executed = 0;
    uint64_t files_transferred = 0;
    std::chrono::milliseconds uptime{0};
    // Sized quantities, not raw byte counts: callers format these via
    // to_string() and compare them against ResourceLimits, which are also
    // MemoryAmount/DiskSize.
    MemoryAmount allocated_memory;
    DiskSize allocated_disk;
    uint32_t allocated_cpu_cores = 0;
};

// Health check results
struct HealthStatus {
    bool process_running;
    bool ssh_responsive;
    bool disk_accessible;
    std::optional<std::chrono::milliseconds> uptime;
    std::string status_message;
};

struct HealthReport {
    std::string vm_id;
    VMStatus status;
    HealthStatus health;
    std::chrono::system_clock::time_point last_check;
};

// System information
struct SystemLimits {
    ResourceLimits hardware_limits;
    AccelerationType available_acceleration;
    std::vector<ImageType> supported_images;
    bool has_kvm_support;
    bool has_ssh_client;
    bool has_qemu;
};

// Package management
using PackageList = std::vector<std::string>;

// Image management types
struct ImageInfo {
    std::string name;
    ImageType type;
    std::string description;
    DiskSize size;
    bool is_available = false;
    bool is_local = false;
    std::string checksum;
    std::string url;
    std::string version;
    std::chrono::system_clock::time_point created_at;
    std::chrono::system_clock::time_point last_modified;
    std::string architecture;
    std::string os_family;
    bool is_downloaded = false;
    bool is_prepared = false;
    std::string local_path;
};

struct OverlayDisk {
    std::string name;
    std::string path;
    DiskSize size;
    std::string base_image;
    std::chrono::system_clock::time_point created_at;
    bool is_active = false;
};

struct ProgressInfo {
    size_t bytes_downloaded = 0;
    size_t total_bytes = 0;
    std::string status_message;
    double progress_percent = 0.0;
    
    // Convenience constructor
    ProgressInfo(double percent, const std::string& message) 
        : status_message(message), progress_percent(percent) {}
    
    // Default constructor
    ProgressInfo() = default;
};

// Resource management types
struct ResourceRequest {
    VMId vm_id;
    MemoryAmount memory;
    DiskSize disk;
    uint32_t cpu_cores;
    PortRange port_range = {20000, 30000};
};

struct ResourceAllocation {
    VMId vm_id;
    MemoryAmount memory;
    DiskSize disk;
    uint32_t cpu_cores;
    PortNumber ssh_port = 0;
    std::optional<PortNumber> vnc_port;
    std::chrono::system_clock::time_point allocated_at;
};

struct SystemResources {
    MemoryAmount total_memory;
    DiskSize total_disk;
    uint32_t total_cpu_cores;
    PortRange available_port_range;
    double cpu_usage_percent = 0.0;
    double memory_usage_percent = 0.0;
    double disk_usage_percent = 0.0;
};

struct MemoryUsage {
    size_t used_bytes = 0;
    size_t total_bytes = 0;
    double usage_percent = 0.0;
    std::vector<std::string> top_consumers;

    // Tracking for explicitly managed allocations (ResourceManager::allocate_memory)
    size_t total_allocated = 0;
    std::map<std::string, size_t> allocations_by_purpose;
};

enum class ResourceEventType {
    Allocated,
    Deallocated,
    LimitExceeded,
    SystemLow,
    SystemCritical,
    MemoryThresholdExceeded,
    DiskThresholdExceeded,
    CPUThresholdExceeded
};

struct ResourceEvent {
    ResourceEventType type = ResourceEventType::Allocated;
    std::string message;
    ResourceUsage current_usage;
};

using ResourceCallback = std::function<void(const ResourceEvent& event)>;

/**
 * Context a command is executed under: timeout, working directory and
 * environment. Defined here rather than in command_execution.hpp because both
 * the domain layer (CommandExecution) and the infrastructure layer (SSHClient)
 * take it by reference. Implemented in types_impl.cpp.
 */
struct ExecutionContext {
    std::chrono::milliseconds timeout{300000}; // 5 minutes
    bool capture_output = true;
    std::optional<std::string> working_directory;
    std::map<std::string, std::string> environment_vars;

    static ExecutionContext create_default();
    static ExecutionContext create_with_timeout(std::chrono::milliseconds timeout);
    static ExecutionContext create_with_directory(const std::string& working_dir);
    static ExecutionContext create_with_environment(
        const std::map<std::string, std::string>& env_vars);

    /**
     * @return true if the timeout is positive, the working directory (when set)
     *         is absolute, and no environment variable name is empty
     */
    bool validate() const;

    void add_environment_variable(const std::string& name, const std::string& value);
    void remove_environment_variable(const std::string& name);
    std::optional<std::string> get_environment_variable(const std::string& name) const;
};

// SSH credentials and configuration
struct SSHCredentials {
    std::string username;
    std::string private_key_path;
    std::string public_key_path;
    PortNumber port = 22;
    std::chrono::milliseconds timeout{30000};

    /**
     * @return true if username and private key are set, the port is in range
     *         and the timeout is positive
     */
    bool validate() const;

    // Factory methods
    static SSHCredentials create_with_key_files(
        const std::string& username,
        const std::string& private_key_path,
        const std::string& public_key_path,
        PortNumber port,
        std::chrono::milliseconds timeout = std::chrono::milliseconds{30000}
    );
    
    static SSHCredentials create_default(
        const std::string& username,
        PortNumber port
    );
};

// Image source information
struct ImageSource {
    std::string url;
    std::string filename;
    std::string checksum;
    ImageType type;
    std::string default_username;
};

// Provisioning configuration
struct ProvisioningConfig {
    ImageType base_image;
    PackageList packages;
    std::vector<std::string> custom_commands;
    std::string timezone = "UTC";
    bool update_packages = true;
    bool install_essential_tools = true;
};

// Forward declaration for VMInfo - defined in vm_manager.hpp
struct VMInfo;

// File copy parameters
struct CopyParams {
    std::string source;
    std::string destination;
    bool recursive = false;
    bool preserve_permissions = true;
    std::chrono::milliseconds timeout{30000};
};

// Error types and codes
enum class ErrorCode {
    Success = 0,
    
    // VM errors (100-199)
    VMNotFound = 100,
    VMAlreadyExists = 101,
    VMNotRunning = 102,
    VMStartupFailed = 103,
    VMShutdownFailed = 104,
    
    // Process errors (200-299)
    ProcessNotFound = 200,
    ProcessStartFailed = 201,
    ProcessKillFailed = 202,
    QemuNotFound = 203,
    
    // SSH errors (300-399)
    SSHConnectionFailed = 300,
    SSHAuthenticationFailed = 301,
    SSHCommandFailed = 302,
    SSHKeyNotFound = 303,
    
    // Image errors (400-499)
    ImageNotFound = 400,
    ImageDownloadFailed = 401,
    ImageCorrupted = 402,
    ProvisioningFailed = 403,
    
    // Resource errors (500-599)
    OutOfMemory = 500,
    OutOfDiskSpace = 501,
    PortUnavailable = 502,
    InsufficientResources = 503,
    
    // System errors (600-699)
    FileSystemError = 600,
    NetworkError = 601,
    PermissionDenied = 602,
    ConfigurationError = 603,
    
    // Generic errors (900-999)
    InvalidArgument = 900,
    NotImplemented = 901,
    InternalError = 902,
    UnknownError = 999
};

} // namespace scratchpad