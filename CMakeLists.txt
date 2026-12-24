cmake_minimum_required(VERSION 3.20)
project(loonie CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(LOONIE_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
option(LOONIE_BREAK_CONTINUE "Run the tests for break and continue (docs/YOUR_TURN.md)" OFF)
option(LOONIE_COMPARE_CONSTANT "Run the tests for JUMP_LT_INT (docs/YOUR_TURN.md)" OFF)
option(LOONIE_SWITCH_DISPATCH "Use a switch in the VM instead of computed goto" OFF)

# Leaving fields out of `{.name = value}` on purpose is common here: they get
# their defaults.
add_compile_options(-Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
if(LOONIE_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

add_library(loonie_core STATIC
  src/ast.cpp src/bytecode.cpp src/checker.cpp src/compiler.cpp src/heap.cpp src/lexer.cpp
  src/optimizer.cpp src/parser.cpp src/peephole.cpp src/runtime_error.cpp src/session.cpp
  src/source.cpp src/types.cpp src/value.cpp src/vm.cpp
  src/ir/dominators.cpp src/ir/ir.cpp src/ir/loops.cpp src/ir/lower.cpp src/ir/print.cpp
  src/ir/verify.cpp
  src/native/arm64.cpp src/native/build.cpp src/native/emit.cpp src/native/intervals.cpp
  src/native/mir.cpp src/native/regalloc.cpp src/native/select.cpp
  src/opt/mem2reg.cpp src/opt/pipeline.cpp src/opt/rewrite.cpp)
target_include_directories(loonie_core PUBLIC src)
if(LOONIE_SWITCH_DISPATCH)
  target_compile_definitions(loonie_core PRIVATE LOONIE_SWITCH_DISPATCH)
endif()

# What `loonie build` links into every program.
add_library(loonie_runtime STATIC
  src/runtime/output.cpp src/runtime/runtime.cpp src/runtime/stack.cpp src/runtime/trace.cpp
  src/runtime_error.cpp src/source.cpp src/value.cpp)
target_include_directories(loonie_runtime PUBLIC src)
# Stack traces and the collector follow the frame pointers.
target_compile_options(loonie_runtime PRIVATE -fno-omit-frame-pointer)

add_executable(loonie src/main.cpp src/native/toolchain.cpp)
target_compile_definitions(loonie PRIVATE LOONIE_CXX="${CMAKE_CXX_COMPILER}"
  $<$<BOOL:${LOONIE_SANITIZE}>:LOONIE_SANITIZED>)
add_dependencies(loonie loonie_runtime)
target_link_libraries(loonie PRIVATE loonie_core)

# --- Tests ---

enable_testing()
find_package(Python3 REQUIRED COMPONENTS Interpreter)

add_executable(unit_tests
  tests/unit/main.cpp tests/unit/lexer_test.cpp tests/unit/parser_test.cpp
  tests/unit/checker_test.cpp tests/unit/optimizer_test.cpp tests/unit/compiler_test.cpp
  tests/unit/heap_test.cpp tests/unit/ir_test.cpp tests/unit/vm_test.cpp tests/unit/your_turn_test.cpp)
target_link_libraries(unit_tests PRIVATE loonie_core)
foreach(stage lexer parser checker optimizer instr compiler peephole heap vm ir)
  add_test(NAME unit.${stage} COMMAND unit_tests ${stage}_)
endforeach()

# Runs one golden program in each of the given modes. It must print the same
# thing in all of them.
function(add_golden_test program)
  cmake_path(GET program STEM name)
  foreach(mode ${ARGN})
    set(flags)
    if(mode MATCHES "^native")
      # Compiled programs, with the IR checked after every pass.
      set(flags --native --verify-ir)
      string(REGEX REPLACE "^native-?" "" mode_flag "${mode}")
    elseif(NOT mode STREQUAL "default")
      set(mode_flag ${mode})
    else()
      set(mode_flag)
    endif()
    if(mode_flag)
      list(APPEND flags --${mode_flag})
    endif()
    add_test(NAME golden.${name}.${mode}
      COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/golden.py
        $<TARGET_FILE:loonie> ${program} ${flags})
  endforeach()
endfunction()

# The native back end writes arm64 code. few-registers leaves the register allocator
# so little that it has to move values to the stack all the time.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
  set(native_modes native native-no-opt native-gc-stress native-few-registers)
endif()

file(GLOB running CONFIGURE_DEPENDS
  tests/golden/programs/*.loonie tests/golden/runtime_errors/*.loonie examples/*.loonie)
foreach(program ${running})
  add_golden_test(${program} default no-opt gc-stress ${native_modes})
endforeach()
file(GLOB rejected CONFIGURE_DEPENDS tests/golden/compile_errors/*.loonie)
foreach(program ${rejected})
  add_golden_test(${program} default)
endforeach()

# Tests for the two features that docs/YOUR_TURN.md leaves open. They are listed
# as disabled until the matching option is turned on.
file(GLOB break_continue CONFIGURE_DEPENDS tests/your_turn/*.loonie)
foreach(program ${break_continue})
  add_golden_test(${program} default no-opt gc-stress)
  if(NOT LOONIE_BREAK_CONTINUE)
    cmake_path(GET program STEM name)
    set_tests_properties(golden.${name}.default golden.${name}.no-opt golden.${name}.gc-stress
      PROPERTIES DISABLED TRUE)
  endif()
endforeach()
add_test(NAME unit.compare_constant COMMAND unit_tests your_turn_compare_)
if(NOT LOONIE_COMPARE_CONSTANT)
  set_tests_properties(unit.compare_constant PROPERTIES DISABLED TRUE)
endif()
