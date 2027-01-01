cmake_minimum_required(VERSION 3.30)
project(calculator LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(
  mcp-in-cpp
  GIT_REPOSITORY https://github.com/crybo-rybo/mcp-in-cpp.git
  GIT_TAG v0.6.0
  GIT_SHALLOW TRUE
  FIND_PACKAGE_ARGS 0.6 CONFIG
)
FetchContent_MakeAvailable(mcp-in-cpp)

add_executable(calculator server.cpp)
target_link_libraries(calculator PRIVATE mcp::mcp)

add_executable(check_calculator check.cpp)
target_link_libraries(check_calculator PRIVATE mcp::mcp)

enable_testing()
add_test(NAME calculator.stdio COMMAND check_calculator $<TARGET_FILE:calculator>)
