#pragma once

#include "types.hpp"
#include "errors.hpp"
#include "domain/vm/vm_id.hpp"
#include "domain/vm/vm_configuration.hpp"
#include <memory>
#include <vector>
#include <functional>
#include <future>
#include <map>
#include <optional>
#include <chrono>

namespace scratchpad {

// VM information structure for API responses
struct VMInfo {
    VMId vm_id;
    VMStatus status;
    VMConfiguration configuration;
    ResourceUsage statistics;
    std::chrono::system_clock::time_point created_at;
    std::optional<std::chrono::system_clock::time_point> started_at;
};

/**
 * Main interface for virtual machine management
 *
 * This class provides the primary API for creating, managing, and interacting
 * with virtual machines. It encapsulates all VM lifecycle operations.
 *
 * Like ImageManager and ResourceManager this is an abstract interface; obtain
 * an instance via ServiceFactory::create_vm_manager(), which returns the
 * VMManagerImpl defined in the library's application layer.
 */
class VMManager {
public:
    /**
     * Configuration options for VMManager
     */
    struct Options {
        std::string vm_directory = "";
        std::string ssh_keys_directory = "";
        ResourceLimits default_limits{};
        bool enable_health_monitoring = true;
        std::chrono::milliseconds health_check_interval{30000};

        Options() = default;
    };

    /**
     * VM creation parameters
     */
    struct CreateParams {
        VMId vm_id;
        ImageType base_image;
        std::string image_name;
        MemoryAmount memory = MemoryAmount::megabytes(512);
        DiskSize disk_size = DiskSize::gigabytes(10);
        uint32_t cpu_cores = 1;
        DiskMode disk_mode = DiskMode::Ephemeral;
        std::optional<std::string> work_directory;
        NetworkConfiguration network_config{};
        bool auto_start = false;
        // When set, this configuration is used as given (direct boot,
        // channels, serial, SSH-less VMs) and image_name, memory,
        // disk_size and cpu_cores are ignored. Its VM ID is replaced by
        // the generated one.
        std::optional<VMConfiguration> configuration;
        // Where QEMU's own stdout/stderr go; empty means /dev/null.
        std::string qemu_log_path;
    };

    /**
     * VM execution parameters for commands
     */
    struct ExecuteParams {
        std::string command;
        std::optional<std::string> working_directory;
        std::chrono::milliseconds timeout{300000}; // 5 minutes default
        bool capture_output = true;
        std::map<std::string, std::string> environment_vars;
    };

    // Status callback type for async operations
    using StatusCallback = std::function<void(const VMId&, VMStatus, const std::string&)>;

public:
    virtual ~VMManager() = default;

    // Non-copyable (implementations own running QEMU processes)
    VMManager(const VMManager&) = delete;
    VMManager& operator=(const VMManager&) = delete;

    // ========== VM Lifecycle Operations ==========

    /**
     * Create a new virtual machine
     * @return Identifier of the created VM
     * @throws VMError if creation fails
     */
    virtual VMId create_vm(const CreateParams& params) = 0;

    /**
     * Destroy a virtual machine and delete all its data
     * @throws VMError if the VM doesn't exist
     */
    virtual void destroy_vm(const VMId& vm_id) = 0;

    /**
     * Start an existing virtual machine
     * @throws VMError if the VM doesn't exist or fails to start
     */
    virtual void start_vm(const VMId& vm_id) = 0;

    /**
     * Stop a running virtual machine
     * @throws VMError if the VM doesn't exist or the stop fails
     */
    virtual void stop_vm(const VMId& vm_id) = 0;

    /**
     * Stop and start a virtual machine
     * @throws VMError if the VM doesn't exist or the restart fails
     */
    virtual void restart_vm(const VMId& vm_id) = 0;

    // ========== VM Status and Information ==========

    /**
     * Get the current status of a VM
     * @throws VMError if the VM doesn't exist
     */
    virtual VMStatus get_vm_status(const VMId& vm_id) const = 0;

    /**
     * Get full information about a VM
     * @throws VMError if the VM doesn't exist
     */
    virtual VMInfo get_vm_info(const VMId& vm_id) const = 0;

    /**
     * List the identifiers of all known VMs
     */
    virtual std::vector<VMId> list_vms() const = 0;

    /**
     * List full information for all known VMs
     */
    virtual std::vector<VMInfo> list_vm_info() const = 0;

    // ========== Command Execution ==========

    /**
     * Execute a command inside a VM over SSH
     * @throws VMError if the VM isn't running or the command fails to start
     */
    virtual CommandResult execute_command(const VMId& vm_id, const ExecuteParams& params) = 0;

    /**
     * Execute a command without blocking
     * @return Future holding the command result
     */
    virtual std::future<CommandResult> execute_command_async(const VMId& vm_id,
                                                             const ExecuteParams& params) = 0;

    // ========== File Operations ==========

    /**
     * Copy a file from the host into a VM
     * @throws VMError if the VM isn't running or the transfer fails
     */
    virtual void copy_file_to_vm(const VMId& vm_id, const CopyParams& params) = 0;

    /**
     * Copy a file out of a VM onto the host
     * @throws VMError if the VM isn't running or the transfer fails
     */
    virtual void copy_file_from_vm(const VMId& vm_id, const CopyParams& params) = 0;

    // ========== VM Monitoring ==========

    /**
     * Register a callback invoked whenever a VM changes status
     */
    virtual void set_status_callback(StatusCallback callback) = 0;

    /**
     * Remove any registered status callback
     */
    virtual void remove_status_callback() = 0;

    // ========== Resource Management ==========

    /**
     * Get resources currently consumed across all managed VMs
     */
    virtual ResourceUsage get_resource_usage() const = 0;

    /**
     * Get every port currently allocated to a managed VM
     */
    virtual std::vector<PortNumber> get_allocated_ports() const = 0;

protected:
    VMManager() = default;
};

} // namespace scratchpad
