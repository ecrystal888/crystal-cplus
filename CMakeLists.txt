cmake_minimum_required(VERSION 4.0)

project(CrystalCppIDE VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)
include(CTest)

find_package(Threads REQUIRED)

option(CRYSTAL_ENABLE_WERROR "Treat project warnings as errors" ON)

add_library(workbench_core STATIC
    src/workbench/compiler.cpp
    src/workbench/diagnostics.cpp
    src/workbench/process.cpp
    src/workbench/project.cpp
    src/workbench/toolchain.cpp
)

target_compile_features(workbench_core PUBLIC cxx_std_23)
target_include_directories(workbench_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(workbench_core PUBLIC Threads::Threads)
target_include_directories(workbench_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann/single_include
)

if(WIN32)
    target_compile_definitions(workbench_core
        PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00
    )
    target_link_libraries(workbench_core PUBLIC kernel32 bcrypt)
endif()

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

crystal_configure_warnings(workbench_core)

add_executable(crystal-cpp-ide src/cli/main.cpp)
target_link_libraries(crystal-cpp-ide PRIVATE workbench_core)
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

install(TARGETS crystal-cpp-ide RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/crystal DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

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

    file(TO_CMAKE_PATH "${CRYSTAL_MINGW_ROOT}" CRYSTAL_TEST_MINGW_ROOT_NORMALIZED)
    add_executable(workbench-tests
        tests/test_cli.cpp
        tests/test_main.cpp
        tests/test_compiler.cpp
        tests/test_diagnostics.cpp
        tests/test_process.cpp
        tests/test_project.cpp
        tests/test_tasks.cpp
        tests/test_toolchain.cpp
    )
    target_link_libraries(workbench-tests PRIVATE workbench_core)
    target_compile_definitions(workbench-tests PRIVATE
        CRYSTAL_TEST_CMAKE="${CMAKE_COMMAND}"
        CRYSTAL_TEST_CLI="$<TARGET_FILE:crystal-cpp-ide>"
        CRYSTAL_TEST_MINGW_ROOT="${CRYSTAL_TEST_MINGW_ROOT_NORMALIZED}"
        CRYSTAL_TEST_C_COMPILER="${CMAKE_C_COMPILER}"
        CRYSTAL_TEST_CXX_COMPILER="${CMAKE_CXX_COMPILER}"
        CRYSTAL_TEST_HANDLE_PROBE="$<TARGET_FILE:handle-inheritance-probe>"
        CRYSTAL_TEST_TREE_PROBE="$<TARGET_FILE:process-tree-probe>"
        CRYSTAL_TEST_SLOW_PROBE="$<TARGET_FILE:slow-process-probe>"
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

    foreach(test_name process toolchain diagnostics compiler cli task project)
        add_test(NAME ${test_name} COMMAND workbench-tests ${test_name})
    endforeach()
endif()
