cmake_minimum_required(VERSION 3.20)
project(lobster LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(LOBSTER_SANITIZE "Build with AddressSanitizer + UBSan" OFF)
option(LOBSTER_NATIVE "Tune for the build machine (-march=native)" ON)

add_library(lobster INTERFACE)
target_include_directories(lobster INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)

set(WARN -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion)
set(OPT)
if(LOBSTER_NATIVE AND CMAKE_BUILD_TYPE STREQUAL "Release")
  list(APPEND OPT -march=native)
endif()
if(LOBSTER_SANITIZE)
  list(APPEND OPT -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
  add_link_options(-fsanitize=address,undefined)
endif()

add_executable(lobster_tests
  tests/main.cpp
  tests/test_order_book.cpp
  tests/test_fuzz.cpp
  tests/test_id_map_wire.cpp)
target_link_libraries(lobster_tests PRIVATE lobster)
target_compile_options(lobster_tests PRIVATE ${WARN} ${OPT})

add_executable(lobster_bench bench/bench.cpp)
target_include_directories(lobster_bench PRIVATE tests)
target_link_libraries(lobster_bench PRIVATE lobster)
target_compile_options(lobster_bench PRIVATE ${WARN} ${OPT})

add_executable(lobster_gen tools/gen.cpp)
target_link_libraries(lobster_gen PRIVATE lobster)
target_compile_options(lobster_gen PRIVATE ${WARN} ${OPT})

add_executable(lobster_replay tools/replay.cpp)
target_link_libraries(lobster_replay PRIVATE lobster)
target_compile_options(lobster_replay PRIVATE ${WARN} ${OPT})

enable_testing()
add_test(NAME lobster_tests COMMAND lobster_tests)
