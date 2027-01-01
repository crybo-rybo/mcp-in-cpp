# Calculator quickstart

This standalone project builds an MCP server (`calculator`) and a separate
checking client (`check_calculator`) that tests it over stdio. It requires no
model, credentials, external MCP host, or `cpp-httplib`.

## Prerequisites

- **GCC 16.2 or newer** (for C++26 reflection)
- **CMake 3.30 or newer**
- **Git** (when fetching `mcp-in-cpp` or `schema-cpp` via `FetchContent`)
- A platform where `mcp::launch` can spawn a child process (such as Linux or
  macOS; see [In-process loopback](#in-process-loopback) below for unit tests
  or platforms without process launching)

## Build and test from this checkout

When working from a checkout of this repository, point `FetchContent` at the
checkout root so it builds against your local tree:

```sh
cmake -S examples/calculator -B build/calculator \
  -DFETCHCONTENT_SOURCE_DIR_MCP-IN-CPP="$PWD"
cmake --build build/calculator --parallel
ctest --test-dir build/calculator --output-on-failure --no-tests=error -V
```

The CTest command passes the built `calculator` binary path to
`check_calculator`. The client:

1. Launches `calculator` over stdio with `mcp::launch` and lists its tools.
2. Calls `calculator::add` through its shared declaration in
   [`calculator.hpp`](calculator.hpp) and prints `2 + 3 = 5`.
3. Sends a raw JSON request omitting `b` (`{"a":2}`) and verifies that the tool
   returns `is_error == true` with `$.b is a required member`.
4. Sends an unknown tool name and verifies that the request itself fails with
   `mcp::Fault::rejected`.

Only [`server.cpp`](server.cpp) defines `calculator::add` and links it into
`calculator`. [`check.cpp`](check.cpp) compiles against the declaration in
[`calculator.hpp`](calculator.hpp) alone.

### Running `calculator` directly

For a single-configuration build you can also run the client by hand:

```sh
./build/calculator/check_calculator ./build/calculator/calculator
```

Running `./build/calculator/calculator` on its own prints nothing and waits for
input. `mcp::serve_stdio` reads newline-delimited JSON-RPC messages from
`stdin` until EOF and writes protocol responses to `stdout` (press `Ctrl-D` to
stop it). Keep `stdout` reserved for MCP messages and send server diagnostics
to `stderr`.

## Building as a standalone project (published release or installed package)

`CMakeLists.txt` defaults to `GIT_TAG v0.5.0`, which targets the published
`v0.5.0` release tag. In a standalone copy of `examples/calculator/`, configure
directly once `v0.5.0` is published (or pass
`-DFETCHCONTENT_SOURCE_DIR_MCP-IN-CPP=/absolute/path/to/mcp-in-cpp` if using an
unreleased checkout or local edits):

```sh
cmake -S . -B build
cmake --build build --parallel
ctest --test-dir build --output-on-failure --no-tests=error -V
```

To build against an installed `mcp-in-cpp 0.5` package instead of fetching:

```sh
cmake -S . -B build-installed \
  -DCMAKE_PREFIX_PATH=/path/to/prefix \
  -DCMAKE_REQUIRE_FIND_PACKAGE_mcp-in-cpp=ON
cmake --build build-installed --parallel
ctest --test-dir build-installed --output-on-failure --no-tests=error -V
```

Passing `-DCMAKE_REQUIRE_FIND_PACKAGE_mcp-in-cpp=ON` ensures CMake fails
instead of falling back to `FetchContent` if the prefix does not contain
`mcp-in-cpp 0.5`.

## In-process loopback

For unit tests, or on platforms where `mcp::launch` is not available (such as
Windows), connect to a named `mcp::Server` in the same process. Because
[`server.cpp`](server.cpp) already defines `main()` for stdio, put the loopback
program in its own source file (for example `loopback.cpp`) with the handler
definition rather than linking `server.cpp`, and keep the named server alive
past the client:

```cpp
#include "calculator.hpp"

#include <iostream>
#include <mcp/client.hpp>

std::int64_t calculator::add(std::int32_t a, std::int32_t b) {
  return std::int64_t{a} + b;
}

int main() {
  mcp::Server server{"calculator", "1.0.0"};
  server.add<^^calculator>();

  auto client = mcp::connect(server, {.name = "test", .version = "1.0.0"});
  if (!client) {
    std::cerr << client.error().message << '\n';
    return 1;
  }

  auto sum = client->call<^^calculator::add>({.a = 2, .b = 3});
  if (!sum || *sum != 5) {
    std::cerr << (sum ? "unexpected sum" : sum.error().message) << '\n';
    return 1;
  }
  std::cout << "2 + 3 = " << *sum << '\n';
  return 0;
}
```

Add it to `CMakeLists.txt` as a standalone target:

```cmake
add_executable(loopback_calculator loopback.cpp)
target_link_libraries(loopback_calculator PRIVATE mcp::mcp)
```
