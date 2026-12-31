cmake_minimum_required(VERSION 3.21)
project(ReelCraft VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# Folder holding include/ and lib/ of a shared FFmpeg build (see build.ps1).
set(FFMPEG_ROOT "" CACHE PATH "FFmpeg SDK folder")
if(NOT EXISTS "${FFMPEG_ROOT}/include/libavcodec/avcodec.h")
    message(FATAL_ERROR "FFMPEG_ROOT must point at an FFmpeg SDK (include/ + lib/). Got: '${FFMPEG_ROOT}'")
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Svg Test)

# ---- everything except main(): shared by the app and the tests
add_library(rccore STATIC
    src/core/Model.h        src/core/Model.cpp
    src/core/Edit.h         src/core/Edit.cpp
    src/core/Document.h     src/core/Document.cpp
    src/core/Srt.h          src/core/Srt.cpp
    src/engine/FF.h
    src/engine/MediaProbe.h src/engine/MediaProbe.cpp
    src/engine/VideoReader.h src/engine/VideoReader.cpp
    src/engine/AudioReader.h src/engine/AudioReader.cpp
    src/engine/AudioMixer.h src/engine/AudioMixer.cpp
    src/engine/AudioDevice.h src/engine/AudioDevice.cpp
    src/engine/Catalog.h    src/engine/Catalog.cpp
    src/engine/TextRenderer.h src/engine/TextRenderer.cpp
    src/engine/Compositor.h src/engine/Compositor.cpp
    src/engine/Player.h     src/engine/Player.cpp
    src/engine/Exporter.h   src/engine/Exporter.cpp
    src/engine/Thumbs.h     src/engine/Thumbs.cpp
    src/engine/Sfx.h        src/engine/Sfx.cpp
    src/ui/Theme.h          src/ui/Theme.cpp
    src/ui/LibraryPanel.h   src/ui/LibraryPanel.cpp
    src/ui/PreviewPanel.h   src/ui/PreviewPanel.cpp
    src/ui/Inspector.h      src/ui/Inspector.cpp
    src/ui/Timeline.h       src/ui/Timeline.cpp
    src/ui/Dialogs.h        src/ui/Dialogs.cpp
    src/ui/MainWindow.h     src/ui/MainWindow.cpp
)
target_include_directories(rccore PUBLIC src SYSTEM PUBLIC "${FFMPEG_ROOT}/include")
target_link_directories(rccore PUBLIC "${FFMPEG_ROOT}/lib")
target_link_libraries(rccore PUBLIC
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Svg
    avformat avcodec avfilter avutil swresample swscale
    ole32 uuid winmm dwmapi)
target_compile_definitions(rccore PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN RC_VERSION="${PROJECT_VERSION}")
target_compile_options(rccore PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
target_precompile_headers(rccore PRIVATE src/pch.h)
qt_add_resources(rccore "ui" PREFIX "/ui" BASE assets FILES assets/check.svg assets/chevron.svg)

# ---- the app. windres can't cope with spaces in include paths, so the icon resource is
# compiled by hand from a copy in the build folder.
configure_file(assets/app.ico ${CMAKE_CURRENT_BINARY_DIR}/app.ico COPYONLY)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc "IDI_ICON1 ICON \"app.ico\"\n")
get_filename_component(MINGW_BIN ${CMAKE_CXX_COMPILER} DIRECTORY)
find_program(WINDRES windres HINTS ${MINGW_BIN} REQUIRED)
set(ICON_OBJ ${CMAKE_CURRENT_BINARY_DIR}/app_icon.o)
add_custom_command(OUTPUT ${ICON_OBJ}
    COMMAND ${WINDRES} -O coff -i app_icon.rc -o app_icon.o
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/app.ico ${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc)
set_source_files_properties(${ICON_OBJ} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)

add_executable(ReelCraft WIN32 src/main.cpp ${ICON_OBJ})
target_link_libraries(ReelCraft PRIVATE rccore)

# ---- tests: separate programs so they can run side by side
foreach(t model media render export ui)
    add_executable(test_${t} tests/test_${t}.cpp tests/testutil.h)
    target_link_libraries(test_${t} PRIVATE rccore Qt6::Test)
endforeach()
add_executable(bench tests/bench.cpp tests/testutil.h)
target_link_libraries(bench PRIVATE rccore Qt6::Test)
