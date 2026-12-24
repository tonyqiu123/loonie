cmake_minimum_required(VERSION 3.20)
project(loonie CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(LOONIE_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
option(LOONIE_INCLUSIVE_RANGE "Run the tests for a..=b (docs/YOUR_TURN.md)" OFF)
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
  src/source.cpp src/diagnostics.cpp src/operators.cpp src/runtime_error.cpp src/value.cpp
  src/syntax/lexer.cpp src/syntax/parse_statements.cpp src/syntax/parse_expressions.cpp
  src/check/declarations.cpp src/check/statements.cpp src/check/expressions.cpp
  src/check/calls.cpp src/check/suggest.cpp
  src/types.cpp src/tree.cpp src/optimizer.cpp
  src/bytecode.cpp src/compile/functions.cpp src/compile/statements.cpp
  src/compile/expressions.cpp src/peephole.cpp
  src/heap.cpp src/vm.cpp src/session.cpp)
target_include_directories(loonie_core PUBLIC src)
if(LOONIE_SWITCH_DISPATCH)
  target_compile_definitions(loonie_core PRIVATE LOONIE_SWITCH_DISPATCH)
endif()

add_executable(loonie src/main.cpp)
target_link_libraries(loonie PRIVATE loonie_core)

# --- Tests ---

enable_testing()
find_package(Python3 REQUIRED COMPONENTS Interpreter)

add_executable(unit_tests
  tests/unit/main.cpp tests/unit/diagnostics_test.cpp tests/unit/lexer_test.cpp
  tests/unit/parser_test.cpp
  tests/unit/checker_test.cpp tests/unit/optimizer_test.cpp tests/unit/compiler_test.cpp
  tests/unit/heap_test.cpp tests/unit/vm_test.cpp tests/unit/your_turn_test.cpp)
target_link_libraries(unit_tests PRIVATE loonie_core)
foreach(stage diagnostics lexer parser checker optimizer instr compiler peephole heap vm)
  add_test(NAME unit.${stage} COMMAND unit_tests ${stage}_)
endforeach()

# Runs one golden program in each of the given modes. It must print the same
# thing in all of them.
function(add_golden_test program)
  cmake_path(GET program STEM name)
  foreach(mode ${ARGN})
    set(flags)
    if(NOT mode STREQUAL "default")
      set(flags --${mode})
    endif()
    add_test(NAME golden.${name}.${mode}
      COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/golden.py
        $<TARGET_FILE:loonie> ${program} ${flags})
  endforeach()
endfunction()

file(GLOB running CONFIGURE_DEPENDS
  tests/golden/programs/*.loonie tests/golden/runtime_errors/*.loonie examples/*.loonie)
foreach(program ${running})
  add_golden_test(${program} default no-opt gc-stress)
endforeach()
file(GLOB rejected CONFIGURE_DEPENDS tests/golden/compile_errors/*.loonie)
foreach(program ${rejected})
  add_golden_test(${program} default)
endforeach()

# The benchmarks take too long to run here, but they have to compile.
file(GLOB benchmarks CONFIGURE_DEPENDS bench/*.loonie)
foreach(program ${benchmarks})
  cmake_path(GET program STEM name)
  add_test(NAME bench.${name}.compiles COMMAND loonie --dump-bytecode ${program})
endforeach()

# The examples in the language guide are programs too.
file(GLOB guides CONFIGURE_DEPENDS docs/language/*.md)
list(FILTER guides EXCLUDE REGEX "README.md$")
foreach(guide ${guides})
  cmake_path(GET guide STEM name)
  foreach(mode default no-opt gc-stress)
    set(flags)
    if(NOT mode STREQUAL "default")
      set(flags --${mode})
    endif()
    add_test(NAME guide.${name}.${mode}
      COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/guide.py
        $<TARGET_FILE:loonie> ${guide} ${flags})
  endforeach()
endforeach()

# Tests for the two features that docs/YOUR_TURN.md leaves open. They are listed
# as disabled until the matching option is turned on.
file(GLOB open_programs CONFIGURE_DEPENDS tests/your_turn/*.loonie)
foreach(program ${open_programs})
  add_golden_test(${program} default no-opt gc-stress)
  if(NOT LOONIE_INCLUSIVE_RANGE)
    cmake_path(GET program STEM name)
    set_tests_properties(golden.${name}.default golden.${name}.no-opt golden.${name}.gc-stress
      PROPERTIES DISABLED TRUE)
  endif()
endforeach()
add_test(NAME unit.compare_constant COMMAND unit_tests your_turn_compare_)
if(NOT LOONIE_COMPARE_CONSTANT)
  set_tests_properties(unit.compare_constant PROPERTIES DISABLED TRUE)
endif()
