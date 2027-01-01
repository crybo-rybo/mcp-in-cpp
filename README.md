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

## Why mcp-in-cpp

- **Your types are the schema.** Structs, enums, optionals, vectors, maps and
  variants describe themselves, using C++26 static reflection.
- **Bad input never reaches your code.** Ranges, lengths and patterns are
  checked before a tool runs. A violation goes back to the model as an error it
  can read and correct.
- **Current with the spec.** One server speaks MCP 2026-07-28 and the
  2025-11-25 and 2025-06-18 session revisions, and agrees on a revision with
  each client. It passes every scored server scenario of the official
  [conformance suite](https://github.com/modelcontextprotocol/conformance).
- **The whole protocol.** Tools, resources and prompts, as well as completion,
  progress, logging, cancellation, elicitation, sampling, roots and resource
  subscriptions.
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
  GIT_TAG v0.4.1
)
FetchContent_MakeAvailable(mcp-in-cpp)

target_link_libraries(my_server PRIVATE mcp::mcp)
```

Linking `mcp::mcp` turns on C++26 and `-freflection` for your target.
[`examples/weather.cpp`](examples/weather.cpp) is a complete server with tools,
resources, prompts, completion and elicitation, over stdio or HTTP.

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

### Choose an input schema

With schema-cpp 0.12, a tool can have one default argument, like `days = 1` above.
For several defaults, take a single struct with member initializers. Callers
can then omit any of those fields independently.

For strict tool use with Claude or OpenAI, change the calculator's registration
to `server.add<^^add, mcp::SchemaMode::strict>()`. This option was added after
v0.4.1. Strict mode requires every input field and rejects C++ default
arguments. A struct member initializer gives the model a suggested default
in the field description.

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
`server.resource_updated("weather://Oslo/alerts")`, and every client that
subscribed reads it again.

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

Elicitation takes a struct, and the user's answer comes back as that type:

```cpp
struct Confirm {
  bool confirm;
};

[[= mcp::tool{"Make a city the home city"}]]
mcp::Result<std::string> set_home(std::string city, mcp::Elicitation ask) {
  auto answer = ask.form<Confirm>("Make " + city + " the home city?");
  if (!answer) {
    return std::unexpected(answer.error());
  }
  if (answer->action != mcp::Action::accept || !answer->content->confirm) {
    return std::string{"nothing changed"};
  }
  return "home is now " + city;
}
```

## Serve over HTTP

`mcp::serve_stdio` is all that a server launched by a host needs. To serve
remote clients over Streamable HTTP, mount the server's endpoint on a
cpp-httplib server:

```cpp
#include <httplib.h>
#include <mcp/httplib.hpp>

mcp::HttpEndpoint endpoint{server};

httplib::Server http;
mcp::mount(http, "/mcp", endpoint);
http.listen("127.0.0.1", 8000);
```

It streams responses with server-sent events and checks `Host` and `Origin`
headers. To use an HTTP server you
already run, pass its requests to `mcp::HttpEndpoint` yourself.

## Call servers from C++

`mcp::Client` connects to any MCP server, over stdio, over HTTP, or in the same
process for tests. Every call returns `mcp::Reply<T>`, a `std::expected`, so
nothing throws:

```cpp
#include <mcp/client.hpp>

mcp::Reply<mcp::Client> client = mcp::launch(
    {.command = "./weather"},
    {.name = "my-app", .version = "1.0.0"});
if (!client) {
  return 1;
}

mcp::Reply<std::vector<mcp::Tool>> tools = client->list_tools();
mcp::Reply<mcp::ToolResult> result =
    client->call_tool("forecast", R"({"city":"Oslo"})");
std::string text = result->text();  // its text blocks, for a text-only model
```

If the client shares the server's header, it can call tools by declaration.
The arguments are checked at compile time, and the result comes back typed:

```cpp
mcp::Reply<weather::Forecast> forecast =
    client->call<^^weather::forecast>({.city = "Oslo", .days = 3});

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
| **Client** | all of the above, from the other side, plus pagination, timeouts and resuming dropped HTTP streams |
| **Transports** | stdio, Streamable HTTP (with server-sent events), in-process |

Not yet supported: OAuth, URL-mode elicitation, and launching a server
process on Windows.

## Installing

To use an installed copy, build it and use `find_package`:

```sh
cmake --workflow --preset release
cmake --install build/release --prefix /opt/mcp
```

```cmake
find_package(mcp-in-cpp 0.4 REQUIRED)
target_link_libraries(my_server PRIVATE mcp::mcp)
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

mcp-in-cpp is pre-1.0, so a minor release may change the API. The
[release notes](https://github.com/crybo-rybo/mcp-in-cpp/releases) say what
changed.

## Developing mcp-in-cpp

```sh
cmake --workflow --preset dev   # build and run the unit tests
scripts/ci.sh                   # everything CI runs, including conformance
scripts/format.sh --fix         # format the sources
```

## License

[MIT](LICENSE)
