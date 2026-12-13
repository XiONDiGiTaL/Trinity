cmake_minimum_required(VERSION 3.20)
project(trinity VERSION 0.3.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The compatibility adapter needs the host's public nxrt headers. A native host
# implementation does not; it needs only include/nxp/nxp.h.
set(NXP_NXMOD_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../EmblemWeave/engine/fefw-recomp"
    CACHE PATH "Checkout containing runtime/include/nxrt/mod_api.h and recomp/include/nxrecomp/ctx.h")

option(TRINITY_BUILD_TESTS "Build the standalone host harness" ON)
option(TRINITY_BUILD_DEMO "Build the minimal hello-panel plugin" ON)
option(TRINITY_BUILD_EXAMPLES "Build the separate registry provider and consumer modules" ON)
option(TRINITY_BUILD_RUNTIME_PROBE "Build the Windows-only EmblemWeave registry probe" OFF)

set(TRINITY_HOST_INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${NXP_NXMOD_ROOT}/runtime/include"
    "${NXP_NXMOD_ROOT}/recomp/include")

# The reference plugin is both an NXP plugin and, through the compatibility
# adapter, a legacy nxmod_init plugin. Keeping the adapter in the target makes
# the first host integration possible without changing a host ABI.
add_library(trinity_core SHARED
    plugins/trinity_core/trinity_plugin.cpp
    src/registry.cpp
    src/registry_client.cpp
    hosts/compat/nxmod_adapter.cpp)
target_include_directories(trinity_core PRIVATE ${TRINITY_HOST_INCLUDES} "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(trinity_core PRIVATE _CRT_SECURE_NO_WARNINGS TRINITY_REGISTRY_BUILD NXP_ENABLE_EARLY)
set_target_properties(trinity_core PROPERTIES
    OUTPUT_NAME "Trinity")
if(WIN32)
    set_target_properties(trinity_core PROPERTIES PREFIX "")
else()
    set_target_properties(trinity_core PROPERTIES PREFIX "lib")
endif()

if(TRINITY_BUILD_EXAMPLES)
    add_library(registry_provider_example SHARED
        examples/registry_provider/registry_provider.cpp
        src/registry_client.cpp)
    target_include_directories(registry_provider_example PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        ${TRINITY_HOST_INCLUDES})
    target_compile_definitions(registry_provider_example PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(registry_provider_example PRIVATE ${CMAKE_DL_LIBS})
    set_target_properties(registry_provider_example PROPERTIES
        OUTPUT_NAME "TrinityRegistryProvider")

    add_library(registry_consumer_example SHARED
        examples/registry_consumer/registry_consumer.cpp
        src/registry_client.cpp
        hosts/compat/nxmod_adapter.cpp)
    target_include_directories(registry_consumer_example PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        ${TRINITY_HOST_INCLUDES})
    target_compile_definitions(registry_consumer_example PRIVATE _CRT_SECURE_NO_WARNINGS NXP_ENABLE_EARLY)
    target_link_libraries(registry_consumer_example PRIVATE ${CMAKE_DL_LIBS})
    set_target_properties(registry_consumer_example PROPERTIES
        OUTPUT_NAME "TrinityRegistryConsumer")
endif()

if(TRINITY_BUILD_RUNTIME_PROBE)
    if(NOT WIN32)
        message(FATAL_ERROR "TRINITY_BUILD_RUNTIME_PROBE is a Windows-only EmblemWeave test")
    endif()
    if(NOT TRINITY_BUILD_EXAMPLES)
        message(FATAL_ERROR "TRINITY_BUILD_RUNTIME_PROBE needs TRINITY_BUILD_EXAMPLES=ON")
    endif()
    add_library(registry_runtime_probe SHARED
        tests/runtime/registry_probe.cpp)
    target_include_directories(registry_runtime_probe PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        ${TRINITY_HOST_INCLUDES})
    target_compile_definitions(registry_runtime_probe PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_target_properties(registry_runtime_probe PROPERTIES
        PREFIX ""
        OUTPUT_NAME "TrinityRegistryProbe")
endif()

if(TRINITY_BUILD_DEMO)
    add_library(nxp_input_test SHARED
        examples/nxp_input_test/nxp_input_test.cpp
        src/registry_client.cpp
        hosts/compat/nxmod_adapter.cpp)
    target_include_directories(nxp_input_test PRIVATE ${TRINITY_HOST_INCLUDES})
    target_compile_definitions(nxp_input_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_target_properties(nxp_input_test PROPERTIES
        OUTPUT_NAME "NxpInputTest")
    if(WIN32)
        set_target_properties(nxp_input_test PROPERTIES PREFIX "")
    else()
        set_target_properties(nxp_input_test PROPERTIES PREFIX "lib")
    endif()

    add_library(nxp_demo SHARED
        examples/hello_panel/hello_panel.cpp
        src/registry_client.cpp
        hosts/compat/nxmod_adapter.cpp)
    target_include_directories(nxp_demo PRIVATE ${TRINITY_HOST_INCLUDES})
    target_compile_definitions(nxp_demo PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_target_properties(nxp_demo PROPERTIES
        OUTPUT_NAME "NxpDemo")
    if(WIN32)
        set_target_properties(nxp_demo PROPERTIES PREFIX "")
    else()
        set_target_properties(nxp_demo PROPERTIES PREFIX "lib")
    endif()
endif()

if(TRINITY_BUILD_TESTS)
    enable_testing()
    find_package(Threads REQUIRED)

    add_executable(registry_test
        tests/registry_test.cpp
        src/registry.cpp)
    target_include_directories(registry_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(registry_test PRIVATE Threads::Threads)
    add_test(NAME registry_state_machine COMMAND registry_test)

    if(TRINITY_BUILD_EXAMPLES)
        add_executable(registry_module_test tests/registry_module_test.cpp)
        target_include_directories(registry_module_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            ${TRINITY_HOST_INCLUDES})
        target_compile_definitions(registry_module_test PRIVATE _CRT_SECURE_NO_WARNINGS)
        target_link_libraries(registry_module_test PRIVATE ${CMAKE_DL_LIBS})
        add_test(NAME registry_cross_module
            COMMAND registry_module_test
                "$<TARGET_FILE:trinity_core>"
                "$<TARGET_FILE:registry_provider_example>"
                "$<TARGET_FILE:registry_consumer_example>")
    endif()

    # Appended-to-v1 ABI checks and the two host-side services. They need no
    # host runtime: the rules are the part a host applies around its own input
    # gate and renderer.
    # nxp_c_header.c is compiled by the C compiler: the header is a C ABI and
    # must not quietly grow a C++-only construct.
    add_executable(nxp_abi_test tests/nxp_abi_test.cpp tests/nxp_c_header.c)
    target_include_directories(nxp_abi_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    add_test(NAME nxp_abi_layout COMMAND nxp_abi_test)

    add_executable(host_input_test tests/input_owner_test.cpp hosts/input/input_owner.cpp)
    target_include_directories(host_input_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/hosts/input")
    target_link_libraries(host_input_test PRIVATE Threads::Threads)
    add_test(NAME host_input_ownership COMMAND host_input_test)

    add_executable(host_capture_test tests/capture_queue_test.cpp hosts/capture/capture_queue.cpp)
    target_include_directories(host_capture_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/hosts/capture")
    target_link_libraries(host_capture_test PRIVATE Threads::Threads)
    add_test(NAME host_capture_requests COMMAND host_capture_test)

    add_executable(nxp_host_test tests/nxp_host_test.cpp)
    target_include_directories(nxp_host_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_compile_definitions(nxp_host_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(nxp_host_test PRIVATE ${CMAKE_DL_LIBS})

    add_test(NAME trinity_core_host_test
        COMMAND nxp_host_test "$<TARGET_FILE:trinity_core>" trinity)
    if(TRINITY_BUILD_DEMO)
        add_test(NAME hello_panel_host_test
            COMMAND nxp_host_test "$<TARGET_FILE:nxp_demo>" demo)
        # The issue #2 example plugin: a mock host with nxp.input and nxp.capture
        # tables drives its automatic cycle (hold, capture, release).
        add_test(NAME nxp_input_host_test
            COMMAND nxp_host_test "$<TARGET_FILE:nxp_input_test>" nxpinputtest)
        add_test(NAME nxp_no_optional_host_test
            COMMAND nxp_host_test "$<TARGET_FILE:nxp_input_test>" nxpinputnone)
    endif()

    # Linux discovery uses dlopen(RTLD_NOLOAD); this test interposes dlopen to
    # prove retries stop after the first success while misses keep retrying.
    if(UNIX AND NOT APPLE)
        add_executable(registry_client_cache_test
            tests/registry_client_cache_test.cpp
            src/registry_client.cpp)
        target_include_directories(registry_client_cache_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_compile_definitions(registry_client_cache_test PRIVATE _GNU_SOURCE)
        target_link_libraries(registry_client_cache_test PRIVATE ${CMAKE_DL_LIBS})
        add_test(NAME registry_client_cache
            COMMAND registry_client_cache_test "$<TARGET_FILE:trinity_core>")
    endif()

    # The adapter is linked into a DLL in normal use. Linking it into this
    # executable with a probe plugin exercises the same code without a host.
    add_executable(nxmod_adapter_test
        tests/compat_adapter_test.cpp
        tests/compat_probe_plugin.cpp
        src/registry_client.cpp
        hosts/compat/nxmod_adapter.cpp)
    target_include_directories(nxmod_adapter_test PRIVATE ${TRINITY_HOST_INCLUDES})
    target_compile_definitions(nxmod_adapter_test PRIVATE _CRT_SECURE_NO_WARNINGS)
    add_test(NAME nxmod_adapter_api3 COMMAND nxmod_adapter_test 3)
    add_test(NAME nxmod_adapter_api4 COMMAND nxmod_adapter_test 4)
    add_test(NAME nxmod_adapter_api5 COMMAND nxmod_adapter_test 5)
    add_test(NAME nxmod_adapter_api6 COMMAND nxmod_adapter_test 6)
endif()

# ---- ModWeave: host-side asset composition ----------------------------------------------------------------------------
# Format-independent composition of several mods' edits to one game asset (include/trinity/modweave.h). No host headers
# and no NXP dependency: a launcher consumes it through the CLI or links the static library.
add_library(trinity_modweave STATIC
    src/modweave/sha256.cpp
    src/modweave/engine.cpp
    src/modweave/adapters.cpp)
target_include_directories(trinity_modweave PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(trinity_modweave PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_executable(trinity-modweave tools/modweave/main.cpp)
target_link_libraries(trinity-modweave PRIVATE trinity_modweave)
target_include_directories(trinity-modweave PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")

if(TRINITY_BUILD_TESTS)
    add_executable(modweave_test tests/modweave_test.cpp)
    target_link_libraries(modweave_test PRIVATE trinity_modweave)
    add_test(NAME modweave COMMAND modweave_test)
endif()

# ---- Compat: package analysis -----------------------------------------------------------------------------------------
# What a mod package holds, which format each part is in, and which compatibility class it falls into
# (include/trinity/compat.h). No host headers and no NXP dependency: a launcher consumes it through the CLI or links the
# static library. The engine never runs anything from the package.
add_library(trinity_compat STATIC src/compat/compat.cpp src/compat/interface.cpp)
target_include_directories(trinity_compat PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
# The runtime module is a shared library and links this engine into itself.
set_target_properties(trinity_compat PROPERTIES POSITION_INDEPENDENT_CODE ON)
# The runtime publishes the same analysis as trinity.compat through the
# registry the module already owns.
target_link_libraries(trinity_core PRIVATE trinity_compat)

add_executable(trinity-compat tools/compat/main.cpp)
target_link_libraries(trinity-compat PRIVATE trinity_compat)
target_include_directories(trinity-compat PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")

if(TRINITY_BUILD_TESTS)
    add_executable(compat_test tests/compat_test.cpp)
    target_link_libraries(compat_test PRIVATE trinity_compat)
    add_test(NAME compat_analysis COMMAND compat_test)

    # The runtime side: publication, lookup and the report a plugin gets,
    # through the real registry rather than a stub.
    add_executable(compat_interface_test tests/compat_interface_test.cpp src/registry.cpp)
    target_link_libraries(compat_interface_test PRIVATE trinity_compat)
    target_include_directories(compat_interface_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    add_test(NAME compat_interface COMMAND compat_interface_test)
endif()
