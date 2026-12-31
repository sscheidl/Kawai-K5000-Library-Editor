# External dependencies.
#
# Policy (specification §1): reuse what is installed, add only what is actually
# required, document everything in docs/THIRD_PARTY_NOTICES.md.

include(FetchContent)

# ---------------------------------------------------------------------------
# Catch2 v3 - test framework (OPEN_QUESTIONS Q6, decided 2026-08-23)
#
# Pinned to a fixed release tag on purpose. Golden tests must not shift
# underneath a release because a dependency moved; changing the pin is a
# deliberate, committed change.
#
# FIND_PACKAGE_ARGS lets an already-installed Catch2 satisfy this without a
# download. K5000_FETCH_CATCH2=OFF disables the download path entirely for
# offline builds, in which case tests are skipped rather than failing configure.
# ---------------------------------------------------------------------------
set(K5000_CATCH2_TAG "v3.7.1" CACHE STRING "Pinned Catch2 release tag")
option(K5000_FETCH_CATCH2 "Download Catch2 if it is not installed locally" ON)

function(k5000_provide_catch2 out_available)
    find_package(Catch2 3 QUIET)
    if(Catch2_FOUND)
        message(STATUS "Catch2: using installed ${Catch2_VERSION}")
        set(${out_available} TRUE PARENT_SCOPE)
        return()
    endif()

    if(NOT K5000_FETCH_CATCH2)
        message(WARNING
            "Catch2 was not found and K5000_FETCH_CATCH2 is OFF - tests will be skipped.")
        set(${out_available} FALSE PARENT_SCOPE)
        return()
    endif()

    message(STATUS "Catch2: fetching ${K5000_CATCH2_TAG}")
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG        ${K5000_CATCH2_TAG}
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(Catch2)

    if(TARGET Catch2::Catch2WithMain)
        list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
        set(CMAKE_MODULE_PATH "${CMAKE_MODULE_PATH}" PARENT_SCOPE)
        set(${out_available} TRUE PARENT_SCOPE)
    else()
        message(WARNING "Catch2 fetch did not produce Catch2::Catch2WithMain - tests skipped.")
        set(${out_available} FALSE PARENT_SCOPE)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# nlohmann/json - reading and writing project files (specification section 20)
#
# Header-only, MIT. Pinned to a release archive whose SHA-256 is checked, so a
# changed download fails the configure step instead of building silently.
# An installed copy of the same major version is preferred.
# ---------------------------------------------------------------------------
set(K5000_JSON_VERSION "3.11.3" CACHE STRING "Pinned nlohmann/json release")
option(K5000_FETCH_JSON "Download nlohmann/json if it is not installed locally" ON)

function(k5000_provide_json)
    find_package(nlohmann_json 3.11 QUIET)
    if(nlohmann_json_FOUND)
        message(STATUS "nlohmann/json: using installed ${nlohmann_json_VERSION}")
        return()
    endif()
    if(NOT K5000_FETCH_JSON)
        message(FATAL_ERROR
            "nlohmann/json 3.11 was not found and K5000_FETCH_JSON is OFF. "
            "Install it, or allow the download.")
    endif()
    message(STATUS "nlohmann/json: fetching ${K5000_JSON_VERSION}")
    FetchContent_Declare(nlohmann_json
        URL      https://github.com/nlohmann/json/releases/download/v${K5000_JSON_VERSION}/json.tar.xz
        URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    set(JSON_Install OFF CACHE INTERNAL "")
    FetchContent_MakeAvailable(nlohmann_json)
endfunction()

# ---------------------------------------------------------------------------
# TAUREON MIDI Engine - the real MIDI port (OPEN_QUESTIONS Q8, decided
# 2026-12-30)
#
# The owner's own MIT-licensed engine, built from the TAUREON Synth Tool V4
# sources: the Qt-free core and its WinMM transport, nothing else of that
# project. It promises no source compatibility between revisions, so it is
# pinned to one commit; moving the pin is a deliberate, committed change.
#
# Windows only: the engine has no transport for another system. Elsewhere, and
# with K5000_ENABLE_MIDI=OFF, the application builds without a MIDI port and
# says so on its SysEx page.
# ---------------------------------------------------------------------------
set(K5000_MIDI_ENGINE_REVISION "d96d252cead0457d18d1b9df17f3cbf16d9b48a0" CACHE STRING
    "Pinned commit of the TAUREON MIDI Engine")
if(WIN32)
    option(K5000_ENABLE_MIDI "Build the real MIDI port (TAUREON MIDI Engine, WinMM)" ON)
else()
    set(K5000_ENABLE_MIDI OFF)
endif()

function(k5000_provide_midi_engine)
    if(NOT K5000_ENABLE_MIDI)
        message(STATUS "MIDI: no port in this build")
        return()
    endif()
    message(STATUS "MIDI: fetching TAUREON MIDI Engine ${K5000_MIDI_ENGINE_REVISION}")
    # Only the engine and its WinMM transport: no product application, no
    # Windows MIDI Services transport (it needs a preview SDK).
    # Plain variables, seen by the engine's option() calls in this scope only:
    # what a caller has in the cache under these names is not overwritten.
    set(TAUREON_BUILD_PRODUCT_APP OFF)
    set(TAUREON_BUILD_WINMM_TRANSPORT ON)
    set(TAUREON_ENABLE_WMS_TRANSPORT OFF)
    # EXCLUDE_FROM_ALL keeps the engine's install rules (libraries, headers,
    # package files) out of this project's install.
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.28 AND NOT K5000_MIDI_ENGINE_LEGACY_FETCH)
        FetchContent_Declare(taureon_midi_engine
            GIT_REPOSITORY https://github.com/sscheidl/TAUREON-Synth-Tool-V4.git
            GIT_TAG        ${K5000_MIDI_ENGINE_REVISION}
            EXCLUDE_FROM_ALL)
        FetchContent_MakeAvailable(taureon_midi_engine)
    else()
        # CMake 3.25 to 3.27 has no EXCLUDE_FROM_ALL for FetchContent: fetch,
        # then add the directory by hand. K5000_MIDI_ENGINE_LEGACY_FETCH=ON
        # takes this way on a newer CMake too, to try it out.
        FetchContent_Declare(taureon_midi_engine
            GIT_REPOSITORY https://github.com/sscheidl/TAUREON-Synth-Tool-V4.git
            GIT_TAG        ${K5000_MIDI_ENGINE_REVISION})
        FetchContent_GetProperties(taureon_midi_engine)
        if(NOT taureon_midi_engine_POPULATED)
            FetchContent_Populate(taureon_midi_engine)
            add_subdirectory("${taureon_midi_engine_SOURCE_DIR}" "${taureon_midi_engine_BINARY_DIR}"
                             EXCLUDE_FROM_ALL)
        endif()
    endif()
    if(NOT TARGET TaureonMidiEngine::WinmmTransport)
        message(FATAL_ERROR
            "The TAUREON MIDI Engine at ${K5000_MIDI_ENGINE_REVISION} did not provide its WinMM "
            "transport. Configure with -DK5000_ENABLE_MIDI=OFF to build without a MIDI port.")
    endif()
endfunction()
