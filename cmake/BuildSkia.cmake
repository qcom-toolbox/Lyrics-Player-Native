# Builds Skia from source with Vulkan (and OpenGL) for Windows and Linux, then
# copies just the headers and static libraries the app needs into OUT_DIR.
#
#   cmake -DSKIA_COMMIT=<sha> -DSKIA_OS=windows|linux -DSKIA_ARCH=x64|arm64 \
#         -DWORK_DIR=<checkout dir> -DOUT_DIR=<install dir> -P cmake/BuildSkia.cmake
#
# Skia's own tools (git-sync-deps, gn) need git and Python 3 on the build
# machine; nothing of that ends up in the app. Uses the JetBrains Skia fork at
# the same commit as the prebuilt macOS Skia, so the API is identical on every OS.
cmake_minimum_required(VERSION 3.24)

foreach(v SKIA_COMMIT SKIA_OS SKIA_ARCH WORK_DIR OUT_DIR)
  if(NOT DEFINED ${v})
    message(FATAL_ERROR "BuildSkia.cmake: -D${v}=... is required")
  endif()
endforeach()

find_package(Git REQUIRED)
if(CMAKE_HOST_WIN32)
  # "python3" on Windows is often the Microsoft Store stub.
  find_program(PYTHON NAMES python python3 REQUIRED)
else()
  find_program(PYTHON NAMES python3 python REQUIRED)
endif()
find_program(NINJA NAMES ninja REQUIRED)

function(run)
  cmake_parse_arguments(R "" "WORKING_DIRECTORY;RETRIES" "COMMAND" ${ARGN})
  if(NOT R_RETRIES)
    set(R_RETRIES 1)
  endif()
  foreach(attempt RANGE 1 ${R_RETRIES})
    message(STATUS "> ${R_COMMAND}")
    execute_process(COMMAND ${R_COMMAND} WORKING_DIRECTORY "${R_WORKING_DIRECTORY}" RESULT_VARIABLE rc)
    if(rc EQUAL 0)
      return()
    endif()
    if(attempt LESS R_RETRIES)
      math(EXPR wait "${attempt} * 15")
      message(STATUS "failed (${rc}), retrying in ${wait}s")
      execute_process(COMMAND ${CMAKE_COMMAND} -E sleep ${wait})
    endif()
  endforeach()
  message(FATAL_ERROR "command failed (${rc}): ${R_COMMAND}")
endfunction()

# ---------------------------------------------------------------- checkout
if(NOT EXISTS "${WORK_DIR}/.git")
  file(MAKE_DIRECTORY "${WORK_DIR}")
  run(COMMAND "${GIT_EXECUTABLE}" init -q WORKING_DIRECTORY "${WORK_DIR}")
  run(COMMAND "${GIT_EXECUTABLE}" config core.autocrlf input WORKING_DIRECTORY "${WORK_DIR}")
  run(COMMAND "${GIT_EXECUTABLE}" remote add origin https://github.com/JetBrains/skia.git WORKING_DIRECTORY "${WORK_DIR}")
endif()
execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD WORKING_DIRECTORY "${WORK_DIR}"
                OUTPUT_VARIABLE head OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT head STREQUAL SKIA_COMMIT)
  run(COMMAND "${GIT_EXECUTABLE}" fetch -q --depth 1 origin ${SKIA_COMMIT} WORKING_DIRECTORY "${WORK_DIR}" RETRIES 3)
  run(COMMAND "${GIT_EXECUTABLE}" -c advice.detachedHead=false checkout -q --force FETCH_HEAD WORKING_DIRECTORY "${WORK_DIR}")
endif()

# There is no gn for Windows on ARM; its x64 build runs there under emulation.
if(SKIA_OS STREQUAL "windows")
  file(READ "${WORK_DIR}/bin/fetch-gn" fg)
  string(REPLACE "\n  rev = '" "\n  if OS == 'windows': cpu = 'amd64'\n  rev = '" fg "${fg}")
  file(WRITE "${WORK_DIR}/bin/fetch-gn" "${fg}")
endif()

# Third-party sources and the gn binary (emsdk is only for the web build).
set(ENV{GIT_SYNC_DEPS_SKIP_EMSDK} 1)
if(SKIA_OS STREQUAL "windows")
  set(ENV{PYTHONHTTPSVERIFY} 0)
endif()
run(COMMAND "${PYTHON}" tools/git-sync-deps WORKING_DIRECTORY "${WORK_DIR}" RETRIES 4)

if(SKIA_OS STREQUAL "windows")
  # Skia's Windows toolchain needs delayed expansion under GitHub Actions
  # (https://issues.skia.org/issues/393402169), as JetBrains' skia-pack does.
  file(READ "${WORK_DIR}/gn/toolchain/BUILD.gn" tc)
  string(REPLACE "shell = \"cmd.exe /c" "shell = \"cmd.exe /v:on /c" tc "${tc}")
  string(REPLACE "env_setup = \"$shell set \\\"PATH=%PATH%" "env_setup = \"$shell set \\\"PATH=!PATH!" tc "${tc}")
  file(WRITE "${WORK_DIR}/gn/toolchain/BUILD.gn" "${tc}")
endif()

# ---------------------------------------------------------------- configure
set(args
  is_official_build=true
  target_cpu=\"${SKIA_ARCH}\"
  skia_use_vulkan=true
  skia_use_gl=true
  skia_enable_ganesh=true
  skia_enable_graphite=false
  skia_use_icu=true
  skia_use_harfbuzz=true
  skia_enable_skshaper=true
  skia_enable_skunicode=true
  skia_use_system_expat=false
  skia_use_system_libjpeg_turbo=false
  skia_use_system_libpng=false
  skia_use_system_libwebp=false
  skia_use_system_zlib=false
  skia_use_system_freetype2=false
  skia_use_system_harfbuzz=false
  skia_use_system_icu=false
  skia_enable_pdf=false
  skia_enable_skottie=false
  skia_enable_svg=false
  skia_use_dng_sdk=false
  skia_use_piex=false
  skia_enable_tools=false
)
if(SKIA_OS STREQUAL "windows")
  list(APPEND args skia_use_direct3d=false)
  # Skia prefers clang-cl. Use the one bundled with Visual Studio, which
  # always matches its STL (a standalone LLVM can be too old for it); without
  # it, build with MSVC. The app builds with MSVC, so keep MSVC's ABI for
  # trivial types.
  if(SKIA_ARCH STREQUAL "arm64")
    set(vs_llvm "$ENV{VCINSTALLDIR}Tools/Llvm/ARM64")
  else()
    set(vs_llvm "$ENV{VCINSTALLDIR}Tools/Llvm/x64")
  endif()
  file(TO_CMAKE_PATH "${vs_llvm}" vs_llvm)
  if(DEFINED ENV{VCINSTALLDIR} AND EXISTS "${vs_llvm}/bin/clang-cl.exe")
    message(STATUS "Skia: clang-cl from Visual Studio (${vs_llvm})")
    list(APPEND args "clang_win=\"${vs_llvm}\"" is_trivial_abi=false)
  else()
    message(STATUS "Skia: MSVC")
  endif()
else()
  list(APPEND args skia_use_fontconfig=true skia_use_freetype=true)
endif()
list(JOIN args " " args)

set(out "out/Release-${SKIA_OS}-${SKIA_ARCH}")
if(SKIA_OS STREQUAL "windows")
  set(gn "bin/gn.exe")
else()
  set(gn "bin/gn")
endif()
run(COMMAND "${WORK_DIR}/${gn}" gen ${out} "--args=${args}" WORKING_DIRECTORY "${WORK_DIR}")
run(COMMAND "${NINJA}" -C ${out} skia skshaper skunicode_core skunicode_icu WORKING_DIRECTORY "${WORK_DIR}")

# ---------------------------------------------------------------- install
file(REMOVE_RECURSE "${OUT_DIR}")
file(COPY "${WORK_DIR}/include" DESTINATION "${OUT_DIR}")
# Public headers reach into modules/ (skcms, skshaper, skunicode) and src/,
# so keep every header from both, as the prebuilt releases do.
foreach(dir modules src)
  file(COPY "${WORK_DIR}/${dir}" DESTINATION "${OUT_DIR}" FILES_MATCHING PATTERN "*.h")
endforeach()
file(GLOB libs "${WORK_DIR}/${out}/*.a" "${WORK_DIR}/${out}/*.lib" "${WORK_DIR}/${out}/icudtl.dat")
file(COPY ${libs} DESTINATION "${OUT_DIR}/${out}")
file(WRITE "${OUT_DIR}/SKIA_COMMIT" "${SKIA_COMMIT}\n")
message(STATUS "Skia with Vulkan installed in ${OUT_DIR}")
