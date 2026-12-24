if(NOT DEFINED CRYSTAL_SOURCE_ROOT)
    message(FATAL_ERROR "CRYSTAL_SOURCE_ROOT is required")
endif()

foreach(required_legal_file IN ITEMS
    LICENSE
    NOTICE
    third_party/nlohmann/LICENSE.MIT
)
    if(NOT EXISTS "${CRYSTAL_SOURCE_ROOT}/${required_legal_file}")
        message(FATAL_ERROR "Missing required legal file: ${required_legal_file}")
    endif()
endforeach()
file(READ "${CRYSTAL_SOURCE_ROOT}/LICENSE" license_text)
string(FIND "${license_text}" "GNU GENERAL PUBLIC LICENSE" license_title)
if(license_title EQUAL -1)
    message(FATAL_ERROR "LICENSE does not contain GNU GPL text")
endif()
file(READ "${CRYSTAL_SOURCE_ROOT}/NOTICE" notice_text)
string(FIND "${notice_text}" "SPDX-License-Identifier: GPL-3.0-or-later" spdx_position)
if(spdx_position EQUAL -1)
    message(FATAL_ERROR "NOTICE must declare GPL-3.0-or-later")
endif()

file(READ "${CRYSTAL_SOURCE_ROOT}/CMakeLists.txt" cmake_text)
foreach(required_target IN ITEMS
    crystal_platform
    crystal_compiler
    crystal_toolchain
    crystal_project
    crystal_debug_contracts
    crystal_application_contracts
    crystal_application
    crystal_debug
    crystal_gui
    crystal_workbench
)
    string(FIND "${cmake_text}" "add_library(${required_target}" target_position)
    if(target_position EQUAL -1)
        message(FATAL_ERROR "Missing architecture target: ${required_target}")
    endif()
endforeach()
if(cmake_text MATCHES "add_library\\(workbench_core")
    message(FATAL_ERROR "Monolithic workbench_core target must not return")
endif()

function(check_forbidden_include file patterns)
    file(READ "${CRYSTAL_SOURCE_ROOT}/${file}" source_text)
    foreach(pattern IN LISTS patterns)
        get_filename_component(pattern_name "${pattern}" NAME)
        string(REPLACE "." "\\." pattern_regex "${pattern_name}")
        string(REGEX MATCH
            "#[ \t]*include[ \t]*[<\"][^>\"]*${pattern_regex}[>\"]"
            forbidden_include
            "${source_text}")
        if(NOT forbidden_include STREQUAL "")
            message(FATAL_ERROR "Forbidden architecture dependency ${pattern} in ${file}")
        endif()
    endforeach()
endfunction()

function(check_forbidden_text file patterns)
    file(READ "${CRYSTAL_SOURCE_ROOT}/${file}" source_text)
    foreach(pattern IN LISTS patterns)
        string(FIND "${source_text}" "${pattern}" position)
        if(NOT position EQUAL -1)
            message(FATAL_ERROR "Forbidden compiler-specific text ${pattern} in ${file}")
        endif()
    endforeach()
endfunction()

check_forbidden_include(
    "src/workbench/process.cpp"
    "crystal/ide/compiler.hpp;crystal/ide/toolchain.hpp;crystal/ide/project.hpp"
)
check_forbidden_include(
    "src/workbench/toolchain.cpp"
    "crystal/ide/compiler.hpp;crystal/ide/project.hpp"
)
check_forbidden_include(
    "src/workbench/toolchain_registry.cpp"
    "crystal/ide/compiler.hpp;crystal/ide/project.hpp"
)
check_forbidden_include(
    "src/workbench/compiler.cpp"
    "crystal/ide/toolchain.hpp;crystal/ide/project.hpp"
)
check_forbidden_include(
    "src/workbench/compiler_tasks.cpp"
    "crystal/ide/toolchain.hpp;crystal/ide/project.hpp"
)

file(GLOB contract_headers RELATIVE "${CRYSTAL_SOURCE_ROOT}"
    "${CRYSTAL_SOURCE_ROOT}/include/crystal/ide/*_contracts.hpp"
)
list(APPEND contract_headers "include/crystal/ide/application_runtime.hpp")
list(REMOVE_DUPLICATES contract_headers)
foreach(contract_header IN LISTS contract_headers)
    check_forbidden_include(
        "${contract_header}"
        "compiler.hpp;project.hpp;toolchain.hpp;workbench_session.hpp;task_scheduler.hpp;process.hpp;diagnostics.hpp"
    )
    file(READ "${CRYSTAL_SOURCE_ROOT}/${contract_header}" contract_text)
    string(REGEX MATCHALL
        "#[ \t]*include[ \t]*[<\"][^>\"]*crystal/ide/[^>\"]*[>\"]"
        contract_internal_includes
        "${contract_text}")
    foreach(internal_include IN LISTS contract_internal_includes)
        string(REGEX MATCH
            "(application_contracts|application_runtime|debug_contracts|diagnostic|error|task)\\.hpp[>\"]"
            allowed_include
            "${internal_include}")
        if(allowed_include STREQUAL "")
            message(FATAL_ERROR
                "Application contract includes a non-contract header: ${contract_header}")
        endif()
    endforeach()
    string(FIND "${contract_text}" "#include <windows.h>" windows_contract_position)
    if(NOT windows_contract_position EQUAL -1)
        message(FATAL_ERROR "Win32 include leaked into application contract: ${contract_header}")
    endif()
    string(FIND "${contract_text}" "#include <Q" qt_contract_position)
    if(NOT qt_contract_position EQUAL -1)
        message(FATAL_ERROR "Qt include leaked into application contract: ${contract_header}")
    endif()
endforeach()

foreach(dependency_free_contract IN ITEMS
    crystal_debug_contracts
    crystal_application_contracts
)
    if(cmake_text MATCHES "target_link_libraries\\(crystal_application_contracts|target_link_libraries\\(crystal_debug_contracts")
        message(FATAL_ERROR "contract target must remain dependency-free: ${dependency_free_contract}")
    endif()
endforeach()

file(GLOB_RECURSE non_gui_sources
    "${CRYSTAL_SOURCE_ROOT}/include/crystal/*.h"
    "${CRYSTAL_SOURCE_ROOT}/include/crystal/*.hpp"
    "${CRYSTAL_SOURCE_ROOT}/src/workbench/*.c"
    "${CRYSTAL_SOURCE_ROOT}/src/workbench/*.cc"
    "${CRYSTAL_SOURCE_ROOT}/src/workbench/*.cpp"
    "${CRYSTAL_SOURCE_ROOT}/src/workbench/*.cxx"
    "${CRYSTAL_SOURCE_ROOT}/src/workbench/*.h"
    "${CRYSTAL_SOURCE_ROOT}/src/workbench/*.hpp"
    "${CRYSTAL_SOURCE_ROOT}/src/cli/*.c"
    "${CRYSTAL_SOURCE_ROOT}/src/cli/*.cc"
    "${CRYSTAL_SOURCE_ROOT}/src/cli/*.cpp"
    "${CRYSTAL_SOURCE_ROOT}/src/cli/*.cxx"
    "${CRYSTAL_SOURCE_ROOT}/src/cli/*.h"
    "${CRYSTAL_SOURCE_ROOT}/src/cli/*.hpp"
    "${CRYSTAL_SOURCE_ROOT}/src/compiler/*.c"
    "${CRYSTAL_SOURCE_ROOT}/src/compiler/*.cc"
    "${CRYSTAL_SOURCE_ROOT}/src/compiler/*.cpp"
    "${CRYSTAL_SOURCE_ROOT}/src/compiler/*.cxx"
    "${CRYSTAL_SOURCE_ROOT}/src/compiler/*.h"
    "${CRYSTAL_SOURCE_ROOT}/src/compiler/*.hpp"
    "${CRYSTAL_SOURCE_ROOT}/src/debug/*.c"
    "${CRYSTAL_SOURCE_ROOT}/src/debug/*.cc"
    "${CRYSTAL_SOURCE_ROOT}/src/debug/*.cpp"
    "${CRYSTAL_SOURCE_ROOT}/src/debug/*.cxx"
    "${CRYSTAL_SOURCE_ROOT}/src/debug/*.h"
    "${CRYSTAL_SOURCE_ROOT}/src/debug/*.hpp"
)
foreach(non_gui_file IN LISTS non_gui_sources)
    file(READ "${non_gui_file}" non_gui_text)
    string(FIND "${non_gui_text}" "#include <Q" qt_angle_position)
    string(FIND "${non_gui_text}" "#include \"Q" qt_quote_position)
    if(NOT qt_angle_position EQUAL -1 OR NOT qt_quote_position EQUAL -1)
        message(FATAL_ERROR "Qt include leaked into non-GUI source: ${non_gui_file}")
    endif()
endforeach()

file(GLOB_RECURSE gui_sources
    "${CRYSTAL_SOURCE_ROOT}/src/gui/*.c"
    "${CRYSTAL_SOURCE_ROOT}/src/gui/*.cc"
    "${CRYSTAL_SOURCE_ROOT}/src/gui/*.cpp"
    "${CRYSTAL_SOURCE_ROOT}/src/gui/*.cxx"
    "${CRYSTAL_SOURCE_ROOT}/src/gui/*.h"
    "${CRYSTAL_SOURCE_ROOT}/src/gui/*.hpp"
)
foreach(gui_file IN LISTS gui_sources)
    file(READ "${gui_file}" gui_text)
    foreach(forbidden_header IN ITEMS
        compiler.hpp
        project.hpp
        toolchain.hpp
        process.hpp
        workbench_session.hpp
        task_scheduler.hpp
    )
        string(FIND "${gui_text}" "#include \"crystal/ide/${forbidden_header}" dependency_position)
        if(NOT dependency_position EQUAL -1)
            message(FATAL_ERROR
                "GUI source includes domain implementation header ${forbidden_header}: ${gui_file}")
        endif()
    endforeach()
    string(FIND "${gui_text}" "#include <windows.h>" gui_windows_position)
    if(NOT gui_windows_position EQUAL -1)
        message(FATAL_ERROR "Win32 include leaked into GUI source: ${gui_file}")
    endif()
endforeach()

foreach(project_file IN ITEMS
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
    check_forbidden_text(
        "${project_file}"
        "ar.exe;-static;-shared;-mwindows;-MMD;-MF;ProcessRunner;parse_gcc_diagnostics;parse_gcc_dependency_file;crystal/ide/process.hpp"
    )
endforeach()

foreach(cli_file IN ITEMS
    src/cli/build_commands.cpp
    src/cli/command_support.cpp
    src/cli/commands.cpp
    src/cli/main.cpp
    src/cli/project_commands.cpp
    src/cli/toolchain_commands.cpp
)
    check_forbidden_text(
        "${cli_file}"
        "ToolchainRegistry;ProjectBuildService;create_project_from_template;ProgramRunner;CompilerService;ProcessRunner;crystal::ide::probe_toolchain"
    )
endforeach()

foreach(portable_file IN ITEMS
    src/workbench/application_contract_mapping.cpp
    src/workbench/application_contract_mapping.hpp
    src/workbench/diagnostics.cpp
    src/workbench/compiler.cpp
    src/workbench/compiler_adapter.cpp
    src/workbench/compiler_dependencies.cpp
    src/workbench/compiler_dependencies.hpp
    src/workbench/compiler_tasks.cpp
    src/workbench/task_scheduler.cpp
    src/workbench/toolchain.cpp
    src/workbench/toolchain_registry.cpp
    src/workbench/project_build.cpp
    src/workbench/project_build_plan.cpp
    src/workbench/project_build_plan.hpp
    src/workbench/project_build_task.cpp
    src/workbench/project_compile.cpp
    src/workbench/project_compile.hpp
    src/workbench/project_dependencies.cpp
    src/workbench/project_dependencies.hpp
    src/workbench/project_model.cpp
    src/workbench/project_path_index.cpp
    src/workbench/project_path_index.hpp
    src/workbench/project_progress.cpp
    src/workbench/project_progress.hpp
    src/workbench/project_json.cpp
    src/workbench/project_state.cpp
    src/workbench/project_workspace.cpp
    src/workbench/json_support.hpp
    src/workbench/workbench_session.cpp
    src/workbench/workbench_projects.cpp
    src/workbench/session_application_port.cpp
    src/workbench/workbench_toolchains.cpp
    src/debug/gdb_mi_adapter.cpp
    src/debug/gdb_mi_parser.cpp
    src/debug/gdb_mi_parser.hpp
    src/cli/build_commands.cpp
    src/cli/command_support.cpp
    src/cli/main.cpp
    src/cli/commands.cpp
    src/cli/project_commands.cpp
    src/cli/toolchain_commands.cpp
)
    file(READ "${CRYSTAL_SOURCE_ROOT}/${portable_file}" portable_text)
    string(FIND "${portable_text}" "#include <windows.h>" windows_position)
    if(NOT windows_position EQUAL -1)
        message(FATAL_ERROR "Win32 include leaked into business/presentation file: ${portable_file}")
    endif()
endforeach()

function(get_target_link_block target output)
    string(REGEX MATCHALL "target_link_libraries\\(${target}[ \t\r\n]+[^)]*\\)" blocks "${cmake_text}")
    if(blocks STREQUAL "")
        message(FATAL_ERROR "Cannot inspect target_link_libraries for ${target}")
    endif()
    string(JOIN "\n" joined ${blocks})
    set(${output} "${joined}" PARENT_SCOPE)
endfunction()

get_target_link_block(crystal_platform platform_links)
get_target_link_block(crystal_compiler compiler_links)
get_target_link_block(crystal_toolchain toolchain_links)
get_target_link_block(crystal_project project_links)
get_target_link_block(crystal_application application_links)
get_target_link_block(crystal_debug debug_links)
get_target_link_block(crystal_gui gui_links)

foreach(forbidden IN ITEMS crystal_compiler crystal_toolchain crystal_project)
    if(platform_links MATCHES "${forbidden}")
        message(FATAL_ERROR "crystal_platform depends upward on ${forbidden}")
    endif()
endforeach()
foreach(forbidden IN ITEMS crystal_toolchain crystal_project)
    if(compiler_links MATCHES "${forbidden}")
        message(FATAL_ERROR "crystal_compiler depends upward on ${forbidden}")
    endif()
endforeach()
foreach(forbidden IN ITEMS crystal_compiler crystal_project crystal_application crystal_workbench crystal-cpp-ide)
    if(toolchain_links MATCHES "${forbidden}")
        message(FATAL_ERROR "crystal_toolchain depends upward on ${forbidden}")
    endif()
endforeach()
if(project_links MATCHES "crystal_workbench|crystal-cpp-ide|workbench-tests")
    message(FATAL_ERROR "crystal_project depends on a composition or presentation target")
endif()
if(project_links MATCHES "crystal_application")
    message(FATAL_ERROR "crystal_project depends upward on crystal_application")
endif()
if(application_links MATCHES "crystal_workbench|crystal-cpp-ide|workbench-tests")
    message(FATAL_ERROR "crystal_application depends on composition or presentation target")
endif()
if(NOT application_links MATCHES "crystal_application_contracts")
    message(FATAL_ERROR "crystal_application must expose crystal_application_contracts")
endif()
if(NOT debug_links MATCHES "crystal_debug_contracts")
    message(FATAL_ERROR "crystal_debug must expose crystal_debug_contracts")
endif()
if(debug_links MATCHES "crystal_compiler|crystal_toolchain|crystal_project|crystal_application|crystal_workbench|crystal_gui|Qt")
    message(FATAL_ERROR "crystal_debug depends on a forbidden layer")
endif()

if(NOT gui_links MATCHES "crystal_application_contracts")
    message(FATAL_ERROR "crystal_gui must expose crystal_application_contracts")
endif()
string(REGEX REPLACE
    "crystal_application_contracts|Qt6::Widgets|Qt6::Concurrent|PUBLIC|target_link_libraries\\(crystal_gui|[ \t\r\n)]"
    ""
    unexpected_gui_links
    "${gui_links}"
)
if(NOT unexpected_gui_links STREQUAL "")
    message(FATAL_ERROR "crystal_gui links unexpected targets: ${unexpected_gui_links}")
endif()

message(STATUS "Architecture dependency guard passed")
