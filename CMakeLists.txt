# Root CMakeLists.txt

cmake_minimum_required(VERSION 3.27)

project(cxxbus VERSION 1.1.0)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -g -O0")

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
  add_compile_options(/W4) # /Wx
else()
  add_compile_options(-Wall -Wextra) # -Werror
endif()

message(STATUS "C++ Compiler: ${CMAKE_CXX_COMPILER}")

option(CXXBUS_ASAN "Build CxxBus with Address Sanitizer enabled." OFF)
option(CXXBUS_USAN "Build CxxBus with Undefined Behaviour Sanitizer enabled." OFF)
option(CXXBUS_TSAN "Build CxxBus with Thread Sanitizer enabled." OFF)
option(CXXBUS_SANITIZERS "Build CxxBus with ASAN and USAN enabled" OFF)
option(CXXBUS_ENABLE_TESTS "Build CxxBus Unit Tests" OFF)
option(CXXBUS_ENABLE_BENCHMARKS "Build CxxBus Benchmarks" OFF)
option(CXXBUS_DEV "Build CxxBus Unit Tests & Benchmarks" OFF)
set(CXXBUS_LOGLEVEL "ERROR" CACHE STRING "Set the CxxBus loglevel")
set(CXXBUS_MAX_CONCURRENT_MESSAGES 56 CACHE STRING "Set the max nr of concurrent messages CxxBus can handle. This is an optimisation. The higher this number, the more memory CxxBus uses")
set(CXXBUS_MIN_LARGE_BUFFER_SIZE 128 CACHE STRING "Set the minimum size of a large buffer in CxxBus. This is used to handle large message payloads. The lower this number, the more messages will be pooled, at the cost of more memory usage. Value is in KiB")
set(CXXBUS_MAX_LARGE_BUFFER_SIZE 20 CACHE STRING "Set the maximum size of a large buffer in CxxBus. This is used to handle large message payloads. The higher this number, the more messages will be pooled, at the cost of more memory usage. Value is in MiB")
set(CXXBUS_NR_OF_LARGE_BUFFERS 8 CACHE STRING "Set the maximum amount of large buffers that CxxBus will use to handle large message payloads. The higher this number, the more concurrent messages can use a large buffer at the cost of more memory.")
set(CXXBUS_MAX_UNIX_FILEDESCRIPTORS 8 CACHE STRING "Set the maximum amount of unix file descriptors that can be sent alongside a message")

if(CXXBUS_SANITIZERS)
  set(CXXBUS_ASAN ON)
  set(CXXBUS_USAN ON)
endif()

if(CXXBUS_DEV)
  set(CXXBUS_ENABLE_TESTS ON)
  set(CXXBUS_ENABLE_BENCHMARKS ON)
endif()

message(STATUS "")
message(STATUS "============================================")
message(STATUS "             CxxBus Configuration           ")
message(STATUS "============================================")
message(STATUS "")
message(STATUS "  CXXBUS_ASAN: ${CXXBUS_ASAN}")
message(STATUS "  CXXBUS_USAN: ${CXXBUS_USAN}")
message(STATUS "  CXXBUS_SANITIZERS: ${CXXBUS_SANITIZERS}")
message(STATUS "  CXXBUS_TSAN: ${CXXBUS_TSAN}")
message(STATUS "  CXXBUS_ENABLE_TESTS: ${CXXBUS_ENABLE_TESTS}")
message(STATUS "  CXXBUS_ENABLE_BENCHMARKS: ${CXXBUS_ENABLE_BENCHMARKS}")
message(STATUS "  CXXBUS_DEV: ${CXXBUS_DEV}")
message(STATUS "  CXXBUS_LOGLEVEL: ${CXXBUS_LOGLEVEL}")
message(STATUS "  CXXBUS_MAX_CONCURRENT_MESSAGES: ${CXXBUS_MAX_CONCURRENT_MESSAGES}")
message(STATUS "  CXXBUS_MIN_LARGE_BUFFER_SIZE: ${CXXBUS_MIN_LARGE_BUFFER_SIZE}KiB")
message(STATUS "  CXXBUS_MAX_LARGE_BUFFER_SIZE: ${CXXBUS_MAX_LARGE_BUFFER_SIZE}MiB")
message(STATUS "  CXXBUS_NR_OF_LARGE_BUFFERS: ${CXXBUS_NR_OF_LARGE_BUFFERS}")
message(STATUS "  CXXBUS_MAX_UNIX_FILEDESCRIPTORS: ${CXXBUS_MAX_UNIX_FILEDESCRIPTORS}")
message(STATUS "")

if(NOT "${CXXBUS_LOGLEVEL}" STREQUAL "")
  add_compile_definitions(CXX_BUS_LOGLEVEL=${CXXBUS_LOGLEVEL})
endif()

if(CXXBUS_MAX_CONCURRENT_MESSAGES)
  add_compile_definitions(CXXBUS_MAX_CONCURRENT_MESSAGES=${CXXBUS_MAX_CONCURRENT_MESSAGES})
endif()

if(CXXBUS_MIN_LARGE_BUFFER_SIZE)
  add_compile_definitions(CXXBUS_MIN_LARGE_BUFFER_SIZE=${CXXBUS_MIN_LARGE_BUFFER_SIZE})
endif()

if(CXXBUS_MAX_LARGE_BUFFER_SIZE)
  add_compile_definitions(CXXBUS_MAX_LARGE_BUFFER_SIZE=${CXXBUS_MAX_LARGE_BUFFER_SIZE})
endif()

if(CXXBUS_NR_OF_LARGE_BUFFERS)
  add_compile_definitions(CXXBUS_NR_OF_LARGE_BUFFERS=${CXXBUS_NR_OF_LARGE_BUFFERS})
endif()

if(CXXBUS_MAX_UNIX_FILEDESCRIPTORS)
  add_compile_definitions(CXXBUS_MAX_NR_UNIX_FDS=${CXXBUS_MAX_UNIX_FILEDESCRIPTORS})
endif()

if(CXXBUS_ASAN)
  message(STATUS "Enabling AddressSanitizer")

  add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address -fno-omit-frame-pointer)
endif()

if(CXXBUS_USAN)
  message(STATUS "Enabling UndefinedBehaviorSanitizer")

  add_compile_options(-fsanitize=undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=undefined -fno-omit-frame-pointer)
endif()

if(CXXBUS_TSAN)
  message(STATUS "Enabling ThreadSanitizer")

  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread -fno-omit-frame-pointer)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

include("build-system/UnitTests.cmake")
include("build-system/CreateBinary.cmake")

enable_testing()

if(CXXBUS_DEV OR CXXBUS_ENABLE_BENCHMARKS)
  include(FetchContent)

  FetchContent_Declare(
  sdbus-c++
  GIT_REPOSITORY https://github.com/Kistler-Group/sdbus-cpp.git
  GIT_TAG        v2.0.0
)
  FetchContent_MakeAvailable(sdbus-c++)
endif()

add_subdirectory(thirdparty)
add_subdirectory(src)
