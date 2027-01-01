# mcp-in-cpp 0.5.0

mcp-in-cpp 0.5.0 upgrades its schema engine to `schema-cpp` 0.12.0, ships a
standalone calculator quickstart with a stdio smoke test, and introduces
compile-time and behavioral safeguards that surface common consumer mistakes
immediately.

## Breaking and intentional behavior changes

- **Package minor version bumped to `0.5.0` (`SameMinorVersion`).** Consumers
  requesting `find_package(mcp-in-cpp 0.4 ...)` must update to `0.5`
  (unversioned `find_package(mcp-in-cpp REQUIRED)` remains valid). Existing
  `0.4.x` packages cannot satisfy `0.5`, and `0.5.0` does not satisfy `0.4`.
  (#51)
- **Dependency renamed and upgraded to `schema-cpp` 0.12.0.** The underlying
  library moved from `schemacpp 0.11` (`schemacpp::schemacpp`) to
  `schema-cpp 0.12` (`schema-cpp::schema-cpp`, `find_package(schema-cpp 0.12
  CONFIG)`). With `schema-cpp 0.12`, a tool function may have at most one C++
  default argument; use a single struct parameter with member initializers when
  multiple optional defaults are needed.
- **Temporary servers rejected at borrowing boundaries.** `mcp::connect`,
  `mcp::Connection`, and `mcp::HttpEndpoint` now reject rvalue/temporary
  `mcp::Server` objects at compile time, including chained configuration calls
  on a temporary (for example `mcp::Server{"demo", "1"}.add<^^f>()`). Store
  the server in a named variable that outlives its client, connection, or HTTP
  endpoint. Synchronous `mcp::serve_stdio` remains usable as before. (#40)
- **Empty `Server::add` registrations now fail at compile time.** Explicitly
  adding an unannotated function (`server.add<^^plain>()`) or a namespace with
  no visible `mcp::tool`, `mcp::resource`, or `mcp::prompt` declarations now
  emits a compile-time diagnostic instead of registering zero endpoints.
  Constructing an empty `mcp::Server` and adding endpoints later remains valid,
  as do prompt-only, resource-only, and mixed namespaces containing helper
  functions. (#41)
- **Literal string preservation for declaration-based client calls across
  revisions.** When calling a tool through a shared declaration returning
  `std::string` (`client.call<^^echo>(...)`), a text-only response without
  `structuredContent` (such as under MCP `2025-11-25`) now preserves the
  literal text of a single text block—including surrounding quotes such as
  `"abc"`—matching MCP `2026-07-28`. By-name typed calls
  (`client.call<std::string>("echo", ...)`) keep the existing JSON-string
  decoding heuristic for third-party servers. (#43)

## Added

- **Standalone calculator quickstart (`examples/calculator/`).** A self-contained
  CMake project with a shared declaration header (`calculator.hpp`), server
  (`calculator`), separate checking client (`check_calculator`), and CTest
  stdio smoke test using `mcp::launch`—requiring no model, credentials, MCP
  host, or `cpp-httplib`. Supports local checkouts, isolated
  `find_package(mcp-in-cpp 0.5 CONFIG)`, and published `FetchContent` pins, and
  documents a named-server in-process loopback alternative. (#48)
- **Strict and compact tool schemas (`mcp::SchemaMode`).** `Server::add()`
  accepts `mcp::SchemaMode::standard`, `compact`, or `strict` (for strict tool
  use with Claude or OpenAI), and re-exports `schema-cpp 0.12` annotations and
  options (`SchemaMode`, `EncodeOptions`, `JsonSpelling`, `JsonKind`,
  `literal`, `alias`, `normalize`, `properties`, `skip`, `extra`,
  `description_of`, `naming_rule`) under `mcp::`.
- **Zero-argument typed calls by name.** `client.call<T>("tool_name")` (with
  optional `CallOptions`) calls a no-argument remote tool by name with `{}` and
  reuses standard typed decoding and error mapping. (#47)
- **Standalone HTTP example (`examples/http/`) and minimal install guidance.**
  Documents library-only installation (`MCP_BUILD_TESTS=OFF`,
  `MCP_BUILD_EXAMPLES=OFF`), optional `cpp-httplib` integration, end-to-end
  server/`mcp::HttplibClient` lifetime order, and subscription notification
  followed by explicit re-read. (#49)
- **Downstream package and starter checks in CI.** `scripts/install-check.sh`
  verifies `SameMinorVersion` boundaries (`0.5` vs `0.4`), `tests/install`, and
  `examples/calculator` against both an isolated installed prefix and the local
  checkout, plus an on-demand `--release-pin` mode for post-publish tag
  verification. (#51)

## Documentation and correctness clarifications

- **Declaration-based argument checking and field presence.** Clarifies that
  `client.call<^^fn>({...})` checks the tool name, member names and designator
  order, compatible types, and omitting the entire argument object when
  required, while partial designated initializers keep ordinary C++ aggregate
  initialization (for example, `call<^^add>({.a = 4})` sends `b = 0` for a
  required `int b`, whereas raw JSON `call_tool("add", R"({"a":4})")` returns
  `is_error == true`; defaults still apply). Strict per-field presence
  enforcement is deferred to preserve owning argument semantics; enable
  `-Wextra` (`-Wmissing-field-initializers`) to warn on partial initializers.
  See [`docs/typed-calls.md`](typed-calls.md). (#42)
- **Schema constraints, defaults, and strict decoding.** Clarifies that
  `mcp::pattern` and `mcp::format` are schema metadata while runtime checks use
  `mcp::check<&validator>`, distinguishes `std::optional`, `mcp::skip_null`,
  struct initializers (`validate_defaults`), and C++ function defaults, and
  documents pairing `mcp::SchemaMode::strict` with
  `{.require_all_members = true}` when both schema and decoder should require
  field presence. (#44)
- **Interactive tool re-entry and stdio concurrency.** Documents stateless
  `2026-07-28` handler re-entry vs. session waiting for `mcp::Elicitation` /
  `mcp::Sampling` / `mcp::Roots`, placing side effects after all required
  answers arrive, the 8-worker `mcp::serve_stdio` default,
  `mcp::StdioOptions{.concurrency = 1}`, and keeping `stdout` reserved for
  framed MCP messages. (#45)
- **Client reply and tool error handling.** Updates client examples to check
  every `mcp::Reply<T>` before dereferencing, read `error().message` only on
  failure, and distinguish request-level failures (`Fault::protocol`,
  `Fault::rejected`, `Fault::tool`, `Fault::mismatch`) from raw `call_tool`
  results with `is_error == true`. (#46)
- **Protocol coverage and conformance fixtures.** Qualifies protocol support
  using the capability table and revision notes, and extends conformance
  fixture coverage for JSON Schema 2020-12 and `x-mcp-header` routing where
  supported. (#50)

## Upgrading from 0.4.x

- Update `FetchContent` pins to `GIT_TAG v0.5.0` or installed package lookups
  to `find_package(mcp-in-cpp 0.5 REQUIRED)`.
- If supplying `schema-cpp` yourself, provide `schema-cpp 0.12` (the renamed
  package replacing `schemacpp 0.11`).
- Name any `mcp::Server` passed to `mcp::connect`, `mcp::Connection`, or
  `mcp::HttpEndpoint` so it outlives the borrower.
- Ensure every function or namespace passed to `Server::add` exposes at least
  one visible `mcp::tool`, `mcp::resource`, or `mcp::prompt`.
- If a tool takes more than one C++ default argument, group its parameters into
  a struct with member initializers.
- If a declaration-based `std::string` tool call previously relied on unquoting
  a JSON-looking text-only response under `2025-11-25`, expect the literal text
  instead.

## Requirements

- GCC 16.2 or newer (C++26 reflection)
- CMake 3.30 or newer
- `schema-cpp` 0.12 (fetched automatically unless found by `find_package`)
