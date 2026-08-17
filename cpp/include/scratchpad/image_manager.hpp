#pragma once

#include "types.hpp"
#include "errors.hpp"
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <functional>
#include <future>

namespace scratchpad {

/**
 * Interface for managing VM images - downloading, preparing, and provisioning
 *
 * This class handles all aspects of VM image management including downloading
 * base images, preparing customized images with packages, and managing the
 * local image cache.
 *
 * Like VMManager and ResourceManager this is an abstract interface; obtain an
 * instance via ServiceFactory::create_image_manager(), which returns the
 * ImageManagerImpl defined in the library's application layer.
 */
class ImageManager {
public:
    /**
     * Configuration options for ImageManager
     */
    struct Options {
        std::string images_directory;
        std::string cloud_init_directory;
        std::chrono::milliseconds download_timeout{300000}; // 5 minutes
        bool verify_checksums = true;
        size_t max_concurrent_downloads = 2;

        Options() = default;
    };

    /**
     * Progress callback for long-running operations, reported per image
     */
    using ProgressCallback = std::function<void(const std::string& image_name,
                                                const ProgressInfo& info)>;

    /**
     * Image preparation parameters
     */
    struct PrepareParams {
        std::string name;
        ImageType base_image;
        ProvisioningConfig config;
        MemoryAmount build_memory = MemoryAmount::gigabytes(1);
        std::chrono::milliseconds timeout{1800000}; // 30 minutes
        bool cleanup_on_failure = true;
        std::optional<DiskSize> disk_size;
        std::string user_data;
        std::string network_config;
        std::vector<std::string> ssh_public_keys;
    };

public:
    virtual ~ImageManager() = default;

    // Non-copyable (implementations own the on-disk image cache)
    ImageManager(const ImageManager&) = delete;
    ImageManager& operator=(const ImageManager&) = delete;

    // ========== Image Discovery and Management ==========

    /**
     * List every image known to the registry, cached or not
     */
    virtual std::vector<ImageInfo> list_available_images() = 0;

    /**
     * List images already present in the local cache
     */
    virtual std::vector<ImageInfo> list_local_images() = 0;

    /**
     * Get detailed information about a specific image
     * @throws ImageError if the image is not in the registry
     */
    virtual ImageInfo get_image_info(const std::string& image_name) = 0;

    /**
     * Check whether an image is present in the local cache
     */
    virtual bool is_image_available(const std::string& image_name) = 0;

    // ========== Image Download and Caching ==========

    /**
     * Download an image into the local cache
     * @throws ImageError if the download or checksum verification fails
     */
    virtual void download_image(const std::string& image_name) = 0;

    /**
     * Download an image without blocking
     * @return Future that completes when the download finishes
     */
    virtual std::future<void> download_image_async(const std::string& image_name) = 0;

    /**
     * Remove an image from the local cache
     */
    virtual void remove_image(const std::string& image_name) = 0;

    // ========== Image Creation and Preparation ==========

    /**
     * Prepare a customized image: resize, inject SSH keys, build cloud-init
     * @throws ImageError if preparation fails
     */
    virtual void prepare_image(const std::string& image_name, const PrepareParams& params) = 0;

    /**
     * Prepare an image without blocking
     * @return Future that completes when preparation finishes
     */
    virtual std::future<void> prepare_image_async(const std::string& image_name,
                                                  const PrepareParams& params) = 0;

    // ========== Progress Monitoring ==========

    /**
     * Register a callback invoked as downloads and preparation progress
     */
    virtual void set_progress_callback(ProgressCallback callback) = 0;

    /**
     * Remove any registered progress callback
     */
    virtual void remove_progress_callback() = 0;

    // ========== Cache Management ==========

    /**
     * Get the total size of the local image cache
     */
    virtual DiskSize get_cache_size() = 0;

    /**
     * Remove every cached image
     */
    virtual void clear_cache() = 0;

    /**
     * Set the cache size above which old images are evicted
     */
    virtual void set_cache_limit(DiskSize limit) = 0;

protected:
    ImageManager() = default;
};

} // namespace scratchpad
