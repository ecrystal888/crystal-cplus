cmake_minimum_required(VERSION 4.0)

project(CrystalCppIDE VERSION 0.4.0 LANGUAGES CXX)
set(CRYSTAL_PACKAGE_VERSION "${PROJECT_VERSION}-preview")

set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)
include(CTest)

find_package(Threads REQUIRED)

option(CRYSTAL_ENABLE_WERROR "Treat project warnings as errors" ON)
option(CRYSTAL_BUILD_GUI "Build the Qt desktop workbench" OFF)

function(crystal_public_library target)
    get_target_property(crystal_target_type ${target} TYPE)
    if(crystal_target_type STREQUAL "INTERFACE_LIBRARY")
        target_compile_features(${target} INTERFACE cxx_std_23)
        target_include_directories(${target}
            INTERFACE
                $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
                $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        )
    else()
        target_compile_features(${target} PUBLIC cxx_std_23)
        target_include_directories(${target}
            PUBLIC
                $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
                $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        )
    endif()
endfunction()

# Low-level platform adapter. No compiler/project/toolchain knowledge is allowed here.
add_library(crystal_platform STATIC
    src/workbench/directory_watcher.cpp
    src/workbench/interactive_process.cpp
    src/workbench/path_codec.cpp
    src/workbench/platform_win32.cpp
    src/workbench/process.cpp
)
crystal_public_library(crystal_platform)
target_link_libraries(crystal_platform PUBLIC Threads::Threads)

# External compiler adapter, diagnostics, single-file build/run, and async task facade.
add_library(crystal_compiler STATIC
    src/workbench/compiler.cpp
    src/workbench/compiler_adapter.cpp
    src/workbench/compiler_dependencies.cpp
    src/workbench/compiler_tasks.cpp
    src/workbench/diagnostics.cpp
)
crystal_public_library(crystal_compiler)
target_link_libraries(crystal_compiler PUBLIC crystal_platform)

# Toolchain definitions, probing, and persistent registry.
add_library(crystal_toolchain STATIC
    src/workbench/toolchain.cpp
    src/workbench/toolchain_registry.cpp
)
crystal_public_library(crystal_toolchain)
target_link_libraries(crystal_toolchain PUBLIC crystal_platform)
target_include_directories(crystal_toolchain PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann/single_include
)

# Project model, dependency tracking, path indexing, and build orchestration.
add_library(crystal_project STATIC
    src/workbench/project_build.cpp
    src/workbench/project_build_plan.cpp
    src/workbench/project_build_task.cpp
    src/workbench/project_compile.cpp
    src/workbench/project_dependencies.cpp
    src/workbench/project_json.cpp
    src/workbench/project_model.cpp
    src/workbench/project_path_index.cpp
    src/workbench/project_progress.cpp
    src/workbench/project_state.cpp
    src/workbench/project_templates.cpp
    src/workbench/project_workspace.cpp
)
crystal_public_library(crystal_project)
target_link_libraries(crystal_project PUBLIC
    crystal_compiler
    crystal_toolchain
    crystal_platform
)
target_include_directories(crystal_project PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann/single_include
)

add_library(crystal_debug_contracts INTERFACE)
crystal_public_library(crystal_debug_contracts)

add_library(crystal_application_contracts INTERFACE)
crystal_public_library(crystal_application_contracts)

add_library(crystal_application STATIC
    src/workbench/application_contract_mapping.cpp
    src/workbench/session_application_port.cpp
    src/workbench/task_scheduler.cpp
    src/workbench/workbench_projects.cpp
    src/workbench/workbench_session.cpp
    src/workbench/workbench_toolchains.cpp
)
crystal_public_library(crystal_application)
target_link_libraries(crystal_application
    PUBLIC
    crystal_application_contracts
    PRIVATE
    crystal_project
    crystal_toolchain
    crystal_compiler
    crystal_platform
)

add_library(crystal_debug STATIC
    src/debug/gdb_mi_adapter.cpp
    src/debug/gdb_mi_parser.cpp
)
crystal_public_library(crystal_debug)
target_link_libraries(crystal_debug
    PUBLIC crystal_debug_contracts
    PRIVATE crystal_platform
)

if(WIN32)
    target_compile_definitions(crystal_platform
        PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00
    )
    target_link_libraries(crystal_platform PUBLIC kernel32)
    target_link_libraries(crystal_platform PRIVATE
        advapi32
        bcrypt
        ole32
        shell32
    )
endif()

# Composition facade used by current CLI/tests. Future GUI widgets depend on
# crystal_application_contracts; the composition root supplies the ApplicationPort.
add_library(crystal_workbench INTERFACE)
target_link_libraries(crystal_workbench INTERFACE
    crystal_application
)

function(crystal_configure_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        if(CRYSTAL_ENABLE_WERROR)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
            "-ffile-prefix-map=${CMAKE_SOURCE_DIR}=."
            "-ffile-prefix-map=${CMAKE_BINARY_DIR}=build"
            -fno-ident
        )
        if(CRYSTAL_ENABLE_WERROR)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

foreach(crystal_library IN ITEMS
    crystal_platform
    crystal_compiler
    crystal_toolchain
    crystal_project
    crystal_application
    crystal_debug
)
    crystal_configure_warnings(${crystal_library})
endforeach()

if(CRYSTAL_BUILD_GUI)
    find_package(Qt6 6.13.0 EXACT REQUIRED COMPONENTS Concurrent Widgets)

    add_library(crystal_gui STATIC
        src/gui/main_window.cpp
    )
    target_compile_features(crystal_gui PUBLIC cxx_std_23)
    target_include_directories(crystal_gui PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/gui>
    )
    target_link_libraries(crystal_gui
        PUBLIC
            crystal_application_contracts
            Qt6::Concurrent
            Qt6::Widgets
    )
    crystal_configure_warnings(crystal_gui)

    add_executable(crystal-cpp-ide-gui WIN32
        src/gui/main.cpp
    )
    target_link_libraries(crystal-cpp-ide-gui PRIVATE
        crystal_application
        crystal_gui
    )
    target_compile_definitions(crystal-cpp-ide-gui PRIVATE
        CRYSTAL_VERSION="${PROJECT_VERSION}"
    )
    crystal_configure_warnings(crystal-cpp-ide-gui)
    install(TARGETS crystal-cpp-ide-gui
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
endif()

add_executable(crystal-cpp-ide
    src/cli/build_commands.cpp
    src/cli/command_support.cpp
    src/cli/commands.cpp
    src/cli/main.cpp
    src/cli/project_commands.cpp
    src/cli/toolchain_commands.cpp
)
target_link_libraries(crystal-cpp-ide PRIVATE crystal_workbench)
target_compile_definitions(crystal-cpp-ide PRIVATE
    CRYSTAL_VERSION="${PROJECT_VERSION}"
)
if(MINGW)
    target_link_options(crystal-cpp-ide PRIVATE
        -municode
        -static
        -static-libgcc
        -static-libstdc++
        $<$<CONFIG:Release>:-Wl,--no-insert-timestamp>
    )
endif()
crystal_configure_warnings(crystal-cpp-ide)

set(CRYSTAL_SOURCE_COMMIT "unknown")
set(CRYSTAL_SOURCE_DIRTY "true")
set(CRYSTAL_SOURCE_DATE_EPOCH "315532800")
set(CRYSTAL_RELEASE_METADATA_SCRIPT
    "${CMAKE_SOURCE_DIR}/tools/generate-release-metadata.ps1")
set(CRYSTAL_COMPONENT_MANIFEST
    "${CMAKE_SOURCE_DIR}/config/components.lock.json")
find_package(Git QUIET)
if(Git_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" rev-parse --verify HEAD
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        RESULT_VARIABLE crystal_git_commit_result
        OUTPUT_VARIABLE crystal_git_commit
        ERROR_QUIET
        OUTPUT_STRIP_TRAILING_WHITESPACE
        TIMEOUT 10
    )
    if(crystal_git_commit_result EQUAL 0 AND NOT crystal_git_commit STREQUAL "")
        set(CRYSTAL_SOURCE_COMMIT "${crystal_git_commit}")
    endif()

    execute_process(
        COMMAND "${GIT_EXECUTABLE}" status --porcelain --untracked-files=normal
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        RESULT_VARIABLE crystal_git_status_result
        OUTPUT_VARIABLE crystal_git_status
        ERROR_QUIET
        OUTPUT_STRIP_TRAILING_WHITESPACE
        TIMEOUT 10
    )
    if(crystal_git_status_result EQUAL 0 AND crystal_git_status STREQUAL "")
        set(CRYSTAL_SOURCE_DIRTY "false")
    endif()

    execute_process(
        COMMAND "${GIT_EXECUTABLE}" show -s --format=%ct HEAD
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        RESULT_VARIABLE crystal_git_epoch_result
        OUTPUT_VARIABLE crystal_git_epoch
        ERROR_QUIET
        OUTPUT_STRIP_TRAILING_WHITESPACE
        TIMEOUT 10
    )
    if(crystal_git_epoch_result EQUAL 0 AND crystal_git_epoch MATCHES "^[0-9]+$")
        set(CRYSTAL_SOURCE_DATE_EPOCH "${crystal_git_epoch}")
    endif()
endif()

configure_file(
    cmake/install-release-metadata.cmake.in
    "${CMAKE_BINARY_DIR}/install-release-metadata.cmake"
    @ONLY
)

install(TARGETS crystal-cpp-ide RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/crystal DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES
    LICENSE
    NOTICE
    docs/release/THIRD-PARTY-NOTICES.md
    DESTINATION .
)
install(FILES
    docs/release/CORE-PREVIEW-README.md
    DESTINATION .
    RENAME README.md
)
install(FILES
    docs/development.md
    docs/release/COMPONENT-UPDATES.md
    DESTINATION docs
)
install(DIRECTORY docs/release DESTINATION docs
    FILES_MATCHING
        PATTERN "*.md"
        PATTERN "COMPONENT-UPDATES.md" EXCLUDE
        PATTERN "PUBLIC-RELEASE.md" EXCLUDE
)
install(FILES config/components.lock.json DESTINATION config)
install(FILES
    tools/bootstrap-environment.ps1
    tools/check-components.ps1
    tools/update-component.ps1
    tools/verify-git-version.ps1
    DESTINATION tools
)
install(FILES
    third_party/nlohmann/LICENSE.MIT
    DESTINATION licenses/nlohmann-json
)
install(FILES
    licenses/gcc-runtime/COPYING.RUNTIME
    DESTINATION licenses/gcc-runtime
)
install(FILES
    licenses/mingw-w64/COPYING
    DESTINATION licenses/mingw-w64
)
install(SCRIPT "${CMAKE_BINARY_DIR}/install-release-metadata.cmake")

if(BUILD_TESTING)
    if(WIN32)
        add_executable(handle-inheritance-probe tests/handle_inheritance_probe.cpp)
        target_compile_definitions(handle-inheritance-probe PRIVATE
            NOMINMAX WIN32_LEAN_AND_MEAN
        )
        crystal_configure_warnings(handle-inheritance-probe)

        add_executable(process-tree-probe tests/process_tree_probe.cpp)
        target_compile_definitions(process-tree-probe PRIVATE
            NOMINMAX WIN32_LEAN_AND_MEAN
        )
        if(MINGW)
            target_link_options(process-tree-probe PRIVATE -municode)
        endif()
        crystal_configure_warnings(process-tree-probe)

        add_executable(slow-process-probe tests/slow_process_probe.cpp)
        crystal_configure_warnings(slow-process-probe)
    endif()

    add_executable(application-contract-probe
        tests/application_contract_probe.cpp
    )
    target_link_libraries(application-contract-probe PRIVATE
        crystal_application_contracts
    )
    crystal_configure_warnings(application-contract-probe)

    add_executable(debug-contract-probe
        tests/debug_contract_probe.cpp
    )
    target_link_libraries(debug-contract-probe PRIVATE
        crystal_debug_contracts
    )
    crystal_configure_warnings(debug-contract-probe)

    add_executable(parser-fuzz-probe
        tests/parser_fuzz_probe.cpp
    )
    target_link_libraries(parser-fuzz-probe PRIVATE
        crystal_workbench
        crystal_debug
    )
    target_include_directories(parser-fuzz-probe PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/debug
        ${CMAKE_CURRENT_SOURCE_DIR}/src/workbench
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann/single_include
    )
    crystal_configure_warnings(parser-fuzz-probe)

    file(TO_CMAKE_PATH "${CRYSTAL_MINGW_ROOT}" CRYSTAL_TEST_MINGW_ROOT_NORMALIZED)
    add_executable(workbench-tests
        tests/test_application.cpp
        tests/test_cli.cpp
        tests/test_main.cpp
        tests/test_compiler.cpp
        tests/test_debug.cpp
        tests/test_diagnostics.cpp
        tests/test_process.cpp
        tests/test_project.cpp
        tests/test_session.cpp
        tests/test_tasks.cpp
        tests/test_toolchain.cpp
    )
    target_link_libraries(workbench-tests PRIVATE crystal_workbench crystal_debug)
    target_compile_definitions(workbench-tests PRIVATE
        CRYSTAL_TEST_CMAKE="${CMAKE_COMMAND}"
        CRYSTAL_TEST_CLI="$<TARGET_FILE:crystal-cpp-ide>"
        CRYSTAL_TEST_VERSION="${PROJECT_VERSION}"
        CRYSTAL_TEST_MINGW_ROOT="${CRYSTAL_TEST_MINGW_ROOT_NORMALIZED}"
        CRYSTAL_TEST_GDB="${CRYSTAL_TEST_MINGW_ROOT_NORMALIZED}/bin/gdb.exe"
        CRYSTAL_TEST_C_COMPILER="${CMAKE_C_COMPILER}"
        CRYSTAL_TEST_CXX_COMPILER="${CMAKE_CXX_COMPILER}"
        CRYSTAL_TEST_HANDLE_PROBE="$<TARGET_FILE:handle-inheritance-probe>"
        CRYSTAL_TEST_TREE_PROBE="$<TARGET_FILE:process-tree-probe>"
        CRYSTAL_TEST_SLOW_PROBE="$<TARGET_FILE:slow-process-probe>"
    )
    target_include_directories(workbench-tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/debug
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann/single_include
    )
    if(WIN32)
        add_dependencies(workbench-tests handle-inheritance-probe)
        add_dependencies(workbench-tests process-tree-probe)
        add_dependencies(workbench-tests slow-process-probe)
    endif()
    if(MINGW)
        target_link_options(workbench-tests PRIVATE
            $<$<CONFIG:Release>:-Wl,--no-insert-timestamp>
        )
    endif()
    crystal_configure_warnings(workbench-tests)

    foreach(test_name process toolchain diagnostics compiler cli task project session application debug)
        add_test(NAME ${test_name} COMMAND workbench-tests ${test_name})
        set_tests_properties(${test_name} PROPERTIES TIMEOUT 120)
    endforeach()
    set_tests_properties(debug PROPERTIES TIMEOUT 60)
    add_test(NAME contract COMMAND application-contract-probe)
    add_test(NAME debug_contract COMMAND debug-contract-probe)
    set_tests_properties(contract debug_contract PROPERTIES TIMEOUT 60)
    add_test(
        NAME architecture
        COMMAND ${CMAKE_COMMAND}
            -DCRYSTAL_SOURCE_ROOT=${CMAKE_SOURCE_DIR}
            -P ${CMAKE_SOURCE_DIR}/tools/check-architecture.cmake
    )
    set_tests_properties(architecture PROPERTIES TIMEOUT 60)
    if(WIN32)
        find_program(CRYSTAL_POWERSHELL_EXECUTABLE NAMES powershell pwsh)
        if(CRYSTAL_POWERSHELL_EXECUTABLE)
            add_test(
                NAME gdb_sourcemap
                COMMAND ${CRYSTAL_POWERSHELL_EXECUTABLE}
                    -NoProfile
                    -ExecutionPolicy Bypass
                    -File ${CMAKE_SOURCE_DIR}/tools/verify-gdb-sourcemap.ps1
                    -CliPath $<TARGET_FILE:crystal-cpp-ide>
                    -CompilerPath ${CMAKE_CXX_COMPILER}
            )
            set_tests_properties(gdb_sourcemap PROPERTIES TIMEOUT 120)
            add_test(
                NAME component_update
                COMMAND ${CRYSTAL_POWERSHELL_EXECUTABLE}
                    -NoProfile
                    -ExecutionPolicy Bypass
                    -File ${CMAKE_SOURCE_DIR}/tools/test-component-updater.ps1
            )
            set_tests_properties(component_update PROPERTIES TIMEOUT 60)
            add_test(
                NAME parser_fuzz_smoke
                COMMAND ${CRYSTAL_POWERSHELL_EXECUTABLE}
                    -NoProfile
                    -ExecutionPolicy Bypass
                    -File ${CMAKE_SOURCE_DIR}/tools/run-parser-fuzz-smoke.ps1
                    -ProbePath $<TARGET_FILE:parser-fuzz-probe>
            )
            set_tests_properties(parser_fuzz_smoke PROPERTIES TIMEOUT 120)
        endif()
    endif()
endif()

set(CPACK_GENERATOR "External")
set(CPACK_PACKAGE_NAME "Crystal C++ IDE Core")
set(CPACK_PACKAGE_VENDOR "Crystal C++ IDE project")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Windows x64 C/C++ workbench core technical preview")
set(CPACK_PACKAGE_VERSION "${CRYSTAL_PACKAGE_VERSION}")
set(CPACK_PACKAGE_DIRECTORY "${CMAKE_BINARY_DIR}/package")
set(CPACK_PACKAGE_FILE_NAME
    "crystal-cpp-ide-core-${CRYSTAL_PACKAGE_VERSION}-windows-x64")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
set(CPACK_RESOURCE_FILE_README "${CMAKE_SOURCE_DIR}/README.md")
set(CPACK_EXTERNAL_ENABLE_STAGING TRUE)
set(CPACK_EXTERNAL_PACKAGE_SCRIPT
    "${CMAKE_SOURCE_DIR}/cmake/crystal-cpack-external.cmake")
include(CPack)
