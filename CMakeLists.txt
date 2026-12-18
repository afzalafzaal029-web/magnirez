cmake_minimum_required(VERSION 3.20)

project(video_upscaler VERSION 1.1.0 LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Paths (defaults match the requested layout, all overridable on the command line)
# ---------------------------------------------------------------------------
set(PROJECT_ROOT "D:/RESOLUTION_CONVERTER" CACHE PATH "Project root directory")
set(FFMPEG_ROOT "${PROJECT_ROOT}/tools/ffmpeg" CACHE PATH "FFmpeg dev package root")
set(SEVENZIP_EXE "${PROJECT_ROOT}/tools/7zip/7z.exe" CACHE FILEPATH "7-Zip executable")
set(OUTPUT_DIR "${PROJECT_ROOT}/exe" CACHE PATH "Runtime output directory")
set(RELEASE_DIR "${PROJECT_ROOT}/release" CACHE PATH "Release archive directory")

option(VIDEO_UPSCALER_ENABLE_PACKAGING "Create the 7-Zip release archive after each build" ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${OUTPUT_DIR}")
foreach(_cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${_cfg} "${OUTPUT_DIR}")
endforeach()

# ---------------------------------------------------------------------------
# FFmpeg auto-detection
#
# Accepts both layouts:
#   tools/ffmpeg/include/libavcodec/avcodec.h
#   tools/ffmpeg/ffmpeg-<version>/include/libavcodec/avcodec.h
# and equivalent lib/ + bin/ directories.
# ---------------------------------------------------------------------------
set(_ffmpeg_prefixes)
if(EXISTS "${FFMPEG_ROOT}/include/libavcodec/avcodec.h")
    list(APPEND _ffmpeg_prefixes "${FFMPEG_ROOT}")
endif()
file(GLOB _ffmpeg_children LIST_DIRECTORIES true "${FFMPEG_ROOT}/*")
foreach(_child IN LISTS _ffmpeg_children)
    if(IS_DIRECTORY "${_child}" AND EXISTS "${_child}/include/libavcodec/avcodec.h")
        list(APPEND _ffmpeg_prefixes "${_child}")
    endif()
endforeach()
list(REMOVE_DUPLICATES _ffmpeg_prefixes)
list(LENGTH _ffmpeg_prefixes _ffmpeg_prefix_count)

if(_ffmpeg_prefix_count EQUAL 0)
    message(FATAL_ERROR
        "FFmpeg development package was not found.\n"
        "Looked for include/libavcodec/avcodec.h in:\n"
        "  ${FFMPEG_ROOT}\n"
        "  ${FFMPEG_ROOT}/*\n"
        "Download a MinGW-w64 shared GPL build (for example BtbN's\n"
        "ffmpeg-n8.1-latest-win64-gpl-shared) and extract it into\n"
        "  ${FFMPEG_ROOT}\n"
        "The directory must contain include/, lib/ and bin/.")
endif()

list(GET _ffmpeg_prefixes 0 FFMPEG_PREFIX)
message(STATUS "FFmpeg prefix: ${FFMPEG_PREFIX}")

if(NOT FFMPEG_INCLUDE_DIR)
    set(FFMPEG_INCLUDE_DIR "${FFMPEG_PREFIX}/include" CACHE PATH "FFmpeg include directory")
endif()

if(NOT FFMPEG_LIB_DIR)
    foreach(_candidate IN ITEMS "${FFMPEG_PREFIX}/lib" "${FFMPEG_PREFIX}/lib64")
        if(EXISTS "${_candidate}/libavcodec.dll.a"
           OR EXISTS "${_candidate}/avcodec.dll.a"
           OR EXISTS "${_candidate}/libavcodec.a"
           OR EXISTS "${_candidate}/avcodec.lib"
           OR EXISTS "${_candidate}/libavcodec.lib")
            set(FFMPEG_LIB_DIR "${_candidate}" CACHE PATH "FFmpeg library directory" FORCE)
            break()
        endif()
    endforeach()
endif()

if(NOT FFMPEG_BIN_DIR)
    set(FFMPEG_BIN_DIR "${FFMPEG_PREFIX}/bin" CACHE PATH "FFmpeg runtime DLL directory")
endif()

if(NOT EXISTS "${FFMPEG_INCLUDE_DIR}/libavcodec/avcodec.h")
    message(FATAL_ERROR "FFmpeg headers not found in '${FFMPEG_INCLUDE_DIR}'.")
endif()
if(NOT EXISTS "${FFMPEG_LIB_DIR}")
    message(FATAL_ERROR "FFmpeg library directory not found. Set FFMPEG_LIB_DIR explicitly.")
endif()
if(NOT EXISTS "${FFMPEG_BIN_DIR}")
    message(FATAL_ERROR "FFmpeg runtime DLL directory not found. Set FFMPEG_BIN_DIR explicitly.")
endif()

# Prefer MinGW import libraries (.dll.a) over MSVC .lib files.
function(find_ffmpeg_import_library _name _out_var)
    set(_candidates
        "${FFMPEG_LIB_DIR}/lib${_name}.dll.a"
        "${FFMPEG_LIB_DIR}/${_name}.dll.a"
        "${FFMPEG_LIB_DIR}/lib${_name}.a"
        "${FFMPEG_LIB_DIR}/${_name}.a"
        "${FFMPEG_LIB_DIR}/lib${_name}.lib"
        "${FFMPEG_LIB_DIR}/${_name}.lib"
    )
    foreach(_candidate IN LISTS _candidates)
        if(EXISTS "${_candidate}")
            set(${_out_var} "${_candidate}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    message(FATAL_ERROR "FFmpeg import library for '${_name}' not found in '${FFMPEG_LIB_DIR}'.")
endfunction()

find_ffmpeg_import_library(avformat   FFMPEG_AVFORMAT_LIBRARY)
find_ffmpeg_import_library(avcodec    FFMPEG_AVCODEC_LIBRARY)
find_ffmpeg_import_library(swresample FFMPEG_SWRESAMPLE_LIBRARY)
find_ffmpeg_import_library(swscale    FFMPEG_SWSCALE_LIBRARY)
find_ffmpeg_import_library(avutil     FFMPEG_AVUTIL_LIBRARY)

file(GLOB FFMPEG_RUNTIME_DLLS "${FFMPEG_BIN_DIR}/*.dll")
list(LENGTH FFMPEG_RUNTIME_DLLS _ffmpeg_dll_count)
if(_ffmpeg_dll_count EQUAL 0)
    message(FATAL_ERROR "No FFmpeg runtime DLLs found in '${FFMPEG_BIN_DIR}'.")
endif()

message(STATUS "FFmpeg headers: ${FFMPEG_INCLUDE_DIR}")
message(STATUS "FFmpeg libraries: ${FFMPEG_LIB_DIR}")
message(STATUS "FFmpeg runtime DLLs: ${_ffmpeg_dll_count} file(s) in ${FFMPEG_BIN_DIR}")

# ---------------------------------------------------------------------------
# Executable
# ---------------------------------------------------------------------------
set(VIDEO_UPSCALER_SOURCES
    src/main.cpp
    src/cli.cpp
    src/common.cpp
    src/resolution.cpp
    src/encoder.cpp
    src/muxer.cpp
    src/input_media.cpp
    src/video_pipeline.cpp
    src/audio_pipeline.cpp
    src/progress.cpp
    src/pipeline.cpp
)

add_executable(video_upscaler ${VIDEO_UPSCALER_SOURCES})

target_include_directories(video_upscaler PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${FFMPEG_INCLUDE_DIR}"
)

target_compile_definitions(video_upscaler PRIVATE
    VIDEO_UPSCALER_VERSION="${PROJECT_VERSION}"
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    __STDC_CONSTANT_MACROS
    __STDC_FORMAT_MACROS
)

target_compile_options(video_upscaler PRIVATE
    $<$<CXX_COMPILER_ID:GNU>:-Wall;-Wextra;-Wpedantic;-Wshadow;-Wnon-virtual-dtor>
)

# Link the MinGW runtime statically so the release only needs FFmpeg DLLs.
target_link_options(video_upscaler PRIVATE
    $<$<CXX_COMPILER_ID:GNU>:-static-libgcc;-static-libstdc++;-static>
)

target_link_libraries(video_upscaler PRIVATE
    "${FFMPEG_AVFORMAT_LIBRARY}"
    "${FFMPEG_AVCODEC_LIBRARY}"
    "${FFMPEG_SWRESAMPLE_LIBRARY}"
    "${FFMPEG_SWSCALE_LIBRARY}"
    "${FFMPEG_AVUTIL_LIBRARY}"
)

if(WIN32)
    target_link_libraries(video_upscaler PRIVATE shell32)
endif()

set_target_properties(video_upscaler PROPERTIES
    OUTPUT_NAME "video_upscaler"
    RUNTIME_OUTPUT_DIRECTORY "${OUTPUT_DIR}"
)

# ---------------------------------------------------------------------------
# Post-build: copy FFmpeg runtime DLLs next to the executable
# ---------------------------------------------------------------------------
set(_copy_dll_commands)
foreach(_dll IN LISTS FFMPEG_RUNTIME_DLLS)
    list(APPEND _copy_dll_commands
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:video_upscaler>"
    )
endforeach()

add_custom_command(TARGET video_upscaler POST_BUILD
    ${_copy_dll_commands}
    COMMENT "Copying FFmpeg runtime DLLs to ${OUTPUT_DIR}"
    VERBATIM
)

# ---------------------------------------------------------------------------
# Post-build: create the 7-Zip release archive
# ---------------------------------------------------------------------------
if(VIDEO_UPSCALER_ENABLE_PACKAGING)
    if(NOT EXISTS "${SEVENZIP_EXE}")
        message(FATAL_ERROR
            "7-Zip was not found at '${SEVENZIP_EXE}'.\n"
            "Place 7z.exe (and 7z.dll) there, or configure with\n"
            "  -DVIDEO_UPSCALER_ENABLE_PACKAGING=OFF")
    endif()

    set(RELEASE_ARCHIVE "${RELEASE_DIR}/video_upscaler_win64.7z")

    add_custom_command(TARGET video_upscaler POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${RELEASE_DIR}"
        COMMAND "${CMAKE_COMMAND}" -E rm -f "${RELEASE_ARCHIVE}"
        COMMAND "${SEVENZIP_EXE}" a -t7z -mx=9 -y "${RELEASE_ARCHIVE}"
                "video_upscaler.exe" "*.dll"
        WORKING_DIRECTORY "${OUTPUT_DIR}"
        COMMENT "Creating ${RELEASE_ARCHIVE}"
        VERBATIM
    )
endif()

message(STATUS "Executable output: ${OUTPUT_DIR}/video_upscaler.exe")
if(VIDEO_UPSCALER_ENABLE_PACKAGING)
    message(STATUS "Release archive: ${RELEASE_DIR}/video_upscaler_win64.7z")
endif()
