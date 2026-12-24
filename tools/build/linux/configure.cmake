# The native Linux build (x86-64, Vulkan). Included by CMakeLists.txt in place of its own rules,
# as tools/build/macos/configure.cmake is on a Mac. Build with tools/build/linux/build.sh.
#
# The game's sources are the Windows ones: shared/app/linux/compat has headers with the names of
# the Windows ones (windows.h, winhttp.h ...) for the calls they make, and shared/app/linux has
# what is behind them.
if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    message(FATAL_ERROR "Only x86-64 is supported")
endif()

enable_language(ASM)
include(generated/rexglue.cmake)
if(NOT REXGLUE_ENTRYPOINT_GENERATED_SOURCES)
    message(FATAL_ERROR "generated/default is missing: run the codegen first (see README.md)")
endif()
include(tools/build/linux/sources.cmake)
include(tools/build/linux/resources.cmake)

add_executable(nhllegacy ${NHLLEGACY_LINUX_SOURCES})
rexglue_setup_target(nhllegacy)
target_compile_definitions(nhllegacy PRIVATE NHL_HAVE_VULKAN_BACKEND=1)
nhllegacy_linux_resources(nhllegacy)

# Our sources only, not the generated code: every one starts with windows.h, which on Windows the
# SDK's headers bring along.
set_property(SOURCE ${NHLLEGACY_LINUX_SOURCES} APPEND PROPERTY COMPILE_OPTIONS
    "-I${CMAKE_SOURCE_DIR}/shared/app/linux/compat" -include windows.h -gline-tables-only)
set_property(SOURCE shared/gameplay/hybrid_icing.cpp APPEND PROPERTY COMPILE_OPTIONS -ffp-contract=off)

# vlogefp's log2f from our own code, the same on every system: the C library's differs from
# Windows', and online play needs the same bits on both sides. The Windows build has the same
# option, off by default; the two can play each other only with it on in both.
option(NHLLEGACY_DET_LOG2 "Route vlogefp's log2f to the deterministic online/client/netplay/det_log2.cpp" ON)
if(NHLLEGACY_DET_LOG2)
    target_sources(nhllegacy PRIVATE online/client/netplay/det_log2.cpp)
    target_compile_definitions(nhllegacy PRIVATE NHL_DET_LOG2=1)
    set_property(SOURCE ${REXGLUE_ENTRYPOINT_GENERATED_SOURCES} APPEND PROPERTY
        COMPILE_OPTIONS -include "${CMAKE_SOURCE_DIR}/online/client/netplay/det_log2.h")
endif()

# Headers of the SDK's source tree that its package leaves out.
set(_thirdparty "${CMAKE_SOURCE_DIR}/third_party/rexglue-sdk/thirdparty")
if(NOT EXISTS "${_thirdparty}/glslang/SPIRV/SpvBuilder.h")
    message(FATAL_ERROR "No SDK source in third_party/rexglue-sdk: run tools/build/setup_sdk.sh")
endif()
target_include_directories(nhllegacy SYSTEM PRIVATE
    "${_thirdparty}/glslang" "${_thirdparty}/spirv-headers/include" "${_thirdparty}/renderdoc")
set_property(SOURCE shared/frontend/favorite_schedule.cpp online/client/profile/name_tags.cpp
    online/client/profile/account.cpp online/client/social/discord_presence.cpp
    APPEND PROPERTY INCLUDE_DIRECTORIES "${_thirdparty}/tomlplusplus/vendor")
set_property(SOURCE shared/media/vp6_bridge.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${_thirdparty}/FFmpeg")
set_property(SOURCE shared/app/linux/wincodec.cpp APPEND PROPERTY INCLUDE_DIRECTORIES
    "${_thirdparty}/tracy/profiler/src")  # stb_image.h
set_property(SOURCE shared/app/linux/caption.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${_thirdparty}/imgui")

find_package(PkgConfig REQUIRED)
pkg_check_modules(NHL_XCB REQUIRED IMPORTED_TARGET xcb)
pkg_check_modules(NHL_GTK REQUIRED IMPORTED_TARGET gtk+-3.0)
find_package(CURL REQUIRED)
find_package(Threads REQUIRED)
target_link_libraries(nhllegacy PRIVATE PkgConfig::NHL_XCB PkgConfig::NHL_GTK CURL::libcurl Threads::Threads
    Snappy::snappy ${CMAKE_DL_LIBS})
if(TARGET rex::libavcodec)
    target_link_libraries(nhllegacy PRIVATE rex::libavcodec rex::libavutil)
else()  # SDK built from its source tree (REXSDK_DIR)
    target_link_libraries(nhllegacy PRIVATE libavcodec libavutil)
endif()

# The runtime next to the game, where its rpath ($ORIGIN) looks.
add_custom_command(TARGET nhllegacy POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different $<TARGET_FILE:rex::runtime> $<TARGET_FILE_DIR:nhllegacy>
    VERBATIM)
