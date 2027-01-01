# Typed client calls

`mcp::Client` offers three ways to call a tool:

- **By shared declaration** — `client->call<^^ns::tool>(...)`, using a header shared with the server.
- **By name with C++ types** — `client->call<Result>("tool", args)` or `client->call<Result>("tool")` when there is no shared header.
- **By name with raw JSON** — `client->call_tool("tool", json)`, returning `mcp::ToolResult` directly (useful for hosts forwarding results to a model).

All three return `mcp::Reply<T>` (`std::expected<T, mcp::ClientError>`). On a typed `call`, a tool's own `isError` reply becomes `mcp::Fault::tool`, a response that cannot decode into `T` becomes `mcp::Fault::mismatch`, invalid local arguments become `mcp::Fault::protocol` (unsent), and JSON-RPC errors such as unknown tools become `mcp::Fault::rejected`.

## What the compiler checks in `call<^^f>(...)`

Declaration-based calls construct an owning C++ aggregate (`schemacpp::arguments_t<^^f, mcp::Context>`) from the function's non-supplied parameters (everything except server-supplied parameters like `mcp::Context`, `mcp::Progress`, `std::stop_token`, `mcp::Elicitation`, `mcp::Sampling`, `mcp::Logger`, and `mcp::Roots`).

The compiler checks **member names**, **designator order**, **compatible types**, and **omitting the entire argument object** when a tool requires arguments. It does **not** reject a partial braced initializer that leaves out an individual required field: C++ aggregate initialization value-initializes omitted members before `call()` runs.

| Call | Behavior |
| --- | --- |
| `client->call<^^add>({.a = 4, .b = 5})` | Compiles and sends `{"a":4,"b":5}`, returning `9`. |
| `client->call<^^add>({.a = 0, .b = 0})` | Compiles and sends `{"a":0,"b":0}`, returning `0`. Valid zero, `false`, empty string `""`, empty container `{}`, and `std::nullopt` values are always preserved. |
| `client->call<^^add>({.c = 4, .b = 5})` | Compile error: unknown member name. |
| `client->call<^^add>({.b = 5, .a = 4})` | Compile error: out-of-order designators. |
| `client->call<^^add>({.a = "four", .b = 5})` | Compile error: incompatible member type. |
| `client->call<^^add>()` | Compile error: deleted overload because `add` requires arguments. |
| `client->call<^^add>({.a = 4})` | Compiles and returns `4`: C++ value-initializes omitted `b` to `0` before encoding (`{"a":4,"b":0}`). GCC warns via `-Wmissing-field-initializers` when `-Wextra` is enabled. |
| `client->call_tool("add", R"({"a":4})")` | Sent as `{"a":4}`; the server rejects it with `is_error == true` and `$.b is a required member`. |
| `client->call<^^forecast>({.city = "Oslo"})` | Compiles and sends `{"city":"Oslo"}`; the server applies the C++ default argument for `days`. |
| `client->call<^^outlook>()` / `client->call<^^outlook>({})` | Compiles and sends `{}`; every parameter is `[[= mcp::skip_null]] std::optional<...>`. |
| `client->call<^^mirror>({.x = 1.0})` | Compiles: `mirror(Point)` takes the user-defined aggregate `Point` directly, and C++ value-initializes `y` to `0.0`. |

### Optional fields, C++ defaults, and `-Wextra`

- **C++ default arguments** (such as `int days = 1`) and **`[[= mcp::skip_null]] std::optional<T>`** parameters are represented as `std::optional<T>` members that omit `null` on encode. Leaving them out omits the JSON key so the server uses its default.
- A plain **`std::optional<T>`** without `mcp::skip_null` or a default argument encodes `null` when disengaged; passing `{.value = std::nullopt}` or `{.value = {}}` explicitly sends `null`.
- Enable **`-Wextra`** (specifically `-Wmissing-field-initializers`) to catch partial braced initializers like `{.a = 4}` at compile time. Because P2996 `std::meta::data_member_options` cannot attach default member initializers to synthesized members, `-Wmissing-field-initializers` also warns when omitting an optional synthesized field; under `-Wextra -Werror`, write `{.city = "Oslo", .days = std::nullopt}`.

### Owning argument semantics and user-defined aggregates

- Every declaration-based call materializes owning values into `schemacpp::arguments_t<^^f, mcp::Context>` in left-to-right initializer order before encoding. Expressions with side effects (`{.a = ++n, .b = ++n}`) send `(1, 2)` rather than `(2, 2)`, and container reallocations in a later initializer (`{.a = v.front(), .b = v.emplace_back(2)}`) cannot dangle an earlier member.
- Single-aggregate tools (such as `Point mirror(Point p)`) accept `const Point&` directly, preserving existing `Point` objects, nested designated initialization, and standard C++ aggregate rules.

### Feasibility evaluation and decision (#42)

We evaluated whether synthesized argument types should reject omitted required fields in partial braced initializers (such as `client->call<^^add>({.a = 4})`) at compile time while preserving owning semantics, designated and nested braced initialization, defaults, annotations, pre-built `schemacpp::arguments_t`, and valid zero/empty values. All candidate mechanisms failed at least one hard requirement:

1. **Owning non-default-constructible wrapper (`Required<T>`) in `schema-cpp` or `mcp-in-cpp`** — rejected:
   - Because `Required<T>` declares constructors (`Required() = delete; Required(T);`), it is **not an aggregate**. On GCC 16, nested designated initializers (`{.point = {.x = 1.0, .y = 2.0}}`) fail with `designated initializers cannot be used with a non-aggregate type`, and container/aggregate braced-init-lists (`{.values = {1, 2, 3}}`, `{.point = {1.0, 2.0}}`) fail conversion.
   - Inside `schema-cpp`, `schemacpp::decode<Args>` value-initializes `Type value = Type();` in `read_in_place`, so non-default-constructible members in `synthesized_arguments` would also break server decoding and `schemacpp::apply` unless `schema-cpp` split decode and call types.
2. **Client-side `const T&` reference-member projection** — rejected:
   - Uninitialized reference members fail compilation in C++ aggregate initialization while preserving nested designated/braced initializers, **but reference members borrow lvalues until encoding**.
   - ASan confirmed a **heap-use-after-free** for `std::vector<int> v{1}; client->call<^^add>({.a = v.front(), .b = v.emplace_back(2)});` when `emplace_back` reallocates `v` while `.a` still holds a reference into the old buffer, and aliasing miscompilation for `{.a = ++n, .b = ++n}` (sending `(2, 2)` instead of `(1, 2)`).
3. **Runtime sentinel checks** (rejecting `0`, `false`, or `""`) — rejected:
   - Once C++ aggregate initialization has run, a zero or empty value is indistinguishable from an explicit valid input; rejecting zero/empty values would break valid calls.
4. **User-defined aggregates** (`Point mirror(Point p)`, or fields inside a nested `Point` parameter):
   - Even if synthesized parameter lists were redesigned, user-defined C++ aggregates remain ordinary aggregates whose omitted members are value-initialized unless callers pass complete initializers or enable `-Wmissing-field-initializers`.

**Decision:** Defer strict per-field presence enforcement for partial braced initializers. Keep owning `schemacpp::arguments_t` semantics, keep the compile-time rejection of missing whole argument objects (`client->call<^^add>()`), recommend `-Wextra` / `-Wmissing-field-initializers` for catching partial initializers in consumer builds, and treat any broader owning argument-type redesign as a separate future decision.

## Typed calls by name (no shared header)

When calling a remote or third-party server without a shared header, `call<Result>(name, ...)` decodes the reply into `Result` (or `void` / `mcp::Content`). Tools that take no arguments can omit the argument object, which sends `{}`:

```cpp
struct ForecastArgs {
  std::string city;
  std::int32_t days{};
};

struct Forecast {
  std::string summary;
  double high{};
};

// No-argument tool by name: sends {}
mcp::Reply<std::int32_t> count = client->call<std::int32_t>("count");
if (!count) {
  // Fault::tool for tool refusals, Fault::mismatch for incompatible results,
  // Fault::rejected for JSON-RPC errors (such as unknown tool).
}

// With CallOptions (no ambiguity with argument objects)
mcp::Reply<std::int32_t> timed =
    client->call<std::int32_t>("count", {.timeout = std::chrono::seconds{5}});

// With an argument object and optional CallOptions
mcp::Reply<Forecast> forecast =
    client->call<Forecast>("forecast", ForecastArgs{.city = "Oslo", .days = 2});
```

## String results across protocol revisions

When a server supplies `structuredContent`, typed calls always prefer it (falling back to unwrapping `{"result": value}` for third-party servers that wrap non-object structured values).

Under protocol revisions before `2026-07-28` (`2025-11-25` and `2025-06-18`), `structuredContent` had to be a JSON object, so a tool returning a plain `std::string` arrives as a single text block with no `structuredContent`. On the wire alone, a text block containing `"abc"` (five characters including quotes) is ambiguous across ecosystems:

- An `mcp-in-cpp` server writes the literal string text (`"abc"`, five characters).
- Some third-party servers serialize the JSON string into the text block (`"abc"` meaning the three-character string `abc`).

To handle both cleanly:

- **Shared declarations (`client->call<^^echo>(...)`) returning `std::string`** prefer `structuredContent` when present and otherwise preserve the single text block **literally**. Quoted strings (`"abc"`, `""`), backslashes, escaped characters, ordinary text, and empty strings round-trip identically under `2026-07-28` and `2025-11-25`.
- **By-name calls (`client->call<std::string>("echo", ...)`)** retain the existing heuristic when `structuredContent` is absent: if the text block parses as a JSON string it is decoded as JSON, and otherwise it is returned verbatim. Callers talking to a third-party server that emits literal quoted text without `structuredContent` can also inspect `call_tool(...)` and read `result->text()` directly.
