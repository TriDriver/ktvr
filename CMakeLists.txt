cmake_minimum_required(VERSION 3.20)
project(ktvr LANGUAGES C CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Bitte als x64 bauen (WRC9.exe ist 64-Bit).")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

# MinHook: Funktions-Hooks. v1.3.3 hat keine eigene CMake-Datei, daher nur die
# Quellen holen (SOURCE_SUBDIR ohne CMakeLists -> kein add_subdirectory) und selbst bauen.
FetchContent_Declare(minhook
  GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
  GIT_TAG v1.3.3
  SOURCE_SUBDIR _kein_cmake)

# OpenXR-Loader statisch einbinden -> keine zusaetzliche openxr_loader.dll noetig
set(DYNAMIC_LOADER OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(openxr
  GIT_REPOSITORY https://github.com/KhronosGroup/OpenXR-SDK.git
  GIT_TAG release-1.0.34)

FetchContent_MakeAvailable(minhook openxr)

file(GLOB_RECURSE KTVR_MINHOOK_SOURCES CONFIGURE_DEPENDS "${minhook_SOURCE_DIR}/src/*.c")
if(NOT KTVR_MINHOOK_SOURCES)
  message(FATAL_ERROR "MinHook-Quellen nicht gefunden unter ${minhook_SOURCE_DIR}/src")
endif()
add_library(ktvr_minhook STATIC ${KTVR_MINHOOK_SOURCES})
target_include_directories(ktvr_minhook PUBLIC "${minhook_SOURCE_DIR}/include")

add_library(ktvr SHARED
  src/dllmain.cpp
  src/common.cpp
  src/engine.cpp
  src/xr_runtime.cpp
  src/dinput8.def)

target_compile_definitions(ktvr PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(ktvr PRIVATE ktvr_minhook openxr_loader d3d11 dxgi)
# Die fertige DLL heisst dinput8.dll
set_target_properties(ktvr PROPERTIES OUTPUT_NAME dinput8)

if(MSVC)
  target_compile_options(ktvr PRIVATE /W3 /permissive-)
elseif(MINGW)
  # Laufzeit statisch einbinden -> keine libstdc++-6.dll / libgcc / libwinpthread neben dem Spiel noetig
  target_link_options(ktvr PRIVATE -static -static-libgcc -static-libstdc++)
  # "lib"-Praefix weglassen, damit die Datei wirklich dinput8.dll heisst
  set_target_properties(ktvr PROPERTIES PREFIX "")
endif()

# ktvr.ini neben die DLL legen
add_custom_command(TARGET ktvr POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          ${CMAKE_SOURCE_DIR}/ktvr.ini $<TARGET_FILE_DIR:ktvr>/ktvr.ini)
