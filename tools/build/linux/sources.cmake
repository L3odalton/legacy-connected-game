# NHLLEGACY_LINUX_SOURCES: the sources CMakeLists.txt lists for Windows, minus those with a
# counterpart in shared/app/linux or none at all. Read from there, so a source added for Windows
# is built here too. `cmake -P tools/build/linux/sources.cmake` prints the list.

get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
file(READ "${_root}/CMakeLists.txt" _text)
string(REGEX REPLACE "#[^\n]*" "" _text "${_text}")
string(REGEX MATCHALL "(shared|offline|online|tools)/[A-Za-z0-9_./-]+[.](cpp|cc)" NHLLEGACY_LINUX_SOURCES "${_text}")
list(REMOVE_DUPLICATES NHLLEGACY_LINUX_SOURCES)

# The Direct3D 12 renderer and its experiments (plume, translated shaders).
list(FILTER NHLLEGACY_LINUX_SOURCES EXCLUDE REGEX "^shared/gpu/")
list(REMOVE_ITEM NHLLEGACY_LINUX_SOURCES
    shared/renderer/core/nhl_graphics_system.cpp
    shared/renderer/core/nhl_command_processor.cpp
    tools/replay/src/trace_replay.cpp
    # Developer aids (shared/app/linux/dev_tools.cpp).
    shared/diagnostics/audio_probe.cpp
    shared/diagnostics/cp_prof.cpp
    shared/diagnostics/cpu_sampler.cpp
    shared/diagnostics/dev_watch.cpp
    shared/diagnostics/headless.cpp
    shared/performance/cpu_affinity.cpp
    online/client/diagnostics/score_probe.cpp
    # Options of the Windows build.
    shared/diagnostics/import_trace.gen.cpp
    online/client/netplay/det_log2.cpp
    # Written anew for Linux.
    shared/diagnostics/crash_report.cpp
    shared/diagnostics/hang_watchdog.cpp
    online/client/match/attention.cpp
    online/client/social/voice.cpp
    online/client/social/voice_wasapi.cpp)

if(CMAKE_SCRIPT_MODE_FILE)
    file(GLOB _own RELATIVE "${_root}" "${_root}/shared/app/linux/*.cpp")
else()
    file(GLOB _own RELATIVE "${_root}" CONFIGURE_DEPENDS "${_root}/shared/app/linux/*.cpp")
endif()
list(APPEND NHLLEGACY_LINUX_SOURCES ${_own})

if(CMAKE_SCRIPT_MODE_FILE)
    foreach(_source IN LISTS NHLLEGACY_LINUX_SOURCES)
        if(NOT EXISTS "${_root}/${_source}")
            message(FATAL_ERROR "No such file: ${_source}")
        endif()
        message("${_source}")
    endforeach()
endif()
