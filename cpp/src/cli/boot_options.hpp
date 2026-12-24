#pragma once

#include "infrastructure/qemu/qemu_adapter.hpp"
#include "scratchpad/domain/vm/vm_configuration.hpp"

#include <string>
#include <vector>

namespace scratchpad::cli {

/**
 * A parsed `scratchpad boot` command line
 */
struct BootRequest {
    VMConfiguration config;
    std::vector<std::string> extra_args;  // --extra-arg values, verbatim
    bool dry_run = false;
};

/**
 * Parse the arguments of `scratchpad boot` (everything after "boot").
 * Value flags always take the next argument, so values may start with '-'.
 * Repeatable: --disk, --port-fwd, --virtio-serial, --extra-arg.
 * @param args Arguments
 * @return Parsed request; not yet validated (call config.validate())
 * @throws std::invalid_argument on an unknown flag or malformed value
 */
BootRequest parse_boot_args(const std::vector<std::string>& args);

/**
 * Usage text for `scratchpad boot`
 */
const std::vector<std::string>& boot_usage();

/**
 * Render argv as one shell-safe line (for --dry-run)
 * @param argv Arguments
 * @return Line that a POSIX shell parses back into the same argv
 */
std::string shell_quote_command(const std::vector<std::string>& argv);

} // namespace scratchpad::cli
