cmake_minimum_required(VERSION 3.24)
project(PearLyrics VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(APPLE)
  enable_language(OBJCXX)
  set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "")
endif()
if(MSVC)
  # Skia's prebuilt Windows libraries use the static C runtime.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

include(FetchContent)
include(cmake/Skia.cmake)

# --- SDL3: window, input, GL/Metal surface, dialogs (static, no runtime dependency) ---
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_AUDIO OFF CACHE BOOL "" FORCE)      # audio goes through miniaudio
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
set(SDL_JOYSTICK OFF CACHE BOOL "" FORCE)
set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
set(SDL_GPU OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
  GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
  GIT_TAG release-3.2.28
  GIT_SHALLOW TRUE)

# --- miniaudio: capture, loopback (Windows) and device lists ---
FetchContent_Declare(miniaudio
  GIT_REPOSITORY https://github.com/mackron/miniaudio.git
  GIT_TAG 0.11.26
  GIT_SHALLOW TRUE
  SOURCE_SUBDIR header-only-no-cmake)

# --- nlohmann/json ---
FetchContent_Declare(json
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz)

FetchContent_MakeAvailable(SDL3 json miniaudio)

find_package(CURL REQUIRED)

file(GLOB SOURCES CONFIGURE_DEPENDS src/*.cpp)
if(APPLE)
  file(GLOB MAC_SOURCES CONFIGURE_DEPENDS src/*.mm)
  list(APPEND SOURCES ${MAC_SOURCES})
  list(FILTER SOURCES EXCLUDE REGEX "platform_other\\.cpp$")
endif()

set(APP_ICON resources/icon.icns)
if(APPLE)
  add_executable(PearLyrics MACOSX_BUNDLE ${SOURCES} ${APP_ICON})
  set_source_files_properties(${APP_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  set_target_properties(PearLyrics PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/resources/Info.plist.in
    MACOSX_BUNDLE_GUI_IDENTIFIER io.github.qcomtoolbox.PearLyricsNative
    MACOSX_BUNDLE_BUNDLE_NAME PearLyrics
    MACOSX_BUNDLE_ICON_FILE icon.icns
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION})
elseif(WIN32)
  configure_file(resources/app.rc.in ${CMAKE_BINARY_DIR}/app.rc @ONLY)
  # CMake hands the .manifest to the MSVC linker, which merges it with its own.
  add_executable(PearLyrics WIN32 ${SOURCES} ${CMAKE_BINARY_DIR}/app.rc resources/PearLyrics.manifest)
else()
  add_executable(PearLyrics ${SOURCES})
endif()

target_include_directories(PearLyrics PRIVATE src ${miniaudio_SOURCE_DIR})
target_link_libraries(PearLyrics PRIVATE SDL3::SDL3-static nlohmann_json::nlohmann_json CURL::libcurl skia::skia)
target_compile_definitions(PearLyrics PRIVATE APP_VERSION="${PROJECT_VERSION}")

if(APPLE)
  target_compile_options(PearLyrics PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
  target_link_libraries(PearLyrics PRIVATE
    "-framework Cocoa" "-framework Metal" "-framework QuartzCore"
    "-framework CoreAudio" "-framework AudioToolbox" "-framework CoreFoundation"
    "-framework CoreText" "-framework CoreGraphics" "-framework CoreServices")
  # Ad-hoc sign so macOS keeps the microphone / system-audio permission
  # attached to the bundle between builds.
  add_custom_command(TARGET PearLyrics POST_BUILD
    COMMAND codesign --force --deep --sign - --entitlements ${CMAKE_SOURCE_DIR}/resources/entitlements.plist $<TARGET_BUNDLE_DIR:PearLyrics>
    VERBATIM)
elseif(WIN32)
  target_link_libraries(PearLyrics PRIVATE opengl32 ole32 user32 gdi32 dwrite)
  if(SKIA_ICU_DATA)
    add_custom_command(TARGET PearLyrics POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SKIA_ICU_DATA}" $<TARGET_FILE_DIR:PearLyrics>
      VERBATIM)
  endif()
else()
  find_package(OpenGL REQUIRED)
  # fontconfig comes in through skia::skia (cmake/Skia.cmake); FreeType is
  # Skia's own copy.
  target_link_libraries(PearLyrics PRIVATE OpenGL::GL)
  install(TARGETS PearLyrics DESTINATION bin)
  if(SKIA_ICU_DATA)
    install(FILES "${SKIA_ICU_DATA}" DESTINATION bin)
  endif()
  install(FILES resources/pearlyrics.desktop DESTINATION share/applications)
  install(FILES resources/icon.png DESTINATION share/icons/hicolor/512x512/apps RENAME pearlyrics.png)
endif()
