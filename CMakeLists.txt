cmake_minimum_required(VERSION 3.24)
project(Raster2Vector LANGUAGES C CXX RC)

# ---------------------------------------------------------------------------
# Version. The build script computes it and passes it in; this file writes the
# two generated headers so the file version, the product version and what the
# app displays cannot disagree.
# ---------------------------------------------------------------------------
if (NOT APP_VERSION)
  set(APP_VERSION "1.0")
endif()
# A cache entry created by -D without a type can arrive as a number; force the
# string form so "1.0" is not turned into "1".
string(STRIP "${APP_VERSION}" APP_VERSION)

string(REPLACE "." ";" _vparts "${APP_VERSION}")
list(LENGTH _vparts _vlen)
list(GET _vparts 0 _vmaj)
if (_vlen GREATER 1)
  list(GET _vparts 1 _vmin)
else()
  set(_vmin 0)
endif()
if (_vlen GREATER 2)
  list(GET _vparts 2 _vpat)
else()
  set(_vpat 0)
endif()
set(APP_VERSION_COMMA "${_vmaj},${_vmin},${_vpat},0")

configure_file(src/version.h.in  ${CMAKE_BINARY_DIR}/gen/version.h  @ONLY)
configure_file(src/version.rc.in ${CMAKE_BINARY_DIR}/gen/version.rc @ONLY)
configure_file(res/app.rc.in     ${CMAKE_BINARY_DIR}/gen/app.rc    @ONLY)

# ---------------------------------------------------------------------------
# llama.cpp with the Unlimited-SVG projector patch, built into the app.
# The patch lives in third_party/patches and is already applied to the pinned
# commit in third_party/llama.cpp.
# ---------------------------------------------------------------------------
set(BUILD_SHARED_LIBS     OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TESTS     OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_EXAMPLES  OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_SERVER    OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_TOOLS     OFF CACHE BOOL "" FORCE)
set(LLAMA_BUILD_COMMON    OFF CACHE BOOL "" FORCE)
# mtmd is the multimodal library that owns the vision projector; the option
# exists exactly so an application can take it without the command line tools.
set(LLAMA_BUILD_MTMD      ON  CACHE BOOL "" FORCE)
set(LLAMA_OPENSSL         OFF CACHE BOOL "" FORCE)
set(LLAMA_CURL            OFF CACHE BOOL "" FORCE)
set(GGML_NATIVE           ON  CACHE BOOL "" FORCE)

# Link the static OpenMP runtime. CMinGW's FindOpenMP hands the linker
# libgomp.dll.a by file path, which -static cannot override, so the static
# archive is put in its place before ggml looks it up.
get_filename_component(_mingw_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
set(_gomp_static "${_mingw_bin}/../lib/libgomp.a")
if (EXISTS "${_gomp_static}")
  set(OpenMP_gomp_LIBRARY "${_gomp_static}" CACHE FILEPATH "static libgomp" FORCE)
endif()

if (BACKEND STREQUAL "cuda" AND NOT CMAKE_CUDA_ARCHITECTURES)
  # Ampere and newer by default; the app's own GPU check decides what runs.
  set(CMAKE_CUDA_ARCHITECTURES "86" CACHE STRING "" FORCE)
endif()

if (NOT BACKEND)
  set(BACKEND "cpu")
endif()
if (BACKEND STREQUAL "cuda")
  set(GGML_CUDA ON  CACHE BOOL "" FORCE)  # Link the CUDA runtime statically so the exe does not need cudart64_*.dll.
  # cuBLAS has no static library on Windows (confirmed against the CUDA 13.5
  # redistributable: only cublas.lib import libs for cublas64_13.dll and
  # cublasLt64_13.dll), so those two DLLs travel with the release.
  set(GGML_STATIC ON CACHE BOOL "" FORCE)
  set(CMAKE_CUDA_RUNTIME_LIBRARY Static CACHE STRING "" FORCE)
elseif (BACKEND STREQUAL "vulkan")
  # One exe and nothing beside it, and it runs on AMD and Intel as well. Needs
  # the Vulkan SDK for the headers and glslc at build time only.
  set(GGML_VULKAN ON CACHE BOOL "" FORCE)
else()
  set(GGML_CUDA OFF CACHE BOOL "" FORCE)
endif()

add_subdirectory(third_party/llama.cpp)

# ---------------------------------------------------------------------------
# The application.
# ---------------------------------------------------------------------------
add_executable(Raster2Vector WIN32
  src/main.cpp
  src/window.cpp
  src/webview.cpp
  src/engine.cpp
  src/model_manager.cpp
  src/image_prep.cpp
  src/vram.cpp
  src/settings.cpp
  src/common.cpp
  src/json.cpp
  src/gguf_info.cpp
  src/crash_handler.cpp
  src/mingw_compat.c
  src/update_check.cpp
  src/selftest.cpp
  ${CMAKE_BINARY_DIR}/gen/app.rc
)

target_include_directories(Raster2Vector PRIVATE  src
  ${CMAKE_BINARY_DIR}/gen
  third_party/webview2/build/native/include
  third_party/llama.cpp/include
  third_party/llama.cpp/ggml/include
  third_party/llama.cpp/tools/mtmd
)

target_compile_definitions(Raster2Vector PRIVATE
  UNICODE _UNICODE
  WIN32_LEAN_AND_MEAN NOMINMAX
  _WIN32_WINNT=0x0A00 WINVER=0x0A00
  R2V_BACKEND="${BACKEND}"
)

if (BACKEND STREQUAL "cuda")
  # CUDA only runs on NVIDIA; Vulkan runs on any adapter with enough memory.
  target_compile_definitions(Raster2Vector PRIVATE R2V_NVIDIA_ONLY=1)
endif()

target_link_libraries(Raster2Vector PRIVATE
  # mtmd is built under tools/, and its output directory is not on the default
  # search path, so link the file rather than the name. That also skips CMake's
  # link-interface propagation, so the vendored hash library it depends on is
  # named explicitly.
  $<TARGET_FILE:mtmd>
  vendor-hash
  llama ggml
  dl
  winhttp d3d11 dxgi dwmapi windowscodecs ole32
  ole32 oleaut32 uuid shell32 shlwapi comdlg32 advapi32
)

set_target_properties(Raster2Vector PROPERTIES
  OUTPUT_NAME "Raster2Vector_v${APP_VERSION}"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build"
)

if (MINGW)
  # wWinMain + Unicode command line; -g keeps the symbols the crash log needs
  # to name a function. The -static set is what makes the release literally one
  # file: without it the exe needs libstdc++-6, libgcc_s_seh-1,
  # libwinpthread-1 and libgomp-1 next to it.
  target_link_options(Raster2Vector PRIVATE
    -municode
    -static -static-libgcc -static-libstdc++)
  target_compile_options(Raster2Vector PRIVATE -g)
endif()

# The resources embed the page and the WebView2 loader by path, and the RC
# compiler does not track those paths: without this, editing ui/app.js rebuilds
# nothing and the app keeps serving yesterday's page.
set(EMBEDDED_FILES
  ${CMAKE_SOURCE_DIR}/ui/index.html
  ${CMAKE_SOURCE_DIR}/ui/app.css
  ${CMAKE_SOURCE_DIR}/ui/app.js
  ${CMAKE_SOURCE_DIR}/res/app.ico
  ${CMAKE_SOURCE_DIR}/res/app.manifest
  ${CMAKE_SOURCE_DIR}/third_party/webview2/runtimes/win-x64/native/WebView2Loader.dll
  ${CMAKE_BINARY_DIR}/gen/version.rc
)
set_source_files_properties(${CMAKE_BINARY_DIR}/gen/app.rc
  PROPERTIES OBJECT_DEPENDS "${EMBEDDED_FILES}")
