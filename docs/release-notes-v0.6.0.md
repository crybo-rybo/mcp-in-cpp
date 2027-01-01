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

- **Bind selected MCP client tools for `schema-cpp` consumers
  (`<mcp/bind_tools.hpp>`).** `mcp::bind_tools(std::shared_ptr<mcp::Client>,
  mcp::BindToolsOptions)` discovers a connected client's tools once (across
  pagination pages) and returns a `std::vector<schemacpp::BoundTool<>>` ready
  for `schemacpp::ToolSet<>::make(...)`. Supports optional exposed-name
  `prefix` (while dispatching under the original server name), optional
  `allowlist` (omit to bind all tools; pass an empty vector to bind none), and
  forwarded `call_options` (timeouts, cancellation, progress). Preserves tool
  descriptions, titles, input/output schemas, and result semantics (structured
  content when present, newline-separated text as a JSON string, `{}` for empty
  results, a fixed notice for non-text-only blocks, tool errors surfaced in
  `model_message`, and client diagnostics kept in `Error::message`). (#54)
- **Installed-package `bind_tools` consumer check.** `tests/install` now
  exercises `<mcp/bind_tools.hpp>` alongside `<mcp/mcp.hpp>` against the
  installed `mcp-in-cpp 0.6` package, and `scripts/install-check.sh` verifies
  `SameMinorVersion` boundaries (`0.6` vs `0.5`).

## Upgrading from 0.5.x

- Update `FetchContent` pins to `GIT_TAG v0.6.0` or installed package lookups
  to `find_package(mcp-in-cpp 0.6 REQUIRED)`.
- Keep `schema-cpp` 0.12 (`v0.12.0` or compatible `0.12.x`); it already
  provides `<schemacpp/bound_tool.hpp>`.

## Requirements

- GCC 16.2 or newer (C++26 reflection)
- CMake 3.30 or newer
- `schema-cpp` 0.12 (fetched automatically unless found by `find_package`)
