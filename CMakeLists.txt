cmake_minimum_required(VERSION 3.24)
project(Framewatch LANGUAGES CXX)
include(GNUInstallDirs)   # after project(): it needs the compiler and architecture to pick install paths

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Multimedia MultimediaWidgets)

qt_standard_project_setup()
qt_add_executable(Framewatch
    src/main.cpp
    src/clips/clip_browser.cpp
    src/clips/clip_browser.h
    src/clips/clip_repair.cpp
    src/clips/clip_repair.h
    src/clips/clip_status.cpp
    src/clips/clip_status.h
    src/clips/decode_errors.cpp
    src/clips/decode_errors.h
    src/clips/video_info.cpp
    src/clips/video_info.h
)
target_include_directories(Framewatch PRIVATE
    src
)
target_link_libraries(Framewatch PRIVATE
    Qt6::Widgets
    Qt6::Multimedia
    Qt6::MultimediaWidgets
)

# Qt supplies the playback libraries. Repair runs a separate, local FFmpeg process.
include(FetchContent)
FetchContent_Declare(framewatch_ffmpeg
    URL https://github.com/GyanD/codexffmpeg/releases/download/9.1/ffmpeg-9.1-essentials_build.7z
    URL_HASH SHA256=835b9a733445ba7a56a37a26cf7bde84e2f3ce7da2a8ec984276bb2abb1b922c
    TLS_VERIFY ON
)
FetchContent_MakeAvailable(framewatch_ffmpeg)
set(ffmpeg_exe "${framewatch_ffmpeg_SOURCE_DIR}/bin/ffmpeg.exe")
add_custom_command(TARGET Framewatch POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ffmpeg_exe}" "$<TARGET_FILE_DIR:Framewatch>/ffmpeg.exe"
    VERBATIM
)

option(FRAMEWATCH_BUILD_TESTS "Build the clip repair tests" OFF)
if(FRAMEWATCH_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(ClipRepairTest tests/clip_repair_test.cpp src/clips/clip_repair.cpp)
    target_include_directories(ClipRepairTest PRIVATE src)
    target_link_libraries(ClipRepairTest PRIVATE Qt6::Test)
    add_dependencies(ClipRepairTest Framewatch)  # puts ffmpeg.exe next to the test
    add_test(NAME ClipRepair COMMAND ClipRepairTest)
    set_tests_properties(ClipRepair PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endif()

# ---- Packaging: `cmake --install` builds a folder you can zip and share ----

# Release builds open as a normal window app, without a black console window behind it.
# Debug builds keep the console so FFmpeg's red error lines still show while you work.
if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    set_target_properties(Framewatch PROPERTIES WIN32_EXECUTABLE ON)
endif()

install(TARGETS Framewatch RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(PROGRAMS "${ffmpeg_exe}" DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES "${framewatch_ffmpeg_SOURCE_DIR}/LICENSE" "${framewatch_ffmpeg_SOURCE_DIR}/README.txt"
        DESTINATION licenses/ffmpeg)

# Runs windeployqt: copies the Qt DLLs, plugins and Qt's FFmpeg DLLs next to the exe
qt_generate_deploy_app_script(
    TARGET Framewatch
    OUTPUT_SCRIPT deploy_script
    NO_TRANSLATIONS
    NO_UNSUPPORTED_PLATFORM_ERROR
    # Skip vc_redist.x64.exe; the runtime DLLs are copied directly below
    DEPLOY_TOOL_OPTIONS --no-compiler-runtime
)
install(SCRIPT ${deploy_script})

# Copies the Microsoft C++ runtime DLLs, so people don't need the VC++ Redistributable
set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION ${CMAKE_INSTALL_BINDIR})
include(InstallRequiredSystemLibraries)
