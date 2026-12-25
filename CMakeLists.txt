cmake_minimum_required(VERSION 3.20)
project(btui VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

option(BTUI_SANITIZE "Build with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)

# Only system libraries are linked; everything else is written in this repo.
find_package(OpenSSL 3.0 REQUIRED)
find_package(ZLIB REQUIRED)

add_executable(btui
  src/main.cpp
  src/log.cpp
)

target_include_directories(btui PRIVATE src)
target_link_libraries(btui PRIVATE OpenSSL::SSL OpenSSL::Crypto ZLIB::ZLIB)
target_compile_options(btui PRIVATE
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
)

if(BTUI_SANITIZE)
  target_compile_options(btui PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(btui PRIVATE -fsanitize=address,undefined)
endif()

include(CTest)
