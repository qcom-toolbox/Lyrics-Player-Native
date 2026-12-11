# Skia for every platform, from the JetBrains Skia fork at one commit:
#  - macOS: the prebuilt skia-pack release (Metal), downloaded into third_party/skia.
#  - Windows / Linux: the prebuilt skia-pack release (OpenGL).
#    -DSKIA_VULKAN=ON builds Skia from source with Vulkan instead
#    (cmake/BuildSkia.cmake into third_party/skia-vulkan); it is off because
#    it performed much worse than OpenGL.
# Point SKIA_DIR at an existing build to skip both.
set(SKIA_VERSION "m144-e2e6623374-4")
set(SKIA_COMMIT "e2e66233743d048dc880203b6598fd34d94d9765")

if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64|ARM64")
  set(SKIA_ARCH arm64)
else()
  set(SKIA_ARCH x64)
endif()
if(CMAKE_OSX_ARCHITECTURES MATCHES "x86_64")
  set(SKIA_ARCH x64)
endif()
if(APPLE)
  set(SKIA_OS macos)
elseif(WIN32)
  set(SKIA_OS windows)
else()
  set(SKIA_OS linux)
endif()

if(APPLE)
  set(SKIA_VULKAN OFF)
else()
  option(SKIA_VULKAN "Build Skia from source with Vulkan (slower than OpenGL)" OFF)
endif()

if(SKIA_VULKAN)
  set(SKIA_DIR "${CMAKE_SOURCE_DIR}/third_party/skia-vulkan" CACHE PATH "Skia build (headers + out/)")
else()
  set(SKIA_DIR "${CMAKE_SOURCE_DIR}/third_party/skia" CACHE PATH "Skia build (headers + out/)")
endif()
set(SKIA_LIB_DIR "${SKIA_DIR}/out/Release-${SKIA_OS}-${SKIA_ARCH}")

if(NOT EXISTS "${SKIA_LIB_DIR}")
  if(SKIA_VULKAN)
    message(STATUS "Building Skia with Vulkan from source (takes a while, once)")
    execute_process(
      COMMAND "${CMAKE_COMMAND}" -DSKIA_COMMIT=${SKIA_COMMIT} -DSKIA_OS=${SKIA_OS} -DSKIA_ARCH=${SKIA_ARCH}
              "-DWORK_DIR=${CMAKE_SOURCE_DIR}/third_party/skia-src" "-DOUT_DIR=${SKIA_DIR}"
              -P "${CMAKE_SOURCE_DIR}/cmake/BuildSkia.cmake"
      RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
      message(FATAL_ERROR "Skia build failed")
    endif()
  else()
    set(_zip "Skia-${SKIA_VERSION}-${SKIA_OS}-Release-${SKIA_ARCH}.zip")
    set(_url "https://github.com/JetBrains/skia-pack/releases/download/${SKIA_VERSION}/${_zip}")
    message(STATUS "Downloading ${_url}")
    file(DOWNLOAD "${_url}" "${CMAKE_BINARY_DIR}/${_zip}" SHOW_PROGRESS STATUS _st)
    list(GET _st 0 _code)
    if(NOT _code EQUAL 0)
      message(FATAL_ERROR "Skia download failed: ${_st}")
    endif()
    file(ARCHIVE_EXTRACT INPUT "${CMAKE_BINARY_DIR}/${_zip}" DESTINATION "${SKIA_DIR}")
  endif()
endif()

if(WIN32)
  file(GLOB SKIA_LIBS "${SKIA_LIB_DIR}/*.lib")
else()
  file(GLOB SKIA_LIBS "${SKIA_LIB_DIR}/*.a")
endif()
# Modules this app does not use stay out of the link (HarfBuzz, ICU and the shaper stay in).
list(FILTER SKIA_LIBS EXCLUDE REGEX "skottie|sksg|svg|skparagraph|skresources|jsonreader|dng_sdk|piex|bentleyottmann|expat|skunicode_client|skunicode_libgrapheme|skunicode_bidi")
# ICU's data file, which Skia's Windows ICU loads from next to the .exe.
set(SKIA_ICU_DATA "")
if(EXISTS "${SKIA_LIB_DIR}/icudtl.dat")
  set(SKIA_ICU_DATA "${SKIA_LIB_DIR}/icudtl.dat")
endif()

add_library(skia::skia INTERFACE IMPORTED)
target_include_directories(skia::skia INTERFACE "${SKIA_DIR}")
target_compile_definitions(skia::skia INTERFACE SK_GANESH SK_RELEASE NDEBUG SK_SHAPER_HARFBUZZ_AVAILABLE
                           SK_SHAPER_UNICODE_AVAILABLE SK_UNICODE_ICU_IMPLEMENTATION)
if(APPLE)
  target_compile_definitions(skia::skia INTERFACE SK_METAL)
else()
  target_compile_definitions(skia::skia INTERFACE SK_GL)
endif()
if(SKIA_VULKAN)
  target_compile_definitions(skia::skia INTERFACE SK_VULKAN)
  target_include_directories(skia::skia INTERFACE "${SKIA_DIR}/include/third_party/vulkan")
endif()
if(WIN32)
  target_compile_definitions(skia::skia INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN)
  if(NOT SKIA_VULKAN)
    # The prebuilt Windows Skia includes its Direct3D 12 backend.
    target_compile_definitions(skia::skia INTERFACE SK_DIRECT3D)
    list(APPEND SKIA_LIBS d3d12 dxgi d3dcompiler)
  endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # System libraries go after the group: CMake puts this target's libraries
  # last on the link line, so they can't sit in the app's own list.
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(FONTCONFIG REQUIRED fontconfig)
  # Skia's GL code calls GLX (glXGetProcAddress). libGL.so carries both GL
  # and GLX on every distro; GLVND-only systems have libOpenGL + libGLX.
  find_package(OpenGL REQUIRED)
  if(OPENGL_gl_LIBRARY)
    set(SKIA_GL_LIBS "${OPENGL_gl_LIBRARY}")
  else()
    set(SKIA_GL_LIBS "${OPENGL_opengl_LIBRARY}" "${OPENGL_glx_LIBRARY}")
  endif()
  # The prebuilt arm64 Skia also looks GL functions up through EGL.
  find_library(SKIA_EGL_LIBRARY EGL)
  if(SKIA_EGL_LIBRARY)
    list(APPEND SKIA_GL_LIBS "${SKIA_EGL_LIBRARY}")
  endif()
  target_link_libraries(skia::skia INTERFACE -Wl,--start-group ${SKIA_LIBS} -Wl,--end-group
                        ${FONTCONFIG_LIBRARIES} ${SKIA_GL_LIBS} pthread dl m)
else()
  target_link_libraries(skia::skia INTERFACE ${SKIA_LIBS})
endif()
