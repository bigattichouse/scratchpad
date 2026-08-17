#pragma once

#include "types.hpp"
#include "errors.hpp"
#include "domain/vm/vm_id.hpp"
#include <memory>
#include <map>
#include <mutex>
#include <vector>
#include <optional>
#include <chrono>

namespace scratchpad {

/**
 * Interface for managing system resources - ports, memory, disk space, etc.
 *
 * This class provides centralized resource management for the Scratchpad system,
 * ensuring proper allocation and tracking of system resources across multiple VMs.
 *
 * Like VMManager and ImageManager this is an abstract interface; obtain an
 * instance via ServiceFactory::create_resource_manager(), which returns the
 * ResourceManagerImpl defined in the library's application layer.
 */
class ResourceManager {
public:
    /**
     * Configuration options for ResourceManager
     */
    struct Options {
        ResourceLimits system_limits{};
        PortRange ssh_port_range{2222, 9999};
        PortRange vnc_port_range{5900, 5999};
        std::chrono::milliseconds resource_check_interval{10000}; // 10 seconds
        bool enable_resource_monitoring = true;
        double memory_reserve_percentage = 0.1; // Reserve 10% of system memory
        double disk_reserve_percentage = 0.1;   // Reserve 10% of disk space

        Options() = default;
    };

    /**
     * Resource quota for a VM or user
     */
    struct ResourceQuota {
        MemoryAmount max_memory;
        DiskSize max_disk_space;
        size_t max_concurrent_vms = 0;
        size_t max_port_allocations = 0;
    };

public:
    virtual ~ResourceManager() = default;

    // Non-copyable (implementations own threads and allocation tables)
    ResourceManager(const ResourceManager&) = delete;
    ResourceManager& operator=(const ResourceManager&) = delete;

    // ========== Resource Allocation ==========

    /**
     * Allocate resources for a VM
     * @param request Resource requirements
     * @return The resulting allocation
     * @throws ResourceError if resources are unavailable
     */
    virtual ResourceAllocation allocate_resources(const ResourceRequest& request) = 0;

    /**
     * Release a previously granted allocation
     * @param allocation Allocation to release
     */
    virtual void deallocate_resources(const ResourceAllocation& allocation) = 0;

    /**
     * Check whether a request could be satisfied right now
     * @param request Resource requirements
     * @return true if the allocation would succeed
     */
    virtual bool can_allocate_resources(const ResourceRequest& request) const = 0;

    // ========== Resource Monitoring and Limits ==========

    /**
     * Get total system resources as detected at startup
     */
    virtual SystemResources get_system_resources() const = 0;

    /**
     * Get resources currently allocated across all VMs
     */
    virtual ResourceUsage get_current_usage() const = 0;

    /**
     * Set the limits this manager will enforce
     * @throws ValidationError if limits exceed detected system resources
     */
    virtual void set_resource_limits(const ResourceLimits& limits) = 0;

    /**
     * Get the limits currently enforced
     */
    virtual ResourceLimits get_resource_limits() const = 0;

    // ========== Port Management ==========

    /**
     * Allocate a single free port from the given range
     * @throws ResourceError if no ports are available
     */
    virtual PortNumber allocate_port(PortRange range = PortRange{20000, 30000}) = 0;

    /**
     * Release a port back to the pool
     */
    virtual void deallocate_port(PortNumber port) = 0;

    /**
     * Get every port currently held by this manager
     */
    virtual std::vector<PortNumber> get_allocated_ports() const = 0;

    /**
     * Check whether a port is free
     */
    virtual bool is_port_available(PortNumber port) const = 0;

    // ========== Memory Management ==========

    /**
     * Allocate tracked memory, tagged with a purpose for reporting
     * @throws ResourceError on allocation failure
     */
    virtual void* allocate_memory(size_t size, const std::string& purpose) = 0;

    /**
     * Release memory obtained from allocate_memory()
     */
    virtual void deallocate_memory(void* ptr) = 0;

    /**
     * Get a breakdown of tracked memory allocations
     */
    virtual MemoryUsage get_memory_usage() const = 0;

    // ========== Resource Monitoring ==========

    /**
     * Register a callback invoked on threshold and allocation events
     */
    virtual void set_resource_callback(ResourceCallback callback) = 0;

    /**
     * Remove any registered callback
     */
    virtual void remove_resource_callback() = 0;

    // ========== Cleanup and Maintenance ==========

    /**
     * Release stale allocations, orphaned ports and leaked memory
     */
    virtual void cleanup_unused_resources() = 0;

    /**
     * Compact internal allocation tables
     */
    virtual void defragment_resources() = 0;

protected:
    ResourceManager() = default;
};

} // namespace scratchpad
