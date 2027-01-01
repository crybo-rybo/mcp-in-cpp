# Standalone consumer that builds against an installed mcp-in-cpp package and
# supplies cpp-httplib itself. The base mcp::mcp target has no HTTP dependency.
#
# Install mcp-in-cpp (library only, without Catch2 or cpp-httplib):
#   cmake -S . -B build/lib -DCMAKE_BUILD_TYPE=Release \
#     -DMCP_BUILD_TESTS=OFF -DMCP_BUILD_EXAMPLES=OFF
#   cmake --build build/lib
#   cmake --install build/lib --prefix "$PWD/build/mcp-prefix"
#
# Build and run this example (add -DHTTPLIB_REQUIRE_OPENSSL=ON for HTTPS/TLS):
#   cmake -S examples/http -B build/http-example \
#     -DCMAKE_PREFIX_PATH="$PWD/build/mcp-prefix"
#   cmake --build build/http-example
#   ./build/http-example/mcp_http_example
cmake_minimum_required(VERSION 3.30)
project(mcp-http-example LANGUAGES CXX)

find_package(mcp-in-cpp CONFIG REQUIRED)

# Supply the tested cpp-httplib release in the consumer. Plain HTTP is the
# default; pass -DHTTPLIB_REQUIRE_OPENSSL=ON to enable OpenSSL for https://.
include(FetchContent)
FetchContent_Declare(
  httplib
  GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
  GIT_TAG v0.65.0
  GIT_SHALLOW TRUE
  SYSTEM
  EXCLUDE_FROM_ALL
)
set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE OFF)
set(HTTPLIB_USE_ZLIB_IF_AVAILABLE OFF)
set(HTTPLIB_USE_BROTLI_IF_AVAILABLE OFF)
set(HTTPLIB_USE_ZSTD_IF_AVAILABLE OFF)
FetchContent_MakeAvailable(httplib)

add_executable(mcp_http_example main.cpp)
target_link_libraries(mcp_http_example PRIVATE mcp::mcp httplib::httplib)
