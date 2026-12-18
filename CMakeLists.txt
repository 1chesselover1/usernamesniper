cmake_minimum_required(VERSION 3.21)
project(ice CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

include(FetchContent)
set(JSON_BuildTests OFF CACHE INTERNAL "")
FetchContent_Declare(nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
FetchContent_MakeAvailable(nlohmann_json)

# The static libcurl in tools/libcurl-mingw is built with zlib, so the consumer
# has to resolve it too. Point CMake at the zlib that was built next to it
# before CURLConfig runs its find_dependency(ZLIB).
if(NOT ZLIB_ROOT AND EXISTS "D:/Development/tools/zlib-mingw/include/zlib.h")
  set(ZLIB_ROOT "D:/Development/tools/zlib-mingw" CACHE PATH "zlib used by the static libcurl")
endif()
find_package(CURL REQUIRED)

add_executable(ice
  src/main.cpp
  src/tui.cpp
  src/screens.cpp
  src/registry.cpp
  src/hardening.cpp
  src/config.cpp
  src/clock.cpp
  src/http.cpp
  src/discord.cpp
  src/mojang.cpp
  src/notify.cpp
)

target_link_libraries(ice PRIVATE CURL::libcurl nlohmann_json::nlohmann_json)
target_compile_features(ice PRIVATE cxx_std_20)

if(WIN32)
  target_link_libraries(ice PRIVATE ws2_32 iphlpapi)
  target_compile_definitions(ice PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(MSVC)
  target_compile_options(ice PRIVATE /W4 /permissive- /utf-8 /O2 /Gy /GL)
  target_link_options(ice PRIVATE /LTCG /OPT:REF /OPT:ICF)
else()
  target_compile_options(ice PRIVATE -Wall -Wextra -O3 -ffunction-sections -fdata-sections)
  target_link_options(ice PRIVATE -Wl,--gc-sections -s)
endif()

if(MINGW)
  # Static libc++/libunwind so ice.exe runs without the toolchain on PATH.
  target_link_options(ice PRIVATE -static)
endif()
