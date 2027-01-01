# mcp-in-cpp 0.6.0

mcp-in-cpp 0.6.0 adds `<mcp/bind_tools.hpp>` to bind discovered MCP client tools
into `schemacpp::BoundTool<>` batches for `schema-cpp` consumers, while keeping
`schema-cpp` 0.12 compatibility.

## Breaking and intentional behavior changes

- **Package minor version bumped to `0.6.0` (`SameMinorVersion`).** Consumers
  requesting `find_package(mcp-in-cpp 0.5 ...)` must update to `0.6`
  (unversioned `find_package(mcp-in-cpp REQUIRED)` remains valid). Existing
  `0.5.x` packages cannot satisfy `0.6`, and `0.6.0` does not satisfy `0.5`.
- **No source-level API breaking changes from `0.5.0`.** Existing `0.5.0`
  server and client code continues to build against `0.6.0` and `schema-cpp`
  0.12.

## Added

- **Bind selected MCP client tools for `schema-cpp` consumers.** Include
  `<mcp/bind_tools.hpp>` and call `mcp::bind_tools` with a shared client.
  It discovers tools across all pages and returns
  `mcp::Reply<std::vector<schemacpp::BoundTool<>>>`. Check the reply before
  passing the batch to `schemacpp::ToolSet<>::make`. Each handler retains
  the client. Keep borrowed servers, streams, and callback state alive. (#54)
- **Select tools and control calls.** Use `mcp::BindToolsOptions::allowlist`
  to select original server names. Omit it to expose all tools or pass an
  empty vector to expose none. A `prefix` changes only the exposed names.
  Discovery and invocation both use `call_options` for timeouts, cancellation,
  and progress.
- **Handle results and errors.** Handlers prefer structured content. Otherwise
  they join text blocks with newlines and return a JSON string. Empty results
  yield `{}`, and non-text content alone yields a fixed notice. Tool errors
  expose their text in `model_message`. Client diagnostics stay in `Error::message`.
- **Installed-package `bind_tools` consumer check.** `tests/install` now
  exercises `<mcp/bind_tools.hpp>` alongside `<mcp/mcp.hpp>` against the
  installed `mcp-in-cpp 0.6` package, and `scripts/install-check.sh` verifies
  `SameMinorVersion` boundaries (`0.6` vs `0.5`).

## Upgrading from 0.5.x

- Update `FetchContent` pins to `GIT_TAG v0.6.0` or installed package lookups
  to `find_package(mcp-in-cpp 0.6 REQUIRED)`.
- Keep `schema-cpp` 0.12 (`v0.12.0` or compatible `0.12.x`). It already
  provides `<schemacpp/bound_tool.hpp>`.

## Requirements

- GCC 16.2 or newer (C++26 reflection)
- CMake 3.30 or newer
- `schema-cpp` 0.12 (fetched automatically unless found by `find_package`)
