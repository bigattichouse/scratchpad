# vsock-unix-relay: optional, Linux-only helper that relays AF_VSOCK and
# AF_UNIX stream connections. Protocol-agnostic; no scratchpad library use.

add_library(vsock_relay_core STATIC relay.cpp)
target_include_directories(vsock_relay_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(vsock_relay_core PUBLIC cxx_std_20)
find_package(Threads REQUIRED)
target_link_libraries(vsock_relay_core PUBLIC Threads::Threads)

add_executable(vsock-unix-relay main.cpp)
target_link_libraries(vsock-unix-relay PRIVATE vsock_relay_core)
set_target_properties(vsock-unix-relay PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

install(TARGETS vsock-unix-relay RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
