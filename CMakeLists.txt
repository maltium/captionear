cmake_minimum_required(VERSION 3.25)
if(NOT CMAKE_BUILD_TYPE)  # before project(), which picks Debug on Windows
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Kind of build" FORCE)
endif()
project(captionear VERSION 0.1.0 LANGUAGES C CXX)
set(APP_NAME "Captionear")  # what people see; files and folders keep the project's name

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)  # there are none, and looking for them takes time
if(WIN32 AND NOT MSVC)
  message(FATAL_ERROR "On Windows this needs Visual Studio's compiler. Start from its x64 Native Tools Command Prompt.")
endif()
if(MSVC)
  add_compile_options(/Zc:__cplusplus)  # or llama.cpp can't tell which C++ this is
endif()

option(CAPTIONEAR_PORTABLE "Build for other PCs too, not just for this one's processor" OFF)
set(CAPTIONEAR_SANITIZE "" CACHE STRING "Sanitizers for our own code, e.g. address,undefined or thread")

find_package(Threads REQUIRED)

# --- PipeWire. Uses the system headers when libpipewire-0.3-dev is installed,
# otherwise a copy of that package unpacked under .deps/sysroot. Windows has all
# we need for sound in its SDK.
if(NOT WIN32)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(PIPEWIRE IMPORTED_TARGET libpipewire-0.3)
  if(NOT PIPEWIRE_FOUND)
    set(_root ${CMAKE_SOURCE_DIR}/.deps/sysroot/usr)
    if(NOT EXISTS ${_root}/include/pipewire-0.3)
      message(FATAL_ERROR "PipeWire headers not found: sudo apt install libpipewire-0.3-dev")
    endif()
    add_library(pipewire_local INTERFACE)
    target_include_directories(pipewire_local SYSTEM INTERFACE
      ${_root}/include/pipewire-0.3 ${_root}/include/spa-0.2)
    target_link_libraries(pipewire_local INTERFACE
      ${_root}/lib/x86_64-linux-gnu/libpipewire-0.3.so)
    add_library(PkgConfig::PIPEWIRE ALIAS pipewire_local)
  endif()
endif()

# --- llama.cpp and whisper.cpp, pinned. Both are built on ggml. llama.cpp goes
# first because its ggml is newer (1.3 against 1.0) and whisper then reuses it;
# linking two copies into one program would clash.
include(FetchContent)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_SERVER OFF CACHE BOOL "" FORCE)
set(GGML_VULKAN ON CACHE BOOL "" FORCE)
if(CAPTIONEAR_PORTABLE)  # any processor from about 2013 on
  set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
  foreach(_feature SSE42 AVX AVX2 BMI2 FMA F16C)
    set(GGML_${_feature} ON CACHE BOOL "" FORCE)
  endforeach()
endif()
find_package(Vulkan QUIET)
set(_root ${CMAKE_SOURCE_DIR}/.deps/sysroot/usr)
if(NOT Vulkan_FOUND AND EXISTS ${_root}/include/vulkan/vulkan.h)
  set(Vulkan_INCLUDE_DIR ${_root}/include CACHE PATH "" FORCE)
  find_library(_vulkan_loader NAMES libvulkan.so.1 REQUIRED)
  set(Vulkan_LIBRARY ${_vulkan_loader} CACHE FILEPATH "" FORCE)
endif()
foreach(_part COMMON TESTS TOOLS EXAMPLES SERVER)
  set(LLAMA_BUILD_${_part} OFF CACHE BOOL "" FORCE)
endforeach()
FetchContent_Declare(llama
  GIT_REPOSITORY https://github.com/ggml-org/llama.cpp.git
  GIT_TAG v1.2.0
  GIT_SHALLOW TRUE)
FetchContent_Declare(whisper
  GIT_REPOSITORY https://github.com/ggml-org/whisper.cpp.git
  GIT_TAG v1.9.6
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(llama whisper)

# --- Qt, for the subtitle bar. System package first, then .deps/sysroot.
option(CAPTIONEAR_GUI "Build the subtitle bar as well as the terminal version" ON)
if(CAPTIONEAR_GUI)
  if(NOT WIN32)
    find_package(X11 REQUIRED)
  endif()
  find_package(Qt6 6.4 QUIET COMPONENTS Widgets Network)
  if(NOT Qt6_FOUND)
    set(CMAKE_PREFIX_PATH ${CMAKE_SOURCE_DIR}/.deps/sysroot/usr ${CMAKE_PREFIX_PATH})
    find_package(Qt6 6.4 QUIET COMPONENTS Widgets Network)
  endif()
  if(NOT Qt6_FOUND)
    if(WIN32)
      message(FATAL_ERROR "Qt 6 not found: pass its folder, such as -DCMAKE_PREFIX_PATH=C:/Qt/6.12.1/msvc2022_64")
    endif()
    message(FATAL_ERROR "Qt 6 not found: sudo apt install qt6-base-dev")
  endif()
  # Qt's translation tools.
  foreach(_tool lrelease lupdate)
    string(TOUPPER ${_tool} _variable)
    find_program(${_variable} NAMES ${_tool} PATHS /usr/lib/qt6/bin ${CMAKE_SOURCE_DIR}/.deps/sysroot/usr/lib/qt6/bin NO_DEFAULT_PATH)
    find_program(${_variable} NAMES ${_tool}-qt6 ${_tool}6 ${_tool})
    if(NOT ${_variable})
      message(FATAL_ERROR "${_tool} not found: it's in Qt's own tools, or on Linux: sudo apt install qt6-l10n-tools")
    endif()
  endforeach()
endif()

add_subdirectory(src)
enable_testing()
add_subdirectory(tests)
