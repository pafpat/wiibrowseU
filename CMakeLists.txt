cmake_minimum_required(VERSION 3.13)
project(wwwiiu CXX C)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL REQUIRED SDL2_ttf SDL2_image sdl2)
pkg_check_modules(CURL REQUIRED libcurl)

set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
set(LITEHTML_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(LITEHTML_ENABLE_LINT OFF CACHE BOOL "" FORCE)

# les messages d'erreur gardent le chemin des sources : sans le nom du compte du PC
execute_process(COMMAND cygpath -m ${CMAKE_SOURCE_DIR} OUTPUT_VARIABLE NATIVE OUTPUT_STRIP_TRAILING_WHITESPACE)
add_compile_options(-ffile-prefix-map=${CMAKE_SOURCE_DIR}=. -ffile-prefix-map=${NATIVE}=.)

include(FetchContent)
FetchContent_Declare(litehtml URL https://github.com/litehtml/litehtml/archive/13a32c7e366eb5cabf024e831be34b4047003777.tar.gz)
FetchContent_MakeAvailable(litehtml)

# Patch anti-TLS (.tbss) sur litehtml pour eviter fixRelocations failed sur Wii U / RPX
if(DEFINED litehtml_SOURCE_DIR AND EXISTS "${litehtml_SOURCE_DIR}")
    file(GLOB_RECURSE LITEHTML_SOURCES
        "${litehtml_SOURCE_DIR}/*.cpp"
        "${litehtml_SOURCE_DIR}/*.h"
        "${litehtml_SOURCE_DIR}/*.hpp"
    )
    set(LITEHTML_PATCHED FALSE)
    foreach(src_file IN LISTS LITEHTML_SOURCES)
        file(READ "${src_file}" src_content)
        if(src_content MATCHES "thread_local")
            string(REGEX REPLACE "thread_local[ \t]+" "" src_content "${src_content}")
            file(WRITE "${src_file}" "${src_content}")
            set(LITEHTML_PATCHED TRUE)
        endif()
    endforeach()
    if(LITEHTML_PATCHED)
        message(STATUS "wwwiiu: supprime thread_local dans litehtml pour compatibilite RPX")
    endif()
endif()

include(${CMAKE_SOURCE_DIR}/restyle.cmake)

# QuickJS : on ne compile que le moteur, pas ses outils
FetchContent_Declare(quickjs URL https://github.com/quickjs-ng/quickjs/archive/refs/tags/v0.19.0.tar.gz SOURCE_SUBDIR aucun)
FetchContent_MakeAvailable(quickjs)
add_library(qjs STATIC ${quickjs_SOURCE_DIR}/dtoa.c ${quickjs_SOURCE_DIR}/libregexp.c
    ${quickjs_SOURCE_DIR}/libunicode.c ${quickjs_SOURCE_DIR}/quickjs.c)
target_compile_definitions(qjs PRIVATE _GNU_SOURCE __STDC_NO_ATOMICS__=1)
target_include_directories(qjs PUBLIC ${quickjs_SOURCE_DIR})

# FFmpeg (LGPL 2.1), reduit aux decodeurs audio AAC, MP3, Opus et Vorbis : construit par ffmpeg/build-ffmpeg.sh
set(FFMPEG ${CMAKE_SOURCE_DIR}/ffmpeg/out)
add_executable(wwwiiu main.cpp qrcodegen/qrcodegen.cpp)
target_include_directories(wwwiiu PRIVATE ${SDL_INCLUDE_DIRS} ${CURL_INCLUDE_DIRS} ${FFMPEG}/include)
target_link_libraries(wwwiiu qjs litehtml ${SDL_STATIC_LIBRARIES} ${CURL_STATIC_LIBRARIES} brotlidec brotlicommon
    ${FFMPEG}/lib/libavcodec.a ${FFMPEG}/lib/libswresample.a ${FFMPEG}/lib/libavutil.a m)

wut_create_rpx(wwwiiu)
wut_create_wuhb(wwwiiu
    CONTENT "${CMAKE_SOURCE_DIR}/content"
    ICON "${CMAKE_SOURCE_DIR}/icon.png"
    NAME "wwwiiu"
    SHORTNAME "wwwiiu"
    AUTHOR "Homebrew")