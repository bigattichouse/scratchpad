#pragma once

#include "scratchpad/types.hpp"
#include "scratchpad/domain/vm/vm_configuration.hpp"
#include <string>
#include <vector>
#include <chrono>

namespace scratchpad::infrastructure {

/**
 * QEMU configuration options for VM execution
 */
struct QemuOptions {
    // Core configuration
    AccelerationType acceleration_type = AccelerationType::TCG;
    std::string disk_image_path;
    std::string cloud_init_iso_path;
    
    // Network configuration
    PortNumber ssh_port = 0;
    PortNumber vnc_port = 0;
    
    // Display and I/O
    bool enable_serial_output = false;
    std::string serial_log_path;
    
    // Advanced options
    std::string firmware_path;
    std::vector<std::string> extra_args;  // Appended last, verbatim

    // Overrides the detected QEMU binary (tests, custom builds)
    std::string qemu_executable;
    
    /**
     * Create default QEMU options
     * @return Default options
     */
    static QemuOptions create_default();
    
    /**
     * Create QEMU options optimized for specific VM configuration
     * @param config VM configuration
     * @return Optimized options
     */
    static QemuOptions create_for_vm(const VMConfiguration& config);
    
    /**
     * Validate options
     * @return true if options are valid
     */
    bool validate() const;
};

/**
 * Infrastructure adapter for QEMU virtualization
 * 
 * Provides abstraction layer over QEMU command line interface,
 * handles system detection, and manages VM process lifecycle.
 */
class QemuAdapter {
public:
    /**
     * QEMU system capabilities
     */
    struct Capabilities {
        std::string qemu_executable;
        std::string version;
        AccelerationType best_acceleration;
        std::vector<AccelerationType> supported_accelerations;
        bool supports_virtfs = false;
        bool supports_vnc = false;
        bool supports_usb = false;
        bool supports_vsock = false;  // /dev/vhost-vsock is present
    };
    
    /**
     * Disk image information
     */
    struct DiskInfo {
        std::string path;
        bool exists = false;
        bool valid = false;
        std::string format;
        uint64_t size_bytes = 0;
    };

    /**
     * Constructor - automatically detects QEMU capabilities
     */
    QemuAdapter();

    // ========== Command Line Generation ==========

    /**
     * Build QEMU command line arguments
     * @param config VM configuration
     * @param options QEMU-specific options
     * @return Command line arguments vector
     * @throws SystemError if QEMU not found or configuration invalid
     */
    std::vector<std::string> build_command_line(const VMConfiguration& config,
                                               const QemuOptions& options);

    // ========== System Detection ==========

    /**
     * Detect QEMU executable path
     * @return Path to qemu-system-x86_64 executable
     * @throws SystemError if QEMU not found
     */
    static std::string detect_qemu_executable();

    /**
     * Check whether a usable qemu-system binary is present on this system
     * @return true if QEMU was found
     */
    static bool is_qemu_available();

    /**
     * Build the QEMU options appropriate for a VM configuration
     * @param config VM configuration
     * @return Options ready to pass to build_command_line()
     */
    static QemuOptions build_options(const VMConfiguration& config);

    /**
     * Detect best available acceleration
     * @return Best acceleration type for current system
     */
    static AccelerationType detect_best_acceleration();

    /**
     * Check if specific acceleration is available
     * @param accel_type Acceleration type to check
     * @return true if acceleration is available
     */
    static bool is_acceleration_available(AccelerationType accel_type);

    /**
     * Get detected QEMU capabilities
     * @return System capabilities
     */
    const Capabilities& get_capabilities() const { return capabilities_; }

    // ========== Process Execution ==========

    /**
     * Run a program with an argv vector (no shell) and wait for it
     * @param argv Program and arguments; argv[0] is looked up in PATH
     * @param output If non-null, receives stdout; otherwise stdout is discarded
     * @return Exit status, or -1 if the program could not be started
     */
    static int run_program(const std::vector<std::string>& argv, std::string* output = nullptr);

    /**
     * Start a long-running program in the background (no shell)
     * @param argv Program and arguments
     * @param log_path If non-empty, stdout and stderr are appended here;
     *                 otherwise they go to /dev/null. stdin is /dev/null.
     * @return Process ID of the child
     * @throws SystemError if the program cannot be started
     */
    static ProcessId launch(const std::vector<std::string>& argv, const std::string& log_path = "");

    /**
     * Check whether a child started by launch() is still running; reaps it if not
     * @param pid Process ID
     * @param exit_status If non-null and the child has exited, receives its status
     * @return true while the child runs
     */
    static bool is_process_alive(ProcessId pid, int* exit_status = nullptr);

    /**
     * Stop a child: SIGTERM, then SIGKILL after the grace period, then reap
     * @param pid Process ID
     * @param grace Time to wait after SIGTERM
     * @return true if SIGKILL was needed
     */
    static bool terminate(ProcessId pid, std::chrono::milliseconds grace = std::chrono::milliseconds(5000));

    /**
     * Escape a value for a QEMU option list (",": ",,")
     * @param value Raw value such as a host path
     * @return Escaped value
     */
    static std::string escape_option_value(const std::string& value);

    /**
     * Check host prerequisites that QEMU would otherwise report cryptically
     * (for example /dev/vhost-vsock for a vsock channel)
     * @param config VM configuration
     * @return Problems found; empty when the VM can be launched
     */
    std::vector<std::string> check_launch_requirements(const VMConfiguration& config) const;

    // ========== Disk Management ==========

    /**
     * Create overlay disk for ephemeral VMs
     * @param base_image_path Path to base image
     * @param overlay_path Path for new overlay disk
     * @return Path to created overlay disk
     * @throws SystemError if creation fails
     */
    static std::string create_overlay_disk(const std::string& base_image_path,
                                         const std::string& overlay_path);

    /**
     * Remove overlay disk file
     * @param overlay_path Path to overlay disk
     * @throws SystemError if removal fails
     */
    static void remove_overlay_disk(const std::string& overlay_path);

    /**
     * Validate disk image format and integrity
     * @param image_path Path to disk image
     * @return true if image is valid
     */
    static bool validate_disk_image(const std::string& image_path);

    /**
     * Get detailed disk image information
     * @param image_path Path to disk image
     * @return Disk information
     */
    static DiskInfo get_disk_info(const std::string& image_path);

private:
    Capabilities capabilities_;

    // Command line building helpers
    void add_cpu_configuration(std::vector<std::string>& cmd,
                              const VMConfiguration& config,
                              const QemuOptions& options);
    
    void add_acceleration_configuration(std::vector<std::string>& cmd,
                                      AccelerationType accel_type);
    
    void add_disk_configuration(std::vector<std::string>& cmd,
                               const VMConfiguration& config,
                               const QemuOptions& options);
    
    void add_network_configuration(std::vector<std::string>& cmd,
                                  const VMConfiguration& config,
                                  const QemuOptions& options);
    
    void add_display_configuration(std::vector<std::string>& cmd,
                                  const VMConfiguration& config,
                                  const QemuOptions& options);
    
    void add_serial_configuration(std::vector<std::string>& cmd,
                                 const VMConfiguration& config,
                                 const QemuOptions& options);
    
    void add_boot_configuration(std::vector<std::string>& cmd,
                               const VMConfiguration& config,
                               const QemuOptions& options);

    void add_firmware_configuration(std::vector<std::string>& cmd,
                                    const VMConfiguration& config,
                                    const QemuOptions& options);

    void add_extra_disks(std::vector<std::string>& cmd,
                         const VMConfiguration& config);

    void add_channel_configuration(std::vector<std::string>& cmd,
                                   const VMConfiguration& config);

    void add_device_configuration(std::vector<std::string>& cmd,
                                  const VMConfiguration& config);
    
    void add_virtfs_configuration(std::vector<std::string>& cmd,
                                 const std::string& host_path,
                                 const QemuOptions& options);
    
    void add_cloud_init_configuration(std::vector<std::string>& cmd,
                                     const std::string& cloud_init_path);

    // Capability detection helpers
    void detect_qemu_capabilities();
    bool detect_virtfs_support();
    bool detect_vnc_support();
    bool detect_usb_support();
    std::string get_qemu_version();
};

} // namespace scratchpad::infrastructure