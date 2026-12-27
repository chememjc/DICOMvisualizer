cmake_minimum_required(VERSION 3.20)

# Prefer the toolkit in /usr/local/cuda over an older distribution package in /usr/bin.
if(NOT DEFINED CMAKE_CUDA_COMPILER AND NOT DEFINED ENV{CUDACXX} AND EXISTS "/usr/local/cuda/bin/nvcc")
  set(CMAKE_CUDA_COMPILER "/usr/local/cuda/bin/nvcc")
endif()

project(DICOMvisualizer VERSION 0.7.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(DV_WITH_CUDA   "Build CUDA kernels (auto-disabled if no toolkit / on macOS)" ON)
option(DV_REQUIRE_CUDA "Stop when CUDA is not usable instead of building without it (release packages)" OFF)
option(DV_WITH_GDCM   "Use GDCM as fallback codec for non-lossless-JPEG syntaxes" ON)
option(DV_WITH_OPENMP "Use OpenMP for CPU parallel loops" ON)
option(DV_BUILD_VIEWER "Build the dicomview OpenGL viewer" ON)
option(DV_BUILD_TESTS "Build tests" ON)
option(DV_PORTABLE "Release packages: do not look for presets in the source directory" OFF)
set(DV_CUDA_ARCHS "" CACHE STRING "CUDA architectures (default: every generation the toolkit supports)")

if(APPLE)
  set(DV_WITH_CUDA OFF)
endif()

add_compile_definitions(DV_VERSION="${PROJECT_VERSION}")
if(MSVC)
  add_compile_definitions(_USE_MATH_DEFINES NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS
                          _CRT_NONSTDC_NO_WARNINGS _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS)
  add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/utf-8> $<$<COMPILE_LANGUAGE:C,CXX>:/bigobj>
                      $<$<COMPILE_LANGUAGE:C,CXX>:/arch:AVX2> $<$<COMPILE_LANGUAGE:CXX>:/EHsc>
                      $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>)
  add_link_options(/STACK:8388608)   # same default stack size as Linux, also for threads
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-Wall> $<$<COMPILE_LANGUAGE:CXX>:-Wextra>
                      $<$<COMPILE_LANGUAGE:CXX>:-Wno-unused-parameter>)
  if(NOT APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-march=x86-64-v3>)
  endif()
endif()

# ---------------------------------------------------------------- CUDA
set(DV_HAVE_CUDA OFF)
if(DV_WITH_CUDA)
  include(CheckLanguage)
  check_language(CUDA)
  if(CMAKE_CUDA_COMPILER)
    enable_language(CUDA)
    # The runtime is linked explicitly (cudart_static below): the implicit one is searched in the
    # system directories first and may belong to another CUDA version.
    set(CMAKE_CUDA_RUNTIME_LIBRARY None)
    find_package(CUDAToolkit)
    if(CUDAToolkit_FOUND)
      set(DV_HAVE_CUDA ON)
      # One code object per GPU generation: Maxwell 50, Pascal 61, Volta 70, Turing 75, Ampere 86,
      # Ada 89, Blackwell 120. CUDA 13 dropped everything before Turing.
      if(DV_CUDA_ARCHS)
        set(CMAKE_CUDA_ARCHITECTURES ${DV_CUDA_ARCHS})
      elseif(CMAKE_CUDA_COMPILER_VERSION VERSION_GREATER_EQUAL 13)
        set(CMAKE_CUDA_ARCHITECTURES 75 86 89 120)
      elseif(CMAKE_CUDA_COMPILER_VERSION VERSION_GREATER_EQUAL 12.8)
        set(CMAKE_CUDA_ARCHITECTURES 50 61 70 75 86 89 120)
      elseif(CMAKE_CUDA_COMPILER_VERSION VERSION_GREATER_EQUAL 11.8)
        set(CMAKE_CUDA_ARCHITECTURES 50 61 70 75 86 89)
      else()
        set(CMAKE_CUDA_ARCHITECTURES 50 61 70 75 86)
      endif()
      set(CMAKE_CUDA_STANDARD 17)
    endif()
  endif()
endif()
message(STATUS "DICOMvisualizer ${PROJECT_VERSION}: CUDA = ${DV_HAVE_CUDA} ${CMAKE_CUDA_ARCHITECTURES}")

if(DV_REQUIRE_CUDA AND NOT DV_HAVE_CUDA)
  message(FATAL_ERROR "DV_REQUIRE_CUDA is set, but no usable CUDA toolkit was found")
endif()

# ---------------------------------------------------------------- deps
find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
find_package(PNG)
set(DV_HAVE_OPENMP OFF)
if(DV_WITH_OPENMP)
  find_package(OpenMP)
  if(OpenMP_CXX_FOUND)
    set(DV_HAVE_OPENMP ON)
  endif()
endif()
set(DV_HAVE_GDCM OFF)
if(DV_WITH_GDCM)
  find_package(GDCM QUIET)
  if(GDCM_FOUND)
    set(DV_HAVE_GDCM ON)
  endif()
endif()
message(STATUS "DICOMvisualizer: OpenMP = ${DV_HAVE_OPENMP}, GDCM = ${DV_HAVE_GDCM}")

# ---------------------------------------------------------------- core library
file(GLOB DV_CORE_SRC CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/core/*.cpp)
if(NOT DV_HAVE_GDCM)
  list(FILTER DV_CORE_SRC EXCLUDE REGEX ".*codec_gdcm\\.cpp$")
endif()
if(DV_HAVE_CUDA)
  file(GLOB DV_CORE_CU CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/core/*.cu)
  list(APPEND DV_CORE_SRC ${DV_CORE_CU})
endif()

# Embed every tissue preset (config/presets/*.json) as a built-in fallback (generated header),
# so the programs work without the config directory.
file(GLOB DV_PRESET_FILES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/config/presets/*.json)
list(SORT DV_PRESET_FILES)
set(DV_PRESET_ENTRIES "")
foreach(f ${DV_PRESET_FILES})
  get_filename_component(dv_pid ${f} NAME_WE)
  file(READ ${f} dv_ptxt)
  # MSVC limits one string literal to 16 kB: write adjacent literals of 8000 characters.
  string(LENGTH "${dv_ptxt}" dv_plen)
  set(dv_plit "")
  set(dv_ppos 0)
  while(dv_ppos LESS dv_plen)
    string(SUBSTRING "${dv_ptxt}" ${dv_ppos} 8000 dv_ppart)
    string(APPEND dv_plit "\n     R\"DVJSON(${dv_ppart})DVJSON\"")
    math(EXPR dv_ppos "${dv_ppos} + 8000")
  endwhile()
  string(APPEND DV_PRESET_ENTRIES "    {\"${dv_pid}\",${dv_plit}},\n")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${f})
endforeach()
configure_file(${CMAKE_SOURCE_DIR}/src/core/presets_embedded.h.in
               ${CMAKE_BINARY_DIR}/generated/presets_embedded.h @ONLY)

# Embed the annotation font (Apache-2.0, third_party/fonts) as a byte array (generated header),
# so figure text needs no font file at run time.
set(DV_FONT_FILE ${CMAKE_SOURCE_DIR}/third_party/fonts/Roboto-Medium.ttf)
file(READ ${DV_FONT_FILE} DV_FONT_HEX HEX)
string(LENGTH "${DV_FONT_HEX}" DV_FONT_HEX_LEN)
math(EXPR DV_FONT_SIZE "${DV_FONT_HEX_LEN} / 2")
set(DV_FONT_ROW "")
foreach(i RANGE 15)
  string(APPEND DV_FONT_ROW "[0-9a-f][0-9a-f]")
endforeach()
string(REGEX REPLACE "(${DV_FONT_ROW})" "\\1\n" DV_FONT_HEX "${DV_FONT_HEX}")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," DV_FONT_BYTES "${DV_FONT_HEX}")
configure_file(${CMAKE_SOURCE_DIR}/src/core/font_embedded.h.in
               ${CMAKE_BINARY_DIR}/generated/font_embedded.h @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${DV_FONT_FILE})

add_library(dicomcore STATIC ${DV_CORE_SRC})
target_include_directories(dicomcore PRIVATE ${CMAKE_BINARY_DIR}/generated)
if(NOT DV_PORTABLE)
  target_compile_definitions(dicomcore PRIVATE DV_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
endif()
target_include_directories(dicomcore PUBLIC ${CMAKE_SOURCE_DIR}/src/core
                                          ${CMAKE_SOURCE_DIR}/third_party)
target_link_libraries(dicomcore PUBLIC Threads::Threads ZLIB::ZLIB)
if(PNG_FOUND)
  target_link_libraries(dicomcore PUBLIC PNG::PNG)
  target_compile_definitions(dicomcore PUBLIC DV_HAVE_PNG=1)
endif()
if(DV_HAVE_OPENMP)
  target_link_libraries(dicomcore PUBLIC OpenMP::OpenMP_CXX)
  target_compile_definitions(dicomcore PUBLIC DV_HAVE_OPENMP=1)
endif()
if(DV_HAVE_GDCM)
  target_include_directories(dicomcore PRIVATE ${GDCM_INCLUDE_DIRS})
  target_link_libraries(dicomcore PRIVATE gdcmMSFF gdcmDSED gdcmCommon)
  target_compile_definitions(dicomcore PUBLIC DV_HAVE_GDCM=1)
endif()
if(DV_HAVE_CUDA)
  # Static runtime: the programs need no CUDA library and start on systems without an NVIDIA driver.
  # Take it from the toolkit of the compiler; find_library may prefer another version in /usr/lib.
  get_filename_component(DV_CUDA_BIN "${CMAKE_CUDA_COMPILER}" REALPATH)
  get_filename_component(DV_CUDA_BIN "${DV_CUDA_BIN}" DIRECTORY)
  find_library(DV_CUDART_STATIC NAMES cudart_static
               PATHS "${DV_CUDA_BIN}/../lib" "${DV_CUDA_BIN}/../lib64" "${DV_CUDA_BIN}/../lib/x64"
                     "${DV_CUDA_BIN}/../targets/x86_64-linux/lib"
               NO_DEFAULT_PATH)
  if(DV_CUDART_STATIC)
    message(STATUS "DICOMvisualizer: CUDA runtime ${DV_CUDART_STATIC}")
    target_link_libraries(dicomcore PUBLIC ${DV_CUDART_STATIC} ${CMAKE_DL_LIBS})
    if(UNIX)
      target_link_libraries(dicomcore PUBLIC rt)
    endif()
  else()
    target_link_libraries(dicomcore PUBLIC CUDA::cudart_static)
  endif()
  target_compile_definitions(dicomcore PUBLIC DV_HAVE_CUDA=1)
  set_target_properties(dicomcore PROPERTIES CUDA_SEPARABLE_COMPILATION OFF
                                           POSITION_INDEPENDENT_CODE ON)
  target_compile_options(dicomcore PRIVATE $<$<COMPILE_LANGUAGE:CUDA>:--use_fast_math -lineinfo>)
endif()

# ---------------------------------------------------------------- CLI
if(EXISTS ${CMAKE_SOURCE_DIR}/src/cli/dicomproc.cpp)
  file(GLOB DV_CLI_SRC CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/cli/*.cpp)
  add_executable(dicomproc ${DV_CLI_SRC})
  if(MSVC)
    target_sources(dicomproc PRIVATE packaging/windows/utf8.manifest packaging/windows/icon.rc)
  endif()
  target_link_libraries(dicomproc PRIVATE dicomcore)
endif()

# ---------------------------------------------------------------- viewer
if(DV_BUILD_VIEWER AND EXISTS ${CMAKE_SOURCE_DIR}/src/viewer/main.cpp)
  if(DV_PORTABLE)
    set(OpenGL_GL_PREFERENCE LEGACY)   # libGL.so.1 only: libOpenGL.so.0 is not installed everywhere
  endif()
  find_package(OpenGL REQUIRED)
  find_package(glfw3 3.3 REQUIRED)
  find_package(GLEW REQUIRED)
  set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/third_party/imgui)
  add_library(imgui STATIC
    ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp ${IMGUI_DIR}/imgui_demo.cpp
    ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp)
  target_include_directories(imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends)
  target_link_libraries(imgui PUBLIC glfw OpenGL::GL)
  target_compile_options(imgui PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/w,-w>)

  file(GLOB DV_VIEWER_SRC CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/viewer/*.cpp)
  add_executable(dicomview ${DV_VIEWER_SRC})
  target_link_libraries(dicomview PRIVATE dicomcore imgui glfw GLEW::GLEW OpenGL::GL ${CMAKE_DL_LIBS})
  if(MSVC)
    target_sources(dicomview PRIVATE packaging/windows/utf8.manifest packaging/windows/icon.rc)
  endif()
  if(APPLE)
    target_compile_definitions(dicomview PRIVATE GL_SILENCE_DEPRECATION=1)
  endif()
endif()

# ---------------------------------------------------------------- tests
if(DV_BUILD_TESTS AND EXISTS ${CMAKE_SOURCE_DIR}/tests/CMakeLists.txt)
  enable_testing()
  add_subdirectory(tests)
endif()
