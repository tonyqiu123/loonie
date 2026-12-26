cmake_minimum_required(VERSION 3.20)
project(loonie VERSION 0.8.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(LOONIE_SANITIZE "Build with AddressSanitizer and UBSan" OFF)
option(LOONIE_COVERAGE "Count which lines run (needs Clang)" OFF)
set(LOONIE_LINKER "${CMAKE_CXX_COMPILER}" CACHE STRING
  "The compiler that `loonie build` calls to link. Releases use c++, whatever that is there")
option(LOONIE_INCLUSIVE_RANGE "Run the tests for a..=b (docs/YOUR_TURN.md)" OFF)
option(LOONIE_COMPARE_CONSTANT "Run the tests for JUMP_LT_INT (docs/YOUR_TURN.md)" OFF)
option(LOONIE_SWITCH_DISPATCH "Use a switch in the VM instead of computed goto" OFF)
if(EMSCRIPTEN)
  # WebAssembly has no computed goto. The compiler would turn it into a slower switch.
  set(LOONIE_SWITCH_DISPATCH ON)
  add_compile_options(-fwasm-exceptions)
  add_link_options(-fwasm-exceptions)
endif()

# Leaving fields out of `{.name = value}` on purpose is common here: they get
# their defaults.
add_compile_options(-Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers)
if(LOONIE_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()
if(LOONIE_COVERAGE)
  add_compile_options(-fprofile-instr-generate -fcoverage-mapping)
  add_link_options(-fprofile-instr-generate)
endif()

# The standard library is Loonie code that is part of the program.
file(GLOB_RECURSE standard_files CONFIGURE_DEPENDS std/*.loonie)
foreach(file ${standard_files})
  cmake_path(RELATIVE_PATH file BASE_DIRECTORY ${PROJECT_SOURCE_DIR}/std OUTPUT_VARIABLE name)
  cmake_path(REMOVE_EXTENSION name)
  file(READ ${file} text)
  string(APPEND LOONIE_STANDARD_FILES "    {\"${name}\", R\"loonie(${text})loonie\"},\n")
endforeach()
configure_file(src/standard_library.cpp.in standard_library.cpp @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${standard_files})

add_library(loonie_core STATIC
  src/source.cpp src/diagnostics.cpp src/operators.cpp src/runtime_error.cpp src/value.cpp
  src/syntax/lexer.cpp src/syntax/parse_statements.cpp src/syntax/parse_expressions.cpp
  src/syntax/parse_match.cpp src/syntax/parse_declarations.cpp
  src/syntax/parse_types.cpp src/syntax/dump.cpp
  src/check/declarations.cpp src/check/statements.cpp src/check/expressions.cpp
  src/check/assertions.cpp src/check/assignment.cpp src/check/calls.cpp src/check/containers.cpp
  src/check/generics.cpp src/check/suggest.cpp src/check/uses.cpp
  src/check/types.cpp src/check/methods.cpp src/check/inference.cpp src/check/patterns.cpp src/check/match.cpp
  src/check/decision.cpp src/check/lower_match.cpp src/check/interfaces.cpp
  src/check/operators.cpp src/check/branches.cpp src/check/privacy.cpp
  src/check/imports.cpp src/modules.cpp ${CMAKE_CURRENT_BINARY_DIR}/standard_library.cpp
  src/types.cpp src/tree.cpp src/optimizer.cpp
  src/bytecode.cpp src/bytecode_file.cpp src/compile/functions.cpp src/compile/statements.cpp
  src/compile/expressions.cpp src/peephole.cpp
  src/blocks.cpp src/heap.cpp src/huge_pages.cpp src/library.cpp src/library_io.cpp src/vm.cpp
  src/session.cpp
  src/ir/dominators.cpp src/ir/ir.cpp src/ir/loops.cpp src/ir/lower.cpp src/ir/print.cpp
  src/ir/verify.cpp
  src/native/arm64.cpp src/native/build.cpp src/native/coalesce.cpp src/native/dead_moves.cpp
  src/native/debug.cpp src/native/debug_types.cpp src/native/dwarf.cpp src/native/early_exit.cpp
  src/native/emit.cpp src/native/emitter.cpp src/native/intervals.cpp src/native/mir.cpp
  src/native/regalloc.cpp src/native/select.cpp src/native/x64.cpp
  src/native/x64_length.cpp src/native/x64_places.cpp
  src/opt/candidate.cpp src/opt/cfg.cpp src/opt/checks.cpp src/opt/counts.cpp src/opt/dce.cpp
  src/opt/early_work.cpp src/opt/equality.cpp
  src/opt/evaluate.cpp src/opt/facts.cpp src/opt/fast_loop.cpp
  src/opt/gvn.cpp src/opt/inline.cpp src/opt/last_round.cpp src/opt/lengths.cpp
  src/opt/licm.cpp src/opt/mem2reg.cpp
  src/opt/memory.cpp src/opt/names.cpp src/opt/nulls.cpp src/opt/pipeline.cpp src/opt/recursion.cpp src/opt/rewrite.cpp
  src/opt/pairs.cpp src/opt/room.cpp src/opt/rotation.cpp src/opt/scalars.cpp src/opt/sccp.cpp
  src/opt/selects.cpp
  src/opt/simplify.cpp src/opt/strength.cpp src/opt/strings.cpp src/opt/threading.cpp
  src/opt/vectors.cpp)
target_include_directories(loonie_core PUBLIC src)
if(NOT EMSCRIPTEN)
  # Compares the object layout with the one that native code relies on. In the web page
  # pointers have 32 bits, and native code is only shown there.
  target_sources(loonie_core PRIVATE src/native/layout.cpp)
endif()
if(LOONIE_SWITCH_DISPATCH)
  target_compile_definitions(loonie_core PRIVATE LOONIE_SWITCH_DISPATCH)
endif()

add_library(loonie_tools STATIC
  tools/commands.cpp tools/doc.cpp tools/explain.cpp tools/explain_native.cpp
  tools/fmt_command.cpp tools/format.cpp tools/json.cpp tools/register_use.cpp
  tools/stage.cpp tools/test_command.cpp tools/walk.cpp
  tools/lsp/analysis.cpp tools/lsp/completion.cpp tools/lsp/connection.cpp
  tools/lsp/document.cpp tools/lsp/lsp_command.cpp tools/lsp/outline.cpp
  tools/lsp/positions.cpp tools/lsp/rename.cpp tools/lsp/server.cpp tools/lsp/uri.cpp
  tools/lsp/workspace.cpp)
target_include_directories(loonie_tools PUBLIC tools)
target_compile_definitions(loonie_tools PRIVATE LOONIE_VERSION="${PROJECT_VERSION}")
target_link_libraries(loonie_tools PUBLIC loonie_core)

if(EMSCRIPTEN)
  # The compiler for the web page. The page loads it as a JavaScript module.
  add_executable(loonie_web web/wasm.cpp)
  target_link_libraries(loonie_web PRIVATE loonie_tools)
  target_compile_options(loonie_web PRIVATE -Wno-dollar-in-identifier-extension)
  # The stack has to be large enough for everything that the checker calls too deep.
  target_link_options(loonie_web PRIVATE -O3 -sMODULARIZE -sEXPORT_ES6 -sALLOW_MEMORY_GROWTH
    -sSTACK_SIZE=4MB -sENVIRONMENT=web,worker,node -sEXPORTED_RUNTIME_METHODS=ccall)
  set_target_properties(loonie_web PROPERTIES OUTPUT_NAME loonie)
  return()
endif()

# What `loonie build` links into every program.
add_library(loonie_runtime STATIC
  src/runtime/library.cpp src/runtime/objects.cpp src/runtime/output.cpp src/runtime/runtime.cpp
  src/runtime/stack.cpp src/runtime/trace.cpp src/library.cpp src/library_io.cpp
  src/diagnostics.cpp src/blocks.cpp src/heap.cpp src/huge_pages.cpp src/runtime_error.cpp
  src/source.cpp src/types.cpp src/value.cpp)
target_include_directories(loonie_runtime PUBLIC src)
# Stack traces and the collector follow the frame pointers.
target_compile_options(loonie_runtime PRIVATE -fno-omit-frame-pointer)

add_executable(loonie src/main.cpp src/native/toolchain.cpp)
target_compile_definitions(loonie PRIVATE LOONIE_CXX="${LOONIE_LINKER}"
  $<$<BOOL:${LOONIE_SANITIZE}>:LOONIE_SANITIZED> $<$<BOOL:${LOONIE_COVERAGE}>:LOONIE_COVERAGE>)
add_dependencies(loonie loonie_runtime)
target_link_libraries(loonie PRIVATE loonie_tools)
# The compiler looks for its library in ../lib.
install(TARGETS loonie loonie_runtime)

# --- Tests ---

enable_testing()
find_package(Python3 REQUIRED COMPONENTS Interpreter)

file(GLOB unit_test_files CONFIGURE_DEPENDS tests/unit/*.cpp)
add_executable(unit_tests ${unit_test_files})
target_link_libraries(unit_tests PRIVATE loonie_tools)
# One entry for each first word of a name, as in TEST(lexer_numbers). They are read from the
# files, because a word that is missing in a list by hand would be tests that never run.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${unit_test_files})
set(stages)
foreach(file ${unit_test_files})
  file(STRINGS ${file} tests REGEX "^TEST\\(")
  foreach(test ${tests})
    string(REGEX REPLACE "^TEST\\(([a-z0-9]+)_.*" "\\1" stage "${test}")
    list(APPEND stages ${stage})
  endforeach()
endforeach()
list(REMOVE_DUPLICATES stages)
list(REMOVE_ITEM stages your)  # the exercises of docs/YOUR_TURN.md, see below
foreach(stage ${stages})
  add_test(NAME unit.${stage} COMMAND unit_tests ${stage}_)
endforeach()

# --- The commands ---

add_test(NAME commands.programs
  COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/programs.py)
add_test(NAME commands.fmt
  COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/fmt.py $<TARGET_FILE:loonie> --seconds 2)
add_test(NAME commands.test
  COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/test_command.py $<TARGET_FILE:loonie>)
add_test(NAME commands.lsp
  COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/lsp.py $<TARGET_FILE:loonie>)

# The options of the compiler for a test mode such as "gc-stress" or "native-no-opt".
function(mode_flags mode result)
  set(flags)
  if(mode MATCHES "^native")
    # Compiled programs, with the IR checked after every pass.
    set(flags --native --verify-ir)
    string(REGEX REPLACE "^native-?" "" mode "${mode}")
  elseif(mode STREQUAL "default")
    set(mode "")
  endif()
  if(mode STREQUAL "debug")
    # Every variable has a place in the stack frame. The collector has to know them.
    list(APPEND flags -g --no-opt --gc-stress)
  elseif(mode)
    list(APPEND flags --${mode})
  endif()
  set(${result} ${flags} PARENT_SCOPE)
endfunction()

# Runs one golden program in each of the given modes. It must print the same
# thing in all of them.
function(add_golden_test program)
  cmake_path(GET program STEM name)
  foreach(mode ${ARGN})
    mode_flags(${mode} flags)
    add_test(NAME golden.${name}.${mode}
      COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/golden.py
        $<TARGET_FILE:loonie> ${program} ${flags})
  endforeach()
endfunction()

# Compiled programs. few-registers leaves the register allocator
# so little that it has to move values to the stack all the time.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64|x86_64|AMD64")
  set(native_modes native native-no-opt native-gc-stress native-few-registers)
  set(debug_mode native-debug)
endif()

file(GLOB running CONFIGURE_DEPENDS
  tests/golden/programs/*.loonie tests/golden/runtime_errors/*.loonie examples/*.loonie)
foreach(program ${running})
  add_golden_test(${program} default no-opt gc-stress saved ${native_modes} ${debug_mode})
endforeach()
file(GLOB rejected CONFIGURE_DEPENDS tests/golden/compile_errors/*.loonie)
foreach(program ${rejected})
  add_golden_test(${program} default)
endforeach()

# Random matches, compared with a second implementation of what they mean.
add_test(NAME match.oracle COMMAND Python3::Interpreter
  ${PROJECT_SOURCE_DIR}/tests/match_oracle.py $<TARGET_FILE:loonie> --programs 100)

# The compiler that is written in Loonie, compared with the one in C++. Two modes take every
# file of the repository, which is about a minute each, and the others a part of them.
# Sanitizers and counters look at the VM, which has seen most after a few files, and make it
# many times slower.
foreach(mode default no-opt gc-stress ${native_modes})
  set(port_files --every 4 --damaged 50)
  if(mode MATCHES "^(default|native)$")
    set(port_files --damaged 200 --generated 50)
  elseif(NOT mode MATCHES "gc-stress")  # generated programs are too long for a stress mode
    list(APPEND port_files --generated 10)
  endif()
  if(LOONIE_SANITIZE OR LOONIE_COVERAGE)
    if(mode MATCHES "gc-stress|no-opt|few-registers")
      continue()
    endif()
    set(port_files --every 24 --damaged 10 --generated 5)
  endif()
  mode_flags(${mode} flags)
  add_test(NAME selfhost.${mode} COMMAND Python3::Interpreter
    ${PROJECT_SOURCE_DIR}/tests/selfhost.py $<TARGET_FILE:loonie> ${port_files} ${flags})
endforeach()
add_test(NAME selfhost.bootstrap COMMAND Python3::Interpreter
  ${PROJECT_SOURCE_DIR}/tests/bootstrap.py $<TARGET_FILE:loonie>)

if(native_modes)
  add_test(NAME commands.native COMMAND Python3::Interpreter
    ${PROJECT_SOURCE_DIR}/tests/native_command.py $<TARGET_FILE:loonie>)
  add_test(NAME commands.debug_info COMMAND Python3::Interpreter
    ${PROJECT_SOURCE_DIR}/tests/debug_info.py $<TARGET_FILE:loonie>)
endif()

# The benchmarks take too long to run here, but they have to compile.
file(GLOB benchmarks CONFIGURE_DEPENDS bench/*.loonie bench/kinds/*.loonie)
foreach(program ${benchmarks})
  cmake_path(GET program STEM name)
  add_test(NAME bench.${name}.compiles COMMAND loonie --dump-bytecode ${program})
endforeach()
# The shortest one runs once at each place, to see that the runner works and that all languages
# agree. With the sanitizers it would take long and test nothing more.
if(native_modes AND NOT LOONIE_SANITIZE)
  add_test(NAME bench.runner COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/bench/run.py
    --loonie $<TARGET_FILE:loonie> --rounds 1 --only fib)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    file(GLOB examples CONFIGURE_DEPENDS examples/*.loonie)
    add_test(NAME native.x64_places COMMAND Python3::Interpreter
      ${PROJECT_SOURCE_DIR}/tests/x64_places.py $<TARGET_FILE:loonie> ${benchmarks} ${examples})
  endif()
endif()

# The examples in the language guide are programs too.
file(GLOB guides CONFIGURE_DEPENDS docs/language/*.md)
list(FILTER guides EXCLUDE REGEX "README.md$")
list(APPEND guides ${PROJECT_SOURCE_DIR}/README.md)
foreach(guide ${guides})
  cmake_path(GET guide STEM name)
  foreach(mode default no-opt gc-stress ${native_modes})
    mode_flags(${mode} flags)
    add_test(NAME guide.${name}.${mode}
      COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/guide.py
        $<TARGET_FILE:loonie> ${guide} ${flags})
  endforeach()
endforeach()

# The programs of this repository are formatted. What the compiler must reject is not, because
# the formatter needs valid syntax.
add_test(NAME commands.fmt.repository COMMAND loonie fmt --check examples bench std web/examples
  selfhost tests/golden/programs tests/golden/runtime_errors
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})

# Links from the documentation into the code, the dumps that it shows, and the error codes.
add_test(NAME docs.references COMMAND Python3::Interpreter
  ${PROJECT_SOURCE_DIR}/docs/check_refs.py $<TARGET_FILE:loonie>)

# Tests for the two features that docs/YOUR_TURN.md leaves open. They are listed
# as disabled until the matching option is turned on.
set(open ${PROJECT_SOURCE_DIR}/tests/your_turn)
add_golden_test(${open}/inclusive_range.loonie default no-opt gc-stress ${native_modes})
add_golden_test(${open}/inclusive_range_type.loonie default)
if(NOT LOONIE_INCLUSIVE_RANGE)
  foreach(mode default no-opt gc-stress ${native_modes})
    set_tests_properties(golden.inclusive_range.${mode} PROPERTIES DISABLED TRUE)
  endforeach()
  set_tests_properties(golden.inclusive_range_type.default PROPERTIES DISABLED TRUE)
endif()
add_test(NAME unit.compare_constant COMMAND unit_tests your_turn_compare_)
if(NOT LOONIE_COMPARE_CONSTANT)
  set_tests_properties(unit.compare_constant PROPERTIES DISABLED TRUE)
endif()
