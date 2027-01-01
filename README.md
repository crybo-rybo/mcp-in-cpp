# mcp-in-cpp

[![CI](https://github.com/crybo-rybo/mcp-in-cpp/actions/workflows/ci.yml/badge.svg)](https://github.com/crybo-rybo/mcp-in-cpp/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/crybo-rybo/mcp-in-cpp)](https://github.com/crybo-rybo/mcp-in-cpp/releases/latest)
[![C++26](https://img.shields.io/badge/C%2B%2B-26-blue)](#getting-started)
[![License: MIT](https://img.shields.io/badge/license-MIT-green)](LICENSE)

**Build [Model Context Protocol](https://modelcontextprotocol.io) servers in C++
by writing ordinary functions.**

mcp-in-cpp turns annotated C++ functions into the tools, resources and prompts
that AI applications call. A function's parameters become its input schema, and
its return type becomes its structured output. Arguments arrive already decoded
and validated. You write no macros, no code generators and no JSON Schema.

```cpp
#include <mcp/mcp.hpp>

[[= mcp::tool{"Add two numbers"}]]
int add(int a, int b) {
  return a + b;
}

int main() {
  mcp::Server server{"calculator", "1.0.0"};
  server.add<^^add>();
  return mcp::serve_stdio(server);
}
```

That is a complete MCP server. Build it, and point any MCP host at the binary:

```sh
claude mcp add calculator -- ./calculator
```

Or build and test it locally without an MCP host in
[`examples/calculator/`](examples/calculator/).

## Why mcp-in-cpp

- **Your types are the schema.** Structs, enums, optionals, vectors, maps and
  variants describe themselves, using C++26 static reflection.
- **Bad input never reaches your code.** Types, required fields, ranges,
  multiples, lengths, item and property counts, and `mcp::check` validators run
  before a tool executes (`mcp::pattern` and `mcp::format` are schema metadata
  only). A validation failure goes back to the model as an error it can read
  and correct.
- **Current with the spec.** One server speaks MCP 2026-07-28 (stateless) and
  the 2025-11-25 and 2025-06-18 session revisions, and agrees on a revision
  with each client. Against the pinned
  [conformance suite](https://github.com/modelcontextprotocol/conformance), it
  passes every scored server scenario for 2026-07-28 (37/37) and 2025-11-25
  (30/30), and every non-authorization scored client scenario for both
  revisions; see [Protocol support](#protocol-support) for authorization gaps
  and unscored or untested scenarios.
- **Core protocol features.** Tools, resources and templates, prompts,
  completion, progress, logging, cancellation, form elicitation, sampling,
  roots and resource subscriptions. See [Protocol support](#protocol-support)
  for the full capability table and current exclusions (including OAuth, tasks
  and URL-mode elicitation).
- **No HTTP dependency.** stdio is built in. Streamable HTTP works with
  [cpp-httplib](https://github.com/yhirose/cpp-httplib) through an optional
  header, or with an HTTP server you already have.
- **A typed client as well.** It calls any MCP server, or calls yours through
  the same declarations, with compile-time checked arguments.

## Getting started

You need **GCC 16.2 or newer**, the only compiler with C++26 reflection, and
**CMake 3.30 or newer**. Add the library with `FetchContent`:

```cmake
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
```

Linking `mcp::mcp` turns on C++26 and `-freflection` for your target. Running
`./calculator` on its own waits on `stdin` for JSON-RPC requests (`stdout` is
reserved for the protocol). `GIT_TAG v0.6.0` targets the published `v0.6.0`
release; when working from a checkout of this repository (or before a tag is
published), pass `-DFETCHCONTENT_SOURCE_DIR_MCP-IN-CPP="$PWD"` as shown in
[`examples/calculator/`](examples/calculator/).

Start with [`examples/calculator/`](examples/calculator/) for a complete
standalone CMake project that builds `calculator` and a `check_calculator`
stdio smoke test over CTest, with no model, credentials, MCP host, or
`cpp-httplib` required. It works against a local checkout, an installed package,
or the published release pin, and includes a short in-process loopback
alternative for unit tests or platforms without process launching.

For a full server covering tools, resources, prompts, completion, elicitation,
and Streamable HTTP, see the advanced example in
[`examples/weather.cpp`](examples/weather.cpp).

## Tools

A tool is a function with an `mcp::tool` annotation. Describe and constrain
its parameters where you declare them:

```cpp
enum class Sky { clear, cloudy, rain };

struct Forecast {
  [[= mcp::description{"Degrees Celsius"}]]
  double temperature;

  Sky sky;
};

[[= mcp::tool{"Get the forecast for a city"}]]
mcp::Result<Forecast> forecast(
    [[= mcp::description{"City name"}]] std::string city,
    [[= mcp::range{.min = 1, .max = 7}]] int days = 1) {
  if (city.empty()) {
    return mcp::fail("city must not be empty");
  }
  return Forecast{.temperature = 21.5, .sky = Sky::clear};
}
```

The model sees this input schema, generated at compile time:

```json
{
  "type": "object",
  "properties": {
    "city": { "type": "string", "description": "City name" },
    "days": { "type": "integer", "minimum": 1, "maximum": 7 }
  },
  "required": ["city"],
  "additionalProperties": false
}
```

The result is sent both as text and as structured content that matches the
`Forecast` output schema. `mcp::fail` refuses a call with a message for the
model. A tool can also return `mcp::Content` (text, images, audio, or links to
resources), or nothing at all.

Register a single function with `server.add<^^forecast>()`, or every annotated
function in a namespace with `server.add<^^weather>()`.

### Validation, defaults and optional fields

Decoding enforces types, required fields, `mcp::range`, `mcp::multiple_of`,
`mcp::length`, `mcp::items`, `mcp::properties`, and `mcp::check` /
`mcp::validator` checks before a handler runs. `mcp::pattern` and `mcp::format`
publish JSON Schema metadata without running a regex engine; pair `mcp::pattern`
with `mcp::check` when the server must reject non-matching text:

```cpp
mcp::Status uppercase(const std::string& value) {
  if (value.empty() ||
      value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos) {
    return mcp::fail("use uppercase ASCII letters");
  }
  return {};
}

[[= mcp::tool{"Handle a code"}]]
std::string code(
    [[= mcp::pattern{"^[A-Z]+$"}, = mcp::check<&uppercase>]] std::string value) {
  return value;
}
```

A call with `{"value":"123"}` fails decoding and never enters `code`;
`{"value":"ABC"}` runs normally.

Nullable values, omitted keys, and defaults are distinct in schema-cpp:

```cpp
struct Filter {
  std::string query;                               // key required
  [[= mcp::range{.min = 1}]] int limit{10};        // omitted -> 10
  std::optional<std::string> tag;                  // key required, may be null
  [[= mcp::skip_null]] std::optional<int> offset;  // omitted or null -> nullopt
};
```

- **`std::optional<T>`** requires the key and accepts `null` as `std::nullopt`.
- **`mcp::skip_null`** (on a member or struct) lets callers omit the key or
  pass `null`; both decode to `std::nullopt`.
- **Struct member initializers** (`limit{10}`) make the key optional and supply
  that value when omitted. Passing `{.validate_defaults = true}` to
  `server.add` validates omitted or recovered struct initializers before the
  handler runs (a broken initializer logs on the server and fails the call
  without running the handler).
- **C++ function default arguments** (`int days = 1`) make the parameter
  optional, but reflection cannot inspect C++ default argument expressions.
  `validate_defaults` therefore cannot check them — keep function defaults valid
  (an omitted `int limit = 0` with `mcp::range{.min = 1}` still passes `0` to
  the handler), or take a struct with member initializers when defaults must be
  validated at run time.

### Choose an input schema

With schema-cpp 0.12, a tool can have one default argument, like `days = 1` above.
For several defaults, take a single struct with member initializers. Callers
can then omit any of those fields independently.

For strict tool use with Claude or OpenAI, register with
`mcp::SchemaMode::strict`. Strict mode lists every input field in `required`,
rejects C++ default arguments, and folds bounds and struct member initializers
into descriptions. Schema generation and decoding policy stay separate, so
omitting an initialized struct member still falls back to its C++ initializer
unless you also require every member during decoding:

```cpp
server.add<^^search, mcp::SchemaMode::strict>({.require_all_members = true});
```

With `require_all_members = true`, omitting any declared wire field — including
initialized struct members and `skip_null` optionals — is rejected before the
handler runs (`is a required member`; explicit `null` still satisfies presence
for `std::optional`).

Keep the default mode for tools that use `x-mcp-header` for HTTP routing.
Strict mode moves that keyword into the field description, so clients lose
the instruction to send the header.

### Tell the host what a tool does

Hosts use a title and hints to decide whether to ask the user before they run
a tool:

```cpp
[[= mcp::tool{"Delete a saved forecast"},
  = mcp::tool_info{.title = "Delete forecast", .destructive = true}]]
void forget(std::string city);
```

## Resources

A resource is data that the application can read. A fixed URI serves one
value. A URI template serves a family of values, with each `{variable}` filled
from the parameter of the same name:

```cpp
[[= mcp::resource{.uri = "weather://about"}]]
std::string about();

[[= mcp::resource{.uri = "weather://{city}/alerts"}]]
std::vector<Alert> alerts(std::string city);
```

A `std::string` is sent as text, `std::vector<std::byte>` as binary, and
anything else as JSON. When a resource changes, call
`server.resource_updated("weather://Oslo/alerts")`. That sends a change
notification with the URI (not the new contents) to subscribed clients. A
client receives updates only while it retains the `mcp::Subscription` handle
returned by `subscribe`, and must explicitly call `read` or `read_resource`
after a notification to fetch the updated value.

## Prompts

A prompt is a template that the user picks, such as a slash command. Its
parameters are the prompt's arguments:

```cpp
[[= mcp::prompt{"Plan a trip around the weather"}]]
std::string plan_trip(std::string city, int days = 3) {
  return "Plan " + std::to_string(days) + " days in " + city + ".";
}
```

### Complete arguments as the user types

Name a function that suggests values for a prompt argument or a URI template
variable:

```cpp
std::vector<std::string> city_names(std::string_view typed);

[[= mcp::prompt{"Plan a trip around the weather"}]]
std::string plan_trip([[= mcp::completes{city_names}]] std::string city,
                      int days = 3);
```

A scoped enum parameter suggests its own values without a provider.

## Stateful servers

Annotate member functions in the same way, then add a shared instance. The
class's tools, resources and prompts all work on that one object:

```cpp
class Notes {
public:
  [[= mcp::tool{"Save a note"}]]
  int save(std::string text);

  [[= mcp::resource{.uri = "notes://{id}"}]]
  mcp::Result<std::string> note(int id);

private:
  std::mutex mutex_;
  std::vector<std::string> notes_;
};

server.add(std::make_shared<Notes>());
```

Calls run concurrently, so guard shared state as you would in any server.

## Talk to the client while a tool runs

Ask for any of these by adding a parameter of its type, in any position. The
server supplies them, and they never appear in the input schema.

| Parameter | What it does |
| --- | --- |
| `mcp::Progress` | Reports progress to the client |
| `mcp::Logger` | Sends log messages to the client |
| `std::stop_token` | Stops when the client cancels the call |
| `mcp::Elicitation` | Asks the user a question through a typed form |
| `mcp::Sampling` | Asks the client's model to generate a reply |
| `mcp::Roots` | Lists the directories the client has shared |

```cpp
[[= mcp::tool{"Download the archive for a city"}]]
std::string download(std::string city, mcp::Progress progress, mcp::Logger log) {
  log.info("downloading " + city);
  for (int step = 1; step <= 3; ++step) {
    progress.report(step, 3);
  }
  return "archive of " + city + " is ready";
}
```

Elicitation takes a struct, and the user's answer comes back as that type. Ask
first, return any pending error unchanged, check the answer, and mutate state
only after every required answer has arrived:

```cpp
struct Confirm {
  bool confirm;
};

class Settings {
public:
  [[= mcp::tool{"Make a city the home city"}]]
  mcp::Result<std::string> set_home(std::string city, mcp::Elicitation ask) {
    auto answer = ask.form<Confirm>("Make " + city + " the home city?");
    if (!answer) {
      return std::unexpected(answer.error());
    }
    if (answer->action != mcp::Action::accept || !answer->content->confirm) {
      return std::string{"nothing changed"};
    }
    std::scoped_lock lock{mutex_};
    home_ = city;
    return "home is now " + home_;
  }

private:
  std::mutex mutex_;
  std::string home_;
};
```

Under MCP 2026-07-28 (stateless), an unanswered question returns an internal
pending error. Propagating that error unchanged lets the server answer with
`input_required` and re-enter the handler on the next round with the client's
answer attached, so code before a question runs once per round (twice for a
single-question confirmation). In a 2025-11-25 or 2025-06-18 session the
request waits in place and the handler runs once. Keeping side effects after
the final answer prevents duplicate mutations within one interactive exchange;
independent client retries still need their own duplicate protection.

`mcp::serve_stdio` runs up to 8 requests concurrently by default, so guard
shared server state with synchronization such as `std::mutex`. Pass
`mcp::StdioOptions{.concurrency = 1}` when tools must run one at a time:

```cpp
return mcp::serve_stdio(server, std::cin, std::cout, {.concurrency = 1});
```

`stdout` carries framed JSON-RPC messages for the protocol, so write server
diagnostics to `std::cerr`, never `std::cout` (use `server.log(...)` to
configure where the server's own diagnostic sink writes).

## Serve over HTTP

`mcp::serve_stdio` is all that a server launched by a host needs. The `mcp::mcp`
target has no HTTP dependency; to use the optional cpp-httplib headers
(`<mcp/httplib.hpp>` and `<mcp/httplib_client.hpp>`), supply the tested
`cpp-httplib` release (`v0.65.0`) in your own CMake project and link
`httplib::httplib`:

```cmake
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

target_link_libraries(my_http_app PRIVATE mcp::mcp httplib::httplib)
```

On the server side, check `server.status()` before serving and check `listen`
(or `bind_to_any_port` and `listen_after_bind`) for failures. Keep `server`
alive past `endpoint`, and stop `httplib::Server` (and join its thread, if run
in the background) before destroying `endpoint` and `server`:

```cpp
#include <httplib.h>
#include <mcp/httplib.hpp>
#include <mcp/mcp.hpp>

if (const mcp::Status status = server.status(); !status) {
  std::cerr << status.error().message << '\n';
  return 1;
}

// Lifetime order: server -> endpoint -> http (stop before destroying endpoint).
mcp::HttpEndpoint endpoint{server};
httplib::Server http;
mcp::mount(http, "/mcp", endpoint);
if (!http.listen("127.0.0.1", 8000)) {
  std::cerr << "could not listen on 127.0.0.1:8000\n";
  return 1;
}
```

On the client side, construct `mcp::HttplibClient` before `mcp::connect` so the
adapter outlives `mcp::Client`. Retain the `mcp::Subscription` handle returned
by `subscribe` (destroying it cancels the subscription), and explicitly read the
resource after receiving a change notification:

```cpp
#include <httplib.h>
#include <mcp/httplib_client.hpp>

// Lifetime order: adapter -> client -> subscription (destroyed in reverse).
mcp::HttplibClient adapter;
mcp::Reply<mcp::Client> client =
    mcp::connect("http://127.0.0.1:8000/mcp", adapter,
                 {.name = "my-app", .version = "1.0.0"});
if (!client) {
  return 1;
}

mcp::Reply<mcp::Subscription> watching = client->subscribe(
    "status://message",
    [&](std::string_view uri) {
      // Notifications carry only the URI; read explicitly to fetch new data.
      if (auto latest = client->read<std::string>(uri)) {
        std::cout << "updated: " << *latest << '\n';
      }
    });
if (!watching) {
  return 1;
}
```

`mcp::HttpEndpoint` streams responses with server-sent events and checks `Host`
and `Origin` headers. By default, `mcp::HttpOptions::allowed_hosts` accepts only
`localhost`, `127.0.0.1`, and `[::1]` (blocking DNS rebinding), and
`allowed_origins` permits requests without `Origin` or from an allowed host.
Bind to `127.0.0.1` for local use, or pass custom `mcp::HttpOptions` to
`mcp::HttpEndpoint` when serving another hostname or browser origin.

The CMake snippet above keeps OpenSSL disabled by default for plain HTTP.
Connecting to an `https://` URL with `mcp::HttplibClient` requires `cpp-httplib`
built with TLS support (for example by configuring with
`-DHTTPLIB_REQUIRE_OPENSSL=ON`, which links OpenSSL and defines
`CPPHTTPLIB_OPENSSL_SUPPORT`); without TLS, `https://` requests fail with
`mcp::Fault::transport`. Serving HTTPS requires `httplib::SSLServer` with TLS
enabled in `cpp-httplib`, or a TLS-terminating proxy in front of
`httplib::Server`. To use an HTTP server you already run, pass its requests to
`mcp::HttpEndpoint` yourself.

[`examples/http/`](examples/http/) is a standalone consumer project that builds
against an installed `mcp-in-cpp`, pairs an HTTP server and `mcp::HttplibClient`
on a local port, triggers a resource update via a tool call, and explicitly
re-reads the updated resource. After [installing](#installing) the library to
`"$PWD/build/mcp-prefix"`, build and run it with:

```sh
cmake -S examples/http -B build/http-example \
  -DCMAKE_PREFIX_PATH="$PWD/build/mcp-prefix"
cmake --build build/http-example
./build/http-example/mcp_http_example
```

Pass `-DHTTPLIB_REQUIRE_OPENSSL=ON` to the configure step to build with OpenSSL
TLS support for `https://`.

## Call servers from C++

`mcp::Client` connects to any MCP server, over stdio, over HTTP, or in the same
process for tests. Every call returns `mcp::Reply<T>`, a `std::expected`, so
nothing throws. Check each reply before reading its value, read
`error().message` only on failure, and check `result->is_error` before treating
returned text as success:

```cpp
#include <iostream>
#include <mcp/client.hpp>
#include <vector>

int main() {
  mcp::Reply<mcp::Client> client = mcp::launch(
      {.command = "./weather"},
      {.name = "my-app", .version = "1.0.0"});
  if (!client) {
    std::cerr << client.error().message << '\n';
    return 1;
  }

  mcp::Reply<std::vector<mcp::Tool>> tools = client->list_tools();
  if (!tools) {
    std::cerr << tools.error().message << '\n';
    return 1;
  }

  mcp::Reply<mcp::ToolResult> result =
      client->call_tool("forecast", R"({"city":"Oslo"})");
  if (!result) {
    std::cerr << result.error().message << '\n';
    return 1;
  }
  if (result->is_error) {
    std::cerr << "tool error: " << result->text() << '\n';
    return 1;
  }
  std::cout << result->text() << '\n';
  return 0;
}
```

Raw `call_tool` keeps a tool's `is_error` flag and content blocks intact so a
host can forward the original error payload to a model. Typed `call` turns a
tool refusal (`is_error == true`) into a failed reply with `Fault::tool`, and
an incompatible result into `Fault::mismatch`:

| Input or response | Consumer sees |
| --- | --- |
| Malformed argument JSON | Failed reply with `Fault::protocol` before sending |
| Unknown tool on this server | Failed reply with `Fault::rejected` and code `-32602` |
| Invalid range or `mcp::fail` through `call_tool` | A value with `is_error == true` and explanatory text |
| Tool refusal through typed `call` | Failed reply with `Fault::tool` and the tool's text |
| Result incompatible with the requested C++ type | Failed reply with `Fault::mismatch` |

If the client shares the server's header, it can call tools by declaration.
The compiler checks the tool's name, argument member names and designator
order, compatible member types, and omitting the entire argument object when
parameters are required, and decodes the result into the declared C++ type.
Partial designated initializers keep ordinary C++ aggregate initialization
(for example, `call<^^add>({.a = 4})` sends `b = 0` for a required `int b`,
whereas raw `call_tool("add", R"({"a":4})")` returns `is_error`; enable
`-Wextra` to warn on partial initializers), and defaults still apply for
optional parameters. See [`docs/typed-calls.md`](docs/typed-calls.md) for
field-presence rules, literal string decoding across protocol revisions, and
zero-argument typed calls by name:

```cpp
mcp::Reply<weather::Forecast> forecast =
    client->call<^^weather::forecast>({.city = "Oslo", .days = 3});
if (!forecast) {
  std::cerr << forecast.error().message << '\n';
  return 1;
}

mcp::Reply<mcp::Subscription> watching = client->subscribe<^^weather::alerts>(
    {.city = "Oslo"},
    [](std::string_view uri) { /* read it again */ });
```

### Bind selected tools for schema-cpp

With the open `client` above, give a schema-cpp consumer just the tools it needs.

```cpp
#include <mcp/bind_tools.hpp>
#include <schemacpp/tools.hpp>

auto batch = mcp::bind_tools(
    std::make_shared<mcp::Client>(std::move(*client)),
    {.prefix = "weather__", .allowlist = std::vector<std::string>{"forecast"},
     .call_options = {.timeout = std::chrono::seconds{5}}});
if (!batch) {
  return 1;
}
auto set = schemacpp::ToolSet<>::make(std::move(*batch));
if (!set) {
  return 1;
}
```

The model sees `weather__forecast` with the server's description and input
schema. The handler calls `forecast`. Omitting the optional allowlist exposes
**all** discovered tools. To expose none, pass an empty
`std::vector<std::string>{}`. A bare `{}` leaves the optional unset.

Discovery and calls block. Handlers share ownership of the client. Keep any
borrowed server, streams and callback state alive. The binding adds no retries.
The client can still refresh its tool list and resend once on a header mismatch.

Successful calls return structured JSON when available. Otherwise text blocks
become one newline-separated JSON string, even when the text looks like JSON.
Non-text blocks are skipped, with a fixed notice if those are the only blocks.
An empty result yields `{}`. Tool failures report their text to the model. Client
diagnostics stay in `Error::message` for the host.

## Protocol support

| | |
| --- | --- |
| **Revisions** | 2026-07-28 (stateless), 2025-11-25 and 2025-06-18 (session) |
| **Server** | tools, resources and templates, prompts, completion, subscriptions, progress, logging, cancellation, elicitation (form), sampling, roots |
| **Client** | all of the above, from the other side, plus pagination, timeouts, `x-mcp-header` / `Mcp-Param-*` routing headers and resuming dropped HTTP streams |
| **Transports** | stdio, Streamable HTTP (with server-sent events), in-process |
| **Conformance (`0.2.0-alpha.12`)** | **Scored server:** 37/37 for 2026-07-28, 30/30 for 2025-11-25. **Scored client:** 7/7 non-auth for 2026-07-28, 4/4 non-auth for 2025-11-25; all OAuth (`auth/*`) scenarios (25 in 2026-07-28, 14 in 2025-11-25) are expected failures (401 returns `Fault::unauthorized`). **2025-06-18:** no separate requirements set in the pinned suite; covered by unit tests. |

Unscored conformance scenarios run by [`scripts/conformance.sh`](scripts/conformance.sh):

- **Passing and regression-checked:** `json-schema-2020-12` (server, both
  revisions; exercises `mcp::Server` keyword preservation via
  `Server::add(BoundTool)`), `http-header-validation` (server, 2026-07-28),
  `server-session-lifecycle` (server, 2025-11-25), and
  `json-schema-2020-12-preservation` (client, both revisions).
- **Partially passing / expected failures:** `http-custom-header-server-validation`
  (server, 2026-07-28) exercises a fixture tool annotated with `x-mcp-header`;
  valid Base64 and literal header requests succeed, while rejecting missing or
  malformed `Mcp-Param-*` headers is tracked as an expected failure until
  server-side custom header validation is implemented.
- **Unimplemented or not applicable:** the 10 `tasks-*` extension scenarios
  (2026-07-28 server), the 6 `auth/*` extension scenarios (both client
  revisions), and `server-sse-polling` (2025-11-25 server; reports no priming
  checks when the server answers with JSON instead of an SSE stream).

Not yet supported: OAuth (client and server authorization), tasks
(`io.modelcontextprotocol/tasks`), server-side `Mcp-Param-*` custom header
validation, URL-mode elicitation, and launching a server process on Windows.

## Installing

To build and install only the library (skipping tests, examples, Catch2 and
cpp-httplib), configure with `MCP_BUILD_TESTS=OFF` and
`MCP_BUILD_EXAMPLES=OFF`:

```sh
cmake -S . -B build/lib -DCMAKE_BUILD_TYPE=Release \
  -DMCP_BUILD_TESTS=OFF -DMCP_BUILD_EXAMPLES=OFF
cmake --build build/lib
cmake --install build/lib --prefix "$PWD/build/mcp-prefix"
```

Then configure your project with `-DCMAKE_PREFIX_PATH="$PWD/build/mcp-prefix"`
and use `find_package`:

```cmake
find_package(mcp-in-cpp 0.6 REQUIRED)
target_link_libraries(calculator PRIVATE mcp::mcp)
```

| Header | Gives you |
| --- | --- |
| `<mcp/mcp.hpp>` | The server, stdio, and the HTTP endpoint |
| `<mcp/client.hpp>` | The client, and its stdio and in-process connections |
| `<mcp/bind_tools.hpp>` | Binding discovered client tools into `schemacpp::BoundTool<>` |
| `<mcp/httplib.hpp>` | Serving over cpp-httplib |
| `<mcp/httplib_client.hpp>` | Connecting over cpp-httplib |

Types, constraints and annotations come from
[schema-cpp](https://github.com/crybo-rybo/schema-cpp), and are available under
`mcp::`. Its [guide](https://github.com/crybo-rybo/schema-cpp/blob/v0.12.0/docs/guide.md)
lists every type and annotation that you can use in a tool. It is fetched
automatically unless `find_package` finds an installed schema-cpp 0.12.

mcp-in-cpp is pre-1.0, so a minor release may change the API. See the
[v0.6.0 release notes](docs/release-notes-v0.6.0.md) and
[GitHub releases](https://github.com/crybo-rybo/mcp-in-cpp/releases) for what
changed.

## Developing mcp-in-cpp

```sh
cmake --workflow --preset dev   # build and run the unit tests
scripts/ci.sh                   # everything CI runs, including conformance
scripts/format.sh --fix         # format the sources
```

## License

[MIT](LICENSE)
