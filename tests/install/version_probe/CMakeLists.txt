cmake_minimum_required(VERSION 3.30)
project(mcp-version-probe LANGUAGES CXX)

option(MCP_CHECK_DEPENDENCIES "Verify mcp-in-cpp package dependencies" OFF)

if(NOT DEFINED MCP_REQUESTED_VERSION OR NOT DEFINED MCP_EXPECTED_VERSION OR
   NOT DEFINED MCP_EXPECTED_PREFIX OR NOT DEFINED MCP_EXPECT_FOUND)
  message(
    FATAL_ERROR
    "Set MCP_REQUESTED_VERSION, MCP_EXPECTED_VERSION, MCP_EXPECTED_PREFIX, "
    "and MCP_EXPECT_FOUND."
  )
endif()

find_package(mcp-in-cpp ${MCP_REQUESTED_VERSION} CONFIG QUIET)

if(MCP_EXPECT_FOUND)
  if(NOT mcp-in-cpp_FOUND)
    message(
      FATAL_ERROR
      "Expected mcp-in-cpp ${MCP_REQUESTED_VERSION} (${MCP_EXPECTED_VERSION}) "
      "under ${MCP_EXPECTED_PREFIX}, but find_package did not find it. "
      "Considered versions: ${mcp-in-cpp_CONSIDERED_VERSIONS}; "
      "configs: ${mcp-in-cpp_CONSIDERED_CONFIGS}"
    )
  endif()
  if(NOT mcp-in-cpp_VERSION STREQUAL "${MCP_EXPECTED_VERSION}")
    message(
      FATAL_ERROR
      "Expected mcp-in-cpp version ${MCP_EXPECTED_VERSION}, got ${mcp-in-cpp_VERSION}"
    )
  endif()
  cmake_path(IS_PREFIX MCP_EXPECTED_PREFIX "${mcp-in-cpp_DIR}" mcp_in_prefix)
  if(NOT mcp_in_prefix)
    message(
      FATAL_ERROR
      "Expected mcp-in-cpp_DIR under ${MCP_EXPECTED_PREFIX}, got ${mcp-in-cpp_DIR}"
    )
  endif()
  if(MCP_CHECK_DEPENDENCIES)
    if(NOT schema-cpp_FOUND OR NOT schema-cpp_VERSION MATCHES "^0\\.12\\.")
      message(
        FATAL_ERROR
        "Expected schema-cpp 0.12.x, got found=${schema-cpp_FOUND} "
        "version=${schema-cpp_VERSION}"
      )
    endif()
    cmake_path(IS_PREFIX MCP_EXPECTED_PREFIX "${schema-cpp_DIR}" schema_in_prefix)
    if(NOT schema_in_prefix)
      message(
        FATAL_ERROR
        "Expected schema-cpp_DIR under ${MCP_EXPECTED_PREFIX}, got ${schema-cpp_DIR}"
      )
    endif()
    if(NOT TARGET mcp::mcp OR NOT TARGET schema-cpp::schema-cpp)
      message(FATAL_ERROR "Expected imported targets mcp::mcp and schema-cpp::schema-cpp")
    endif()
    if(TARGET httplib::httplib)
      message(FATAL_ERROR "Unexpected httplib::httplib target in base mcp-in-cpp package")
    endif()
  endif()
else()
  if(mcp-in-cpp_FOUND)
    message(
      FATAL_ERROR
      "Expected find_package(mcp-in-cpp ${MCP_REQUESTED_VERSION}) to reject "
      "${MCP_EXPECTED_VERSION}, but it succeeded with ${mcp-in-cpp_VERSION} "
      "at ${mcp-in-cpp_DIR}"
    )
  endif()
  if(NOT "${MCP_EXPECTED_VERSION}" IN_LIST mcp-in-cpp_CONSIDERED_VERSIONS)
    message(
      FATAL_ERROR
      "Negative version probe did not consider ${MCP_EXPECTED_VERSION} "
      "(considered versions: '${mcp-in-cpp_CONSIDERED_VERSIONS}', "
      "configs: '${mcp-in-cpp_CONSIDERED_CONFIGS}')"
    )
  endif()
  set(saw_prefix FALSE)
  foreach(cfg IN LISTS mcp-in-cpp_CONSIDERED_CONFIGS)
    cmake_path(IS_PREFIX MCP_EXPECTED_PREFIX "${cfg}" cfg_in_prefix)
    if(cfg_in_prefix)
      set(saw_prefix TRUE)
    endif()
  endforeach()
  if(NOT saw_prefix)
    message(
      FATAL_ERROR
      "Negative version probe did not inspect config under ${MCP_EXPECTED_PREFIX} "
      "(configs: '${mcp-in-cpp_CONSIDERED_CONFIGS}')"
    )
  endif()
endif()
