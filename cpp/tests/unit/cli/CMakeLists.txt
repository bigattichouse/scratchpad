# CLI unit tests

# `scratchpad boot` argument parsing. boot_options.cpp is compiled in
# directly because the CLI is an executable, not a library.
add_executable(test_boot_options
    test_boot_options.cpp
    ${PROJECT_SOURCE_DIR}/src/cli/boot_options.cpp
)

target_link_libraries(test_boot_options PRIVATE
    scratchpad_static
    gtest_main
)

target_include_directories(test_boot_options PRIVATE
    ${PROJECT_SOURCE_DIR}/src/cli
    ${PROJECT_SOURCE_DIR}/src/lib
)

gtest_discover_tests(test_boot_options)
