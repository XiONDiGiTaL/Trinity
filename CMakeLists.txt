cmake_minimum_required(VERSION 3.20)
project(trinity VERSION 0.4.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The compatibility adapter needs the host's public nxrt headers. A native host
# implementation does not; it needs only include/nxp/nxp.h.
set(NXP_NXMOD_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../EmblemWeave/engine/fefw-recomp"
    CACHE PATH "Checkout containing runtime/include/nxrt/mod_api.h and recomp/include/nxrecomp/ctx.h")

# The compatibility adapter compiles against the host's public NxModApi header.
# Verify the selected checkout is API 7 (with the appended notice callback), not
# an older API 6 copy, before any target can silently compile without notices.
set(TRINITY_NXMOD_HEADER "${NXP_NXMOD_ROOT}/runtime/include/nxrt/mod_api.h")
if(NOT EXISTS "${TRINITY_NXMOD_HEADER}")
    message(FATAL_ERROR
        "NxModApi header not found at ${TRINITY_NXMOD_HEADER}. Set NXP_NXMOD_ROOT to an EmblemWeave/engine/fefw-recomp checkout with NxModApi 7 headers.")
endif()
file(STRINGS "${TRINITY_NXMOD_HEADER}" _trinity_nxmod_version_line REGEX "^#define[ \t]+NXMOD_API_VERSION[ \t]+[0-9]+")
if(NOT _trinity_nxmod_version_line MATCHES "NXMOD_API_VERSION[ \t]+([0-9]+)")
    message(FATAL_ERROR "Could not read NXMOD_API_VERSION from ${TRINITY_NXMOD_HEADER}")
endif()
set(TRINITY_NXMOD_API_VERSION "${CMAKE_MATCH_1}")
if(TRINITY_NXMOD_API_VERSION LESS 7)
    message(FATAL_ERROR
        "Trinity requires the NxModApi 7 header (NXMOD_API_VERSION >= 7, including notice), but ${TRINITY_NXMOD_HEADER} is API ${TRINITY_NXMOD_API_VERSION}. Point NXP_NXMOD_ROOT at a NxModApi 7 checkout; do not build against an API 6 copy.")
endif()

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
    src/version.cpp
    hosts/compat/nxmod_adapter.cpp)
target_include_directories(trinity_core PRIVATE ${TRINITY_HOST_INCLUDES} "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(trinity_core PRIVATE
    _CRT_SECURE_NO_WARNINGS TRINITY_REGISTRY_BUILD NXP_ENABLE_EARLY
    TRINITY_VERSION_STRING="${PROJECT_VERSION}"
    TRINITY_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    TRINITY_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    TRINITY_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    TRINITY_ABI_MIN=1 TRINITY_ABI_MAX=1)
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

    find_package(Threads REQUIRED)
    add_library(notice_demo SHARED
        examples/notice_demo/notice_demo.cpp
        src/registry_client.cpp
        hosts/compat/nxmod_adapter.cpp)
    target_include_directories(notice_demo PRIVATE ${TRINITY_HOST_INCLUDES})
    target_compile_definitions(notice_demo PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(notice_demo PRIVATE Threads::Threads)
    set_target_properties(notice_demo PROPERTIES
        OUTPUT_NAME "NxpNoticeDemo")
    if(WIN32)
        set_target_properties(notice_demo PROPERTIES PREFIX "")
    else()
        set_target_properties(notice_demo PROPERTIES PREFIX "lib")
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
    target_link_libraries(nxp_host_test PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)

    add_test(NAME trinity_core_host_test
        COMMAND nxp_host_test "$<TARGET_FILE:trinity_core>" trinity)
    add_test(NAME trinity_core_notice_test
        COMMAND nxp_host_test "$<TARGET_FILE:trinity_core>" corenotice)
    add_test(NAME trinity_core_notice_fallback_test
        COMMAND nxp_host_test "$<TARGET_FILE:trinity_core>" corenoticenone)
    add_test(NAME trinity_core_notice_bad_size_test
        COMMAND nxp_host_test "$<TARGET_FILE:trinity_core>" corenoticebadsize)
    add_test(NAME trinity_core_notice_bad_version_test
        COMMAND nxp_host_test "$<TARGET_FILE:trinity_core>" corenoticebadversion)
    add_test(NAME trinity_core_notice_null_post_test
        COMMAND nxp_host_test "$<TARGET_FILE:trinity_core>" corenoticenullpost)

    add_executable(version_interface_test tests/version_interface_test.cpp)
    target_include_directories(version_interface_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_compile_definitions(version_interface_test PRIVATE
        _CRT_SECURE_NO_WARNINGS TRINITY_TEST_VERSION="${PROJECT_VERSION}")
    target_link_libraries(version_interface_test PRIVATE ${CMAKE_DL_LIBS})
    add_test(NAME version_interface
        COMMAND version_interface_test "$<TARGET_FILE:trinity_core>")
    if(TRINITY_BUILD_DEMO)
        add_test(NAME hello_panel_host_test
            COMMAND nxp_host_test "$<TARGET_FILE:nxp_demo>" demo)
        # The issue #2 example plugin: a mock host with nxp.input and nxp.capture
        # tables drives its automatic cycle (hold, capture, release).
        add_test(NAME nxp_input_host_test
            COMMAND nxp_host_test "$<TARGET_FILE:nxp_input_test>" nxpinputtest)
        add_test(NAME nxp_no_optional_host_test
            COMMAND nxp_host_test "$<TARGET_FILE:nxp_input_test>" nxpinputnone)
        add_test(NAME notice_demo_host_test
            COMMAND nxp_host_test "$<TARGET_FILE:notice_demo>" notice)
        add_test(NAME notice_demo_fallback_host_test
            COMMAND nxp_host_test "$<TARGET_FILE:notice_demo>" noticenone)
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
    add_test(NAME nxmod_adapter_api7 COMMAND nxmod_adapter_test 7)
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
    # The launcher invokes the byte-region fallback with --allow-binary and no
    # fixed-record fields; keep that exact CLI path covered.
    add_test(NAME modweave_byte_cli
        COMMAND trinity-modweave compose
            --base "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/modweave/base.bin"
            --asset test.bin
            --mod "A=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/modweave/a.bin"
            --mod "B=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/modweave/b.bin"
            --adapter byte --allow-binary
            --out "${CMAKE_CURRENT_BINARY_DIR}/modweave_byte_cli.bin")
endif()

# ---- Compat: package analysis -----------------------------------------------------------------------------------------
# What a mod package holds, which format each part is in, and which compatibility class it falls into
# (include/trinity/compat.h). No host headers and no NXP dependency: a launcher consumes it through the CLI or links the
# static library. The engine never runs anything from the package.
add_library(trinity_compat STATIC src/compat/compat.cpp src/compat/binary.cpp src/compat/interface.cpp src/compat/graphics.cpp)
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

    add_executable(graphics_compat_test tests/graphics_compat_test.cpp)
    target_link_libraries(graphics_compat_test PRIVATE trinity_compat)
    add_test(NAME graphics_compat COMMAND graphics_compat_test)

    # The runtime side: publication, lookup and the report a plugin gets,
    # through the real registry rather than a stub.
    add_executable(compat_interface_test tests/compat_interface_test.cpp src/registry.cpp)
    target_link_libraries(compat_interface_test PRIVATE trinity_compat)
    target_include_directories(compat_interface_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    add_test(NAME compat_interface COMMAND compat_interface_test)
endif()

# ---- Linux source ports and Win32 portability shim ----------------------------------------------------------------
# Real code mods rebuilt from their upstream sources against the public NxModApi ABI. The shim headers and library are
# used only on Linux; Windows mods keep building with the Windows SDK. Ports are skipped when the NxModApi headers are
# not available (for example a Trinity-only checkout without EmblemWeave).
option(TRINITY_BUILD_PORTS "Build Linux ports of existing NxModApi code mods" ON)
if(TRINITY_BUILD_PORTS AND NOT WIN32 AND EXISTS "${NXP_NXMOD_ROOT}/runtime/include/nxrt/mod_api.h")
    find_package(Threads REQUIRED)
    add_library(trinity_win32_compat STATIC src/compat/win32_compat.cpp)
    set_target_properties(trinity_win32_compat PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_include_directories(trinity_win32_compat PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include/trinity/win32_compat"
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        ${TRINITY_HOST_INCLUDES})
    target_link_libraries(trinity_win32_compat PUBLIC Threads::Threads ${CMAKE_DL_LIBS})

    set(TRINITY_PORT_COMPILE_FLAGS -O2)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        list(APPEND TRINITY_PORT_COMPILE_FLAGS -fdeclspec)
    else()
        list(APPEND TRINITY_PORT_COMPILE_FLAGS "-D__declspec(x)=")
    endif()
    set(TRINITY_PORT_OUTPUT_DIR "${CMAKE_BINARY_DIR}/ports")

    function(trinity_add_port target source)
        cmake_parse_arguments(PORT "SHIM" "" "SOURCES" ${ARGN})
        add_library(${target} SHARED ${source} ${PORT_SOURCES})
        target_include_directories(${target} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include/trinity/win32_compat"
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            ${TRINITY_HOST_INCLUDES})
        target_compile_features(${target} PRIVATE cxx_std_20)
        target_compile_options(${target} PRIVATE ${TRINITY_PORT_COMPILE_FLAGS} -fvisibility=default)
        set_target_properties(${target} PROPERTIES
            PREFIX ""
            LIBRARY_OUTPUT_DIRECTORY "${TRINITY_PORT_OUTPUT_DIR}")
        if(PORT_SHIM)
            # The upstream entry is renamed at compile time; the shared wrapper binds the host and exports nxmod_init.
            set_source_files_properties(${source} PROPERTIES COMPILE_DEFINITIONS "nxmod_init=trinity_upstream_nxmod_init")
            target_sources(${target} PRIVATE ports/common/win32_port_entry.cpp)
            target_link_libraries(${target} PRIVATE trinity_win32_compat)
            target_compile_options(${target} PRIVATE -fvisibility=hidden)
        endif()
    endfunction()

    # Pure NxModApi mods: no source changes; entry points are exported by -fvisibility=default.
    trinity_add_port(port_one_tend ports/one-tend/src/one_tend.cpp)
    trinity_add_port(port_inventory_9999 ports/inventory-9999/src/inventory_9999.cpp)
    trinity_add_port(port_auto_travel ports/auto-travel/src/auto_travel.cpp)
    trinity_add_port(port_no_more_clicking ports/no-more-clicking/src/manual_stacking.cpp)

    # Mods with Windows API use: source compiled unchanged against the POSIX shim.
    trinity_add_port(port_carry_weight ports/carry-weight/src/carry_weight.cpp SHIM)
    set_source_files_properties(ports/carry-weight/src/carry_weight.cpp PROPERTIES
        COMPILE_DEFINITIONS "nxmod_init=trinity_upstream_nxmod_init;nxmod_early=trinity_upstream_nxmod_early")
    target_compile_definitions(port_carry_weight PRIVATE TRINITY_PORT_EARLY)
    trinity_add_port(port_quicksave ports/quicksave/src/quick_save.cpp SHIM)
    trinity_add_port(port_turn_control ports/turn-control/src/turn_control.cpp SHIM)
    trinity_add_port(port_level_up_reroll ports/level-up-reroll/src/level_up_reroll.cpp SHIM)

    if(TRINITY_BUILD_TESTS)
        add_executable(win32_compat_test tests/win32_compat_test.cpp)
        target_include_directories(win32_compat_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include/trinity/win32_compat"
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            ${TRINITY_HOST_INCLUDES})
        target_compile_features(win32_compat_test PRIVATE cxx_std_20)
        target_link_libraries(win32_compat_test PRIVATE trinity_win32_compat)
        add_test(NAME win32_compat_shim COMMAND win32_compat_test)

        # Upstream pure-logic tests, compiled against the vendored port sources.
        add_executable(port_inventory_logic_test ports/inventory-9999/tests/test_inventory_9999_logic.cpp)
        target_compile_features(port_inventory_logic_test PRIVATE cxx_std_20)
        add_test(NAME port_inventory_logic COMMAND port_inventory_logic_test)
        add_executable(port_auto_travel_logic_test ports/auto-travel/tests/test_auto_travel_logic.cpp)
        target_compile_features(port_auto_travel_logic_test PRIVATE cxx_std_20)
        add_test(NAME port_auto_travel_logic COMMAND port_auto_travel_logic_test)
        add_executable(port_no_more_clicking_logic_test ports/no-more-clicking/tests/test_manual_logic.cpp)
        target_compile_features(port_no_more_clicking_logic_test PRIVATE cxx_std_20)
        add_test(NAME port_no_more_clicking_logic COMMAND port_no_more_clicking_logic_test)
        add_executable(port_carry_weight_logic_test ports/carry-weight/tests/test_carry_weight_logic.cpp)
        target_compile_features(port_carry_weight_logic_test PRIVATE cxx_std_20)
        add_test(NAME port_carry_weight_logic COMMAND port_carry_weight_logic_test)

        add_executable(port_harness tests/port_harness.cpp)
        target_include_directories(port_harness PRIVATE ${TRINITY_HOST_INCLUDES})
        target_compile_features(port_harness PRIVATE cxx_std_20)
        target_link_libraries(port_harness PRIVATE ${CMAKE_DL_LIBS})
        add_test(NAME port_loader_harness COMMAND port_harness
            "$<TARGET_FILE:port_one_tend>"
            "$<TARGET_FILE:port_inventory_9999>"
            "$<TARGET_FILE:port_auto_travel>"
            "$<TARGET_FILE:port_no_more_clicking>"
            "$<TARGET_FILE:port_carry_weight>"
            "$<TARGET_FILE:port_quicksave>"
            "$<TARGET_FILE:port_turn_control>"
            "$<TARGET_FILE:port_level_up_reroll>"
            "${CMAKE_CURRENT_SOURCE_DIR}/ports/level-up-reroll/exefs/level_up_reroll.sites")
    endif()
endif()
