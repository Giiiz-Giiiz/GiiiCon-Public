# Generates giii_build_config.h describing exactly what was built.
#
#   giii_add_buildinfo(TARGET <lib> OUT_DIR <dir> PROFILE <name> BOARD <id> IDF_VERSION <ver>)
#
# The header is regenerated on every build (not only at configure time) so the
# embedded commit can never go stale; it is rewritten only when its content
# changes. Values come from git and the build configuration only (no wall-clock
# time), so identical inputs give an identical header and a reproducible build.

set(GIII_BUILDINFO_SCRIPT "${CMAKE_CURRENT_LIST_FILE}")

function(giii_add_buildinfo)
    cmake_parse_arguments(ARG "" "TARGET;OUT_DIR;PROFILE;BOARD;IDF_VERSION" "" ${ARGN})
    set(header "${ARG_OUT_DIR}/giii_build_config.h")
    add_custom_target(${ARG_TARGET}_buildinfo
        COMMAND "${CMAKE_COMMAND}"
                "-DOUT_DIR=${ARG_OUT_DIR}" "-DPROFILE=${ARG_PROFILE}" "-DBOARD=${ARG_BOARD}"
                "-DIDF_VERSION=${ARG_IDF_VERSION}"
                -P "${GIII_BUILDINFO_SCRIPT}"
        BYPRODUCTS "${header}"
        COMMENT "Generating GiiiCon build info"
        VERBATIM)
    add_dependencies(${ARG_TARGET} ${ARG_TARGET}_buildinfo)
    target_include_directories(${ARG_TARGET} PRIVATE "${ARG_OUT_DIR}")
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    get_filename_component(repo_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

    set(git_sha "unknown")
    set(git_dirty 1)
    set(commit_epoch 0)
    find_package(Git QUIET)
    if(GIT_FOUND)
        execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
                        WORKING_DIRECTORY "${repo_root}"
                        OUTPUT_VARIABLE out RESULT_VARIABLE rc
                        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(rc EQUAL 0)
            set(git_sha "${out}")
            # Commit time, not build time: a floor for the device's clock (index expiry, #19).
            execute_process(COMMAND "${GIT_EXECUTABLE}" log -1 --format=%ct
                            WORKING_DIRECTORY "${repo_root}"
                            OUTPUT_VARIABLE ct RESULT_VARIABLE rc2
                            OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
            if(rc2 EQUAL 0 AND ct MATCHES "^[0-9]+$")
                set(commit_epoch "${ct}")
            endif()
            execute_process(COMMAND "${GIT_EXECUTABLE}" status --porcelain --untracked-files=no
                            WORKING_DIRECTORY "${repo_root}"
                            OUTPUT_VARIABLE status RESULT_VARIABLE rc
                            OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
            if(rc EQUAL 0 AND status STREQUAL "")
                set(git_dirty 0)
            endif()
        endif()
    endif()

    file(READ "${repo_root}/toolchain.lock.json" lock_content)
    string(SHA256 lock_sha "${lock_content}")

    string(SUBSTRING "${git_sha}" 0 12 build_id)
    if(git_dirty)
        string(APPEND build_id "-dirty")
    endif()
    string(APPEND build_id "-${PROFILE}")

    set(GIII_GIT_SHA "${git_sha}")
    set(GIII_GIT_DIRTY ${git_dirty})
    set(GIII_PROFILE "${PROFILE}")
    set(GIII_BOARD "${BOARD}")
    set(GIII_IDF_VERSION "${IDF_VERSION}")
    set(GIII_TOOLCHAIN_LOCK_SHA256 "${lock_sha}")
    set(GIII_BUILD_ID "${build_id}")
    set(GIII_COMMIT_EPOCH "${commit_epoch}")
    # OS identity for updates (#28): firmware/os-version.json
    set(os_version "0.0.0")
    set(os_security 0)
    set(os_schema 0)
    if(EXISTS "${repo_root}/firmware/os-version.json")
        file(READ "${repo_root}/firmware/os-version.json" os_json)
        string(JSON os_version GET "${os_json}" version)
        string(JSON os_security GET "${os_json}" security_version)
        string(JSON os_schema GET "${os_json}" settings_schema)
    endif()
    set(GIII_OS_VERSION "${os_version}")
    set(GIII_OS_SECURITY_VERSION "${os_security}")
    set(GIII_OS_SETTINGS_SCHEMA "${os_schema}")
    # configure_file only touches the output when the content changes.
    configure_file("${CMAKE_CURRENT_LIST_DIR}/giii_build_config.h.in"
                   "${OUT_DIR}/giii_build_config.h" @ONLY)
endif()
