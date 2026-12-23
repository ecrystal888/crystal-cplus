cmake_minimum_required(VERSION 4.0)

project(RedPandaWorkbench VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)
include(CTest)

find_package(Threads REQUIRED)

option(REDPANDA_ENABLE_WERROR "Treat project warnings as errors" ON)

add_library(workbench_core STATIC
    src/driver/compiler.cpp
    src/driver/diagnostics.cpp
    src/driver/process.cpp
    src/driver/toolchain.cpp
)

target_compile_features(workbench_core PUBLIC cxx_std_23)
target_include_directories(workbench_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(workbench_core PUBLIC Threads::Threads)

if(WIN32)
    target_compile_definitions(workbench_core
        PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00
    )
    target_link_libraries(workbench_core PUBLIC kernel32)
endif()

function(redpanda_configure_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        if(REDPANDA_ENABLE_WERROR)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        )
        if(REDPANDA_ENABLE_WERROR)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

redpanda_configure_warnings(workbench_core)

add_executable(redpanda-workbench src/cli/main.cpp)
target_link_libraries(redpanda-workbench PRIVATE workbench_core)
if(MINGW)
    target_link_options(redpanda-workbench PRIVATE -municode)
endif()
redpanda_configure_warnings(redpanda-workbench)

install(TARGETS redpanda-workbench RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

if(BUILD_TESTING)
    file(TO_CMAKE_PATH "${REDPANDA_MINGW_ROOT}" REDPANDA_TEST_MINGW_ROOT_NORMALIZED)
    add_executable(workbench-tests
        tests/test_cli.cpp
        tests/test_main.cpp
        tests/test_compiler.cpp
        tests/test_diagnostics.cpp
        tests/test_process.cpp
        tests/test_toolchain.cpp
    )
    target_link_libraries(workbench-tests PRIVATE workbench_core)
    target_compile_definitions(workbench-tests PRIVATE
        REDPANDA_TEST_CMAKE="${CMAKE_COMMAND}"
        REDPANDA_TEST_CLI="$<TARGET_FILE:redpanda-workbench>"
        REDPANDA_TEST_MINGW_ROOT="${REDPANDA_TEST_MINGW_ROOT_NORMALIZED}"
        REDPANDA_TEST_C_COMPILER="${CMAKE_C_COMPILER}"
        REDPANDA_TEST_CXX_COMPILER="${CMAKE_CXX_COMPILER}"
    )
    redpanda_configure_warnings(workbench-tests)

    foreach(test_name process toolchain diagnostics compiler cli)
        add_test(NAME ${test_name} COMMAND workbench-tests ${test_name})
    endforeach()
endif()
