# cmake -DCXX_COMPILER=... -DSOURCE_FILE=... -DINCLUDE_DIRS=...
#       -P expect_compile_failure.cmake
#
# Passes when SOURCE_FILE fails to compile with a diagnostic containing every
# `// EXPECT: <substring>` directive at the top of the file. -fsyntax-only
# still instantiates templates and constant-evaluates, so reflection and
# deleted-overload diagnostics fire without emitting an object file.
file(READ "${SOURCE_FILE}" source_content)
string(REPLACE "\r\n" "\n" source_content "${source_content}")
string(REPLACE "\r" "\n" source_content "${source_content}")

# Encode semicolons before splitting lines so CMake list iteration preserves
# literal `;` inside `// EXPECT:` directives, and store each expectation in its
# own variable rather than a semicolon-delimited list.
set(semicolon_placeholder "__MCP_CMAKE_SEMICOLON__")
string(REPLACE ";" "${semicolon_placeholder}" encoded_content "${source_content}")
string(REPLACE "\n" ";" encoded_lines "${encoded_content}")

set(expected_count 0)
foreach(encoded_line IN LISTS encoded_lines)
  if(encoded_line MATCHES "^// EXPECT: (.+)$")
    string(REPLACE "${semicolon_placeholder}" ";" expected "${CMAKE_MATCH_1}")
    set("expected_${expected_count}" "${expected}")
    math(EXPR expected_count "${expected_count} + 1")
  endif()
endforeach()

if(expected_count EQUAL 0)
  message(
    FATAL_ERROR
    "Missing '// EXPECT: <substring>' directive in ${SOURCE_FILE}"
  )
endif()

set(include_flags "")
if(DEFINED INCLUDE_DIRS)
  list(REMOVE_DUPLICATES INCLUDE_DIRS)
  foreach(dir IN LISTS INCLUDE_DIRS)
    if(NOT dir STREQUAL "")
      list(APPEND include_flags "-I${dir}")
    endif()
  endforeach()
endif()

execute_process(
  COMMAND
    "${CXX_COMPILER}" -std=c++26 -freflection ${include_flags} -fsyntax-only
    "${SOURCE_FILE}"
  RESULT_VARIABLE compile_result
  OUTPUT_VARIABLE compiler_stdout
  ERROR_VARIABLE compiler_stderr
)

set(compiler_output "${compiler_stdout}\n${compiler_stderr}")

if(compile_result EQUAL 0)
  message(
    FATAL_ERROR
    "Expected compilation to fail, but it succeeded for ${SOURCE_FILE}"
  )
endif()

math(EXPR last_expected "${expected_count} - 1")
foreach(index RANGE 0 ${last_expected})
  set(expected "${expected_${index}}")
  string(FIND "${compiler_output}" "${expected}" substring_position)
  if(substring_position EQUAL -1)
    message(
      FATAL_ERROR
      "Compilation failed without the expected diagnostic substring.\n"
      "Source: ${SOURCE_FILE}\n"
      "Expected: ${expected}\n"
      "Compiler output:\n${compiler_output}"
    )
  endif()
endforeach()
