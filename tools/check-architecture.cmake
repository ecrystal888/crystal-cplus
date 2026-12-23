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
    crystal_application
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
        string(FIND "${source_text}" "#include \"${pattern}" position)
        if(NOT position EQUAL -1)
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
    src/workbench/workbench_toolchains.cpp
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

message(STATUS "Architecture dependency guard passed")
