# Tests for tools/

if(TARGET vsock_relay_core)
    add_executable(test_vsock_relay test_vsock_relay.cpp)
    target_link_libraries(test_vsock_relay PRIVATE vsock_relay_core test_utils gtest_main)
    gtest_discover_tests(test_vsock_relay)
endif()
