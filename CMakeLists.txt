cmake_minimum_required(VERSION 3.16)
project(Recordilla C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
add_compile_options(-Wall -Wextra -Wno-unused-parameter)

if(CMAKE_SYSTEM_NAME MATCHES "Retro")
    set(AURA_MACOS9 ON)
    set(AURA_UA_KIND 0)
else()
    set(AURA_MACOS9 OFF)
    set(AURA_UA_KIND 2)
endif()

file(GLOB AURA_ENGINE_SOURCES CONFIGURE_DEPENDS
    src/core/*.c
    src/url/*.c
    src/codec/*.c
    src/net/*.c)
add_library(aura_engine STATIC ${AURA_ENGINE_SOURCES})
target_include_directories(aura_engine PUBLIC src)
target_compile_definitions(aura_engine PUBLIC AU_UA_KIND=${AURA_UA_KIND})
set_property(SOURCE ${AURA_ENGINE_SOURCES} APPEND PROPERTY COMPILE_DEFINITIONS AU_HEAP_ZONE=1)

include(third_party/mbedtls.cmake)
include(third_party/faad2.cmake)
include(third_party/h264bsd.cmake)

set(REC_MEDIA_SOURCES
    src/media/mp4_demux.c
    src/media/stream_buf.c
    src/media/vid_dec.c
    src/media/vid_blit.c
    src/media/aud_dec.c
    src/media/aud_mac.c
)

if(AURA_MACOS9)
    file(STRINGS ${CMAKE_SOURCE_DIR}/src/app/version.h rec_ver_line REGEX "^#define RECORDILLA_VERSION ")
    string(REGEX REPLACE "^#define RECORDILLA_VERSION \"([^\"]*)\".*$" "\\1" REC_VERSION "${rec_ver_line}")
    if(NOT REC_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$")
        message(FATAL_ERROR "RECORDILLA_VERSION \"${REC_VERSION}\" is not MAJOR.MINOR.FIX")
    endif()
    set(REC_VERS_MAJOR ${CMAKE_MATCH_1})
    set(rec_minor ${CMAKE_MATCH_2})
    set(rec_fix ${CMAKE_MATCH_3})
    if(rec_minor GREATER 9)
        set(rec_minor 9)
        set(rec_fix 9)
    elseif(rec_fix GREATER 9)
        set(rec_fix 9)
    endif()
    set(REC_VERS_MINOR ${rec_minor}${rec_fix})
    if(REC_VERS_MAJOR LESS 10)
        set(REC_VERS_MAJOR 0${REC_VERS_MAJOR})
    endif()
    if(REC_VERSION MATCHES "^0\\.")
        set(REC_VERS_STAGE development)
    else()
        set(REC_VERS_STAGE release)
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/app/version.h)
    configure_file(src/app/recordilla_vers.r.in ${CMAKE_CURRENT_BINARY_DIR}/recordilla_vers.r @ONLY)

    add_library(rec_fastmem OBJECT src/platform/macos9/fastmem.c)
    target_compile_options(rec_fastmem PRIVATE -O2 -fno-builtin -fno-tree-loop-distribute-patterns)

    add_application(Recordilla
        ${REC_MEDIA_SOURCES}
        src/app/main.c
        src/app/player.c
        src/app/prefs.c
        src/app/yt_innertube.c
        src/app/updater_parse.c
        src/app/updater_mac.c
        src/platform/macos9/net_ot.c
        src/platform/macos9/entropy.c
        src/platform/macos9/clock_mac.c
        src/app/recordilla.r
        ${CMAKE_CURRENT_BINARY_DIR}/recordilla_vers.r
        CREATOR RCDL)
    target_sources(Recordilla PRIVATE $<TARGET_OBJECTS:rec_fastmem>)
    target_include_directories(Recordilla PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_compile_options(Recordilla PRIVATE -O2)
    target_compile_definitions(Recordilla PRIVATE AU_HEAP_ZONE=1 RECORDILLA_MACOS9=1)
    set_source_files_properties(${CMAKE_SOURCE_DIR}/src/app/main.c PROPERTIES
        OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/assets/aura-roots.bin)
    target_link_libraries(Recordilla aura_engine rec_faad2 rec_h264bsd AppearanceLib OpenTransportLib OpenTptInternetLib m)
else()
    add_executable(test_recordilla
        tests/test_recordilla.c
        ${REC_MEDIA_SOURCES}
        src/app/yt_innertube.c
        src/app/updater_parse.c)
    target_include_directories(test_recordilla PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(test_recordilla aura_engine rec_faad2 rec_h264bsd m)
endif()
