# Infrastructure layer unit tests

# QEMU Adapter tests
add_executable(test_qemu_adapter
    test_qemu_adapter.cpp
)

target_link_libraries(test_qemu_adapter PRIVATE
    test_utils
    scratchpad_static
    gtest_main
)

gtest_discover_tests(test_qemu_adapter)

# QEMU argv generation and process helpers (OS development). Runs without
# QEMU installed: the tests pin the executable path.
add_executable(test_qemu_argv
    test_qemu_argv.cpp
)

target_link_libraries(test_qemu_argv PRIVATE
    test_utils
    scratchpad_static
    gtest_main
)

# QemuAdapter is a private library header.
target_include_directories(test_qemu_argv PRIVATE ${PROJECT_SOURCE_DIR}/src/lib)

gtest_discover_tests(test_qemu_argv)

# SSH Client tests
add_executable(test_ssh_client
    test_ssh_client.cpp
)

target_link_libraries(test_ssh_client PRIVATE
    test_utils
    scratchpad_static
    gtest_main
)

gtest_discover_tests(test_ssh_client)