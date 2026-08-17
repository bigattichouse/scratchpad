# Scratchpad library

set(SCRATCHPAD_LIB_SOURCES
    # Core infrastructure
    config/configuration.cpp
    types_impl.cpp
    errors_impl.cpp
    
    # Logging
    logging/logger.cpp
    
    # Domain layer - VM Domain
    domain/vm/virtual_machine.cpp
    domain/vm/vm_configuration.cpp
    domain/vm/vm_id.cpp
    
    # Domain layer - Process Management
    domain/process/qemu_process.cpp
    
    # Domain layer - Communication
    domain/communication/ssh_connection.cpp
    domain/communication/command_execution.cpp
    
    # Infrastructure layer
    infrastructure/qemu/qemu_adapter.cpp
    infrastructure/ssh/ssh_client.cpp
    
    # Application services
    application/vm_manager_impl.cpp
    application/image_manager_impl.cpp
    application/resource_manager_impl.cpp
    service_factory.cpp
)

set(SCRATCHPAD_LIB_HEADERS
    # Public API headers
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/vm_manager.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/image_manager.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/resource_manager.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/types.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/errors.hpp
    
    # Domain and configuration headers live in the include/ tree; they are
    # listed above only where they are part of the public API.
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/domain/vm/virtual_machine.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/domain/vm/vm_configuration.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/domain/vm/vm_id.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/domain/process/qemu_process.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/domain/communication/ssh_connection.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/domain/communication/command_execution.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/config/configuration.hpp

    # Infrastructure headers (private to the library)
    infrastructure/qemu/qemu_adapter.hpp
    infrastructure/ssh/ssh_client.hpp

    # Core headers (private)
    logging/logger.hpp
    
    # Application service headers (private)
    application/vm_manager_impl.hpp
    application/image_manager_impl.hpp
    application/resource_manager_impl.hpp
    service_factory.hpp
)

# Create the library
add_library(scratchpad SHARED ${SCRATCHPAD_LIB_SOURCES})
add_library(scratchpad_static STATIC ${SCRATCHPAD_LIB_SOURCES})

# Set library properties.
# Output into <build>/lib to match build_and_test.sh and the README, which look
# for lib/libscratchpad.* alongside bin/scratchpad.
set_target_properties(scratchpad PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    OUTPUT_NAME scratchpad
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib
    PUBLIC_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/vm_manager.hpp;${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/image_manager.hpp;${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/resource_manager.hpp;${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/types.hpp;${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/errors.hpp"
)

set_target_properties(scratchpad_static PROPERTIES
    OUTPUT_NAME scratchpad
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib
    PUBLIC_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/vm_manager.hpp;${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/image_manager.hpp;${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/resource_manager.hpp;${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/types.hpp;${CMAKE_CURRENT_SOURCE_DIR}/../../include/scratchpad/errors.hpp"
)

# Link dependencies.
# Wrapped in BUILD_INTERFACE because scratchpad_deps aggregates FetchContent
# targets (fmt, spdlog, CLI11, nlohmann_json) that are not installed. A static
# library records even PRIVATE dependencies in its link interface, so without
# this the targets leak into install(EXPORT) and generation fails.
target_link_libraries(scratchpad PRIVATE $<BUILD_INTERFACE:scratchpad_deps>)
target_link_libraries(scratchpad_static PRIVATE $<BUILD_INTERFACE:scratchpad_deps>)

# Include directories
target_include_directories(scratchpad
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_include_directories(scratchpad_static
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# Compiler features
target_compile_features(scratchpad PUBLIC cxx_std_20)
target_compile_features(scratchpad_static PUBLIC cxx_std_20)

# Install targets
install(TARGETS scratchpad scratchpad_static
    EXPORT scratchpadTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/scratchpad
)

# Export targets
install(EXPORT scratchpadTargets
    FILE scratchpadTargets.cmake
    NAMESPACE scratchpad::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/scratchpad
)