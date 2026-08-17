cmake_minimum_required(VERSION 3.20)

# GoogleTest is already fetched in main CMakeLists.txt
# Include GoogleTest
include(GoogleTest)

# Create test utilities library
add_library(test_utils STATIC
    utils/test_helpers.cpp
    utils/temp_directory.cpp
    # utils/mock_qemu_adapter.cpp
    # utils/mock_ssh_client.cpp
    #
    # These mock the stub infrastructure headers that used to sit in
    # include/scratchpad/infrastructure/, which no implementation ever matched.
    # The real QemuAdapter/SSHClient are library-private and expose mostly
    # static methods, so they cannot be mocked as written -- reintroducing them
    # needs a virtual seam in the infrastructure layer first.
)

target_link_libraries(test_utils PUBLIC
    gtest
    gmock
    scratchpad_static
)

target_include_directories(test_utils PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# Unit tests
add_subdirectory(unit)

# Integration tests (planned for future implementation)
# add_subdirectory(integration)

# Enable CTest integration
enable_testing()