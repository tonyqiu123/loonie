cmake_minimum_required(VERSION 3.20)
project(loonie CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(LOONIE_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
option(LOONIE_SWITCH_DISPATCH "Use a switch in the VM instead of computed goto" OFF)

add_compile_options(-Wall -Wextra -Wpedantic -Werror)
if(LOONIE_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

add_library(loonie_core STATIC
  src/ast.cpp src/bytecode.cpp src/checker.cpp src/compiler.cpp src/heap.cpp src/lexer.cpp
  src/optimizer.cpp src/parser.cpp src/peephole.cpp src/session.cpp src/source.cpp src/types.cpp
  src/vm.cpp)
target_include_directories(loonie_core PUBLIC src)
if(LOONIE_SWITCH_DISPATCH)
  target_compile_definitions(loonie_core PRIVATE LOONIE_SWITCH_DISPATCH)
endif()

add_executable(loonie src/main.cpp)
target_link_libraries(loonie PRIVATE loonie_core)
