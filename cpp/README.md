# Scratchpad C++ Implementation

A high-performance C++ implementation of the Scratchpad VM tool following Domain-Driven Design principles.

## Overview

This C++ implementation provides both a standalone executable and a linkable library for managing QEMU-based virtual machines. It offers improved performance and platform integration compared to the Node.js version while maintaining full feature compatibility.

## Features

- **VM Lifecycle Management**: Create, start, stop, and destroy VMs
- **QEMU Integration**: Hardware acceleration, disk management, networking
- **SSH Communication**: Secure command execution and shell access  
- **Image Management**: Download base images, prepare custom images
- **Resource Management**: Port allocation, memory/disk tracking
- **Health Monitoring**: Process tracking, connectivity checks
- **Multi-VM Support**: Run multiple VMs from same base image
- **DDD Architecture**: Clean, maintainable code with clear domain boundaries

## Testing

### Quick Test Run
```bash
cd cpp
cmake -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -B build
cmake --build build --target test_vm_domain test_process_domain test_qemu_argv \
    test_boot_options test_vsock_relay test_os_dev_boot -j$(nproc)

./build/tests/unit/domain/test_vm_domain           # 79/79
./build/tests/unit/domain/test_process_domain      # 20/20
./build/tests/unit/infrastructure/test_qemu_argv   # 22/22
./build/tests/unit/cli/test_boot_options           # 6/6
./build/tests/unit/tools/test_vsock_relay          # 4/4
./build/tests/unit/application/test_os_dev_boot    # skips unless SCRATCHPAD_TEST_KERNEL is set
```

See [tests/README.md](tests/README.md) for detailed testing documentation.

### Current test status

**Passing (131 tests):** `test_vm_domain` (VMId, VMConfiguration,
VirtualMachine, OS-dev validation), `test_process_domain` (QemuProcess),
`test_qemu_argv`, `test_boot_options`, `test_vsock_relay`, and the opt-in
`test_os_dev_boot` (2 more when a test kernel is given).

**Not currently building:** `test_communication_domain`,
`test_resource_manager`, `test_image_manager`, `test_config_and_errors`,
`test_vm_manager`, `test_qemu_adapter`, `test_ssh_client`.

These fall into three groups, and one of them is probably worth deleting rather
than fixing — the triage is written up in
[tests/README.md](tests/README.md#what-the-remaining-failures-actually-are).
In short: some reference subsystems the spec asks for in a single line but
never designs; some test a manager API that has since been retired, including a
quota/alerting cluster that appears nowhere in `spec/design.md`; and the rest
need a virtual seam in the infrastructure layer before their gmock helpers can
work at all.

## Continuous integration

`.github/workflows/ci.yml` builds the library, CLI and examples, checks the
expected artifacts exist, smoke-tests the CLI, then builds and runs the green
test targets.

All jobs gate the build:

| Job | Notes |
|---|---|
| gcc-13, gcc-14, clang-18 (ubuntu-24.04) | |
| gcc-15 (`gcc:15` container) | the toolchain from the original bug report |
| Node.js syntax check | |

GCC 15 runs in a container because `ubuntu-26.04` runners are not available
yet; move it to a runner when they are. Keep it in the matrix regardless of
compiler coverage: it is the only job whose libcurl is built without SSH
support, and it is what catches libssh being linked by accident rather than on
purpose — a bug that was invisible on every Ubuntu toolchain.

The CLI smoke test is not incidental — the binary constructs the whole service
bundle at startup, so `scratchpad version` alone exercises VMManager,
ImageManager, ResourceManager and QEMU detection together.

## Building

### Prerequisites

- **C++20 compatible compiler** (GCC 10+, Clang 12+, or MSVC 2019+)
- **CMake 3.20+**
- **QEMU** (qemu-system-x86_64)
- **libssh** (development packages)
- **libcurl** (development packages)

#### Ubuntu/Debian
```bash
sudo apt-get update
sudo apt-get install build-essential cmake pkg-config \
                     qemu-system-x86 libssh-dev libcurl4-openssl-dev \
                     genisoimage ssh-client
```

#### macOS
```bash
brew install cmake qemu libssh curl
```

#### CentOS/RHEL/Fedora
```bash
sudo dnf install gcc-c++ cmake pkg-config qemu-system-x86 \
                 libssh-devel libcurl-devel genisoimage openssh-clients
```

### Build Steps

```bash
# Enter the C++ directory
cd cpp

# Configure (BUILD_TESTING=OFF: see the test status section above)
cmake -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -B build

# Build the project
cmake --build build --parallel

# Install (optional)
sudo cmake --install build
```

This produces:

```
build/bin/scratchpad               # CLI executable
build/lib/libscratchpad.so         # shared library
build/lib/libscratchpad.a          # static library
build/examples/basic_usage_example
build/examples/async_operations_example
```

Or from the repository root, `./build_and_test.sh` runs the same build plus a
dependency check and CLI smoke tests.

### Build Options

- `-DCMAKE_BUILD_TYPE=Debug|Release` - Build type
- `-DBUILD_TESTING=ON|OFF` - Enable/disable tests (default: ON)
- `-DBUILD_EXAMPLES=ON|OFF` - Enable/disable examples (default: ON)
- `-DCMAKE_INSTALL_PREFIX=/path` - Installation prefix

## Usage

### Library API

```cpp
#include <scratchpad/vm_manager.hpp>
#include <scratchpad/image_manager.hpp>

using namespace scratchpad;

// Create managers
VMManager vm_manager;
ImageManager image_manager;

// Prepare a base image
image_manager.download_base_image(ImageType::Ubuntu);

// Create and start a VM
VMManager::CreateParams params;
params.vm_id = VMId("my-vm");
params.base_image = ImageType::Ubuntu;
params.memory = MemoryAmount::gigabytes(1);

auto vm_id = vm_manager.create_vm(params);
vm_manager.start_vm(vm_id);

// Execute commands
VMManager::ExecuteParams exec_params;
exec_params.command = "echo 'Hello from VM!'";
auto result = vm_manager.execute_command(vm_id, exec_params);

if (result.success()) {
    std::cout << "Output: " << result.stdout_output << std::endl;
}

// Clean up
vm_manager.stop_vm(vm_id);
vm_manager.destroy_vm(vm_id);
```

### Command Line Interface

The C++ implementation provides three executables compatible with the Node.js version:

#### scratchpad - Main VM operations
```bash
# Execute command in VM
scratchpad run --vm my-vm "python3 --version"

# Start interactive shell
scratchpad shell --vm my-vm

# List VMs
scratchpad list
```

#### scratchpad-prepare - Image preparation
```bash
# Prepare Ubuntu VM with Python
scratchpad-prepare --name python-dev --base ubuntu python3 python3-pip git

# Prepare Alpine VM
scratchpad-prepare --name minimal --base alpine --memory 256M nodejs npm
```

#### scratchpad-live - Persistent VM management
```bash
# Spawn background VM
scratchpad-live spawn --vm python-dev "my-agent"

# Connect to running VM
scratchpad-live connect my-agent

# List running VMs
scratchpad-live list

# Stop VM
scratchpad-live stop my-agent
```

## Architecture

### Domain-Driven Design

The codebase is organized into five core domains:

- **Virtual Machine Domain** - VM lifecycle and configuration
- **Process Management Domain** - QEMU process control  
- **Communication Domain** - SSH connectivity
- **Image Management Domain** - Base images and provisioning
- **Resource Management Domain** - Port allocation, resource tracking

### Directory Structure

```
cpp/
├── include/scratchpad/     # Public API headers
├── src/
│   ├── lib/                # Library implementation
│   │   ├── domain/         # Domain layer
│   │   ├── infrastructure/ # Infrastructure layer
│   │   └── config/         # Configuration management
│   └── cli/                # CLI applications
├── tests/                  # Unit and integration tests
├── examples/               # Usage examples
└── cmake/                  # CMake modules
```

### Key Design Patterns

- **Repository Pattern** - Data persistence abstraction
- **Factory Pattern** - Object creation with complex setup
- **Strategy Pattern** - Algorithm selection (acceleration, provisioning)
- **Observer Pattern** - Event handling and monitoring
- **Command Pattern** - Operation encapsulation

## Configuration

Configuration can be provided via:

1. **Configuration file** (JSON format)
2. **Environment variables** (prefixed with `SCRATCHPAD_`)
3. **Command line arguments**

### Example Configuration

```json
{
  "vm_directory": "/home/user/.scratchpad/vms",
  "images_directory": "/home/user/.scratchpad/images",
  "default_memory": "1G",
  "ssh_port_range_start": 2222,
  "ssh_port_range_end": 9999,
  "enable_health_monitoring": true
}
```

### Environment Variables

- `SCRATCHPAD_VM_DIR` - VM storage directory
- `SCRATCHPAD_IMAGES_DIR` - Base images directory  
- `SCRATCHPAD_DEFAULT_MEMORY` - Default VM memory allocation
- `SCRATCHPAD_SSH_PORT_START` - SSH port range start
- `SCRATCHPAD_SSH_PORT_END` - SSH port range end

## Platform Support

- **Linux** - Full support with KVM acceleration
- **macOS** - Full support with Hypervisor Framework (HVF)
- **Windows** - Full support with Windows Hypervisor Platform (WHPX)

## Performance Benefits

Compared to the Node.js implementation:

- **Faster startup** - ~50% reduction in cold start time
- **Lower memory usage** - ~60% less memory footprint
- **Better resource utilization** - Direct system integration
- **Improved responsiveness** - Native process management

## Development

### Running Tests

```bash
cd build
ctest --output-on-failure --parallel
```

### Code Coverage

```bash
cmake -DCMAKE_BUILD_TYPE=Debug -DENABLE_COVERAGE=ON ..
make coverage
```

### Static Analysis

```bash
# Using clang-tidy
cmake -DENABLE_CLANG_TIDY=ON ..

# Using cppcheck  
cmake -DENABLE_CPPCHECK=ON ..
```

## Migration from Node.js

The C++ implementation maintains API compatibility with the Node.js version:

1. **Same command line interface** - Drop-in replacement for CLI usage
2. **Compatible configuration** - Reads same config files and formats
3. **Shared VM images** - Can use VMs prepared by Node.js version
4. **Gradual migration** - Both versions can coexist

## Contributing

1. Follow the established DDD architecture
2. Write tests for new functionality
3. Use modern C++20 features appropriately
4. Maintain API compatibility with Node.js version
5. Update documentation for changes

## License

MIT License - see LICENSE file for details.