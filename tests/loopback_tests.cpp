// A client and a server in one process, through the loopback channel: the
// client's view of the server's tools, in both eras.
#include "support.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <future>
#include <mcp/client.hpp>
#include <mcp/mcp.hpp>
#include <meta>
#include <mutex>
#include <optional>
#include <semaphore>
#include <stop_token>
#include <string>
#include <variant>
#include <vector>

using namespace std::chrono_literals;

namespace zoo {

struct Forecast {
  std::string summary;
  double high{};
};

[[= mcp::tool{"Get the forecast for a city"}]] inline Forecast
    forecast(std::string city,
             [[= mcp::range{.min = 1, .max = 7}]] std::int32_t days = 1) {
  return {.summary = city + " for " + std::to_string(days) + " days", .high = 21.5};
}

[[= mcp::tool{"List the cities"}]] inline std::vector<std::string> cities() {
  return {"Lima", "Oslo"};
}

[[= mcp::tool{"Give the outlook for a city"}]] inline std::string
    outlook([[= mcp::skip_null]] std::optional<std::string> city,
            [[= mcp::skip_null]] std::optional<std::int32_t> days) {
  return city.value_or("Oslo") + " for " + std::to_string(days.value_or(2)) + " days";
}

struct Window {
  std::int32_t days{3};
};

[[= mcp::tool{"Measure a window of days"}]] inline std::int32_t
    width(const Window window) {
  return window.days;
}

[[= mcp::tool{"Count to three"}]] inline std::int32_t three(mcp::Progress progress) {
  for (std::int32_t step = 1; step <= 3; ++step) {
    progress.report(step, 3);
  }
  return 3;
}

[[= mcp::tool{"Describe a picture"}]] inline mcp::Content picture() {
  constexpr std::array<std::byte, 3> pixels{std::byte{1}, std::byte{2}, std::byte{3}};
  return {mcp::TextContent{.text = "a cat"}, mcp::image(pixels, "image/png")};
}

// Released by wait_for_cancel when it starts, and when it sees its stop.
inline std::counting_semaphore<> started{0};
inline std::counting_semaphore<> stopped{0};

[[= mcp::tool{"Wait until the call is cancelled"}]] inline std::string
    wait_for_cancel(std::stop_token stop) {
  started.release();
  std::mutex mutex;
  std::condition_variable_any never;
  std::unique_lock lock{mutex};
  never.wait_for(lock, stop, std::chrono::seconds{10}, [] { return false; });
  if (stop.stop_requested()) {
    stopped.release();
    return "cancelled";
  }
  return "not cancelled";
}

// How many calls of meet have come, and how many each waits for.
inline std::mutex meeting;
inline std::condition_variable met;
inline int arrived{0};
inline int expected{0};

[[= mcp::tool{"Wait until every caller has come"}]] inline std::string meet() {
  std::unique_lock lock{meeting};
  ++arrived;
  met.notify_all();
  const bool together =
      met.wait_for(lock, std::chrono::seconds{10}, [] { return arrived >= expected; });
  return together ? "together" : "alone";
}

[[= mcp::tool{"Echo a string"}]] inline std::string echo(std::string value) {
  return value;
}

[[= mcp::tool{"Echo a string as a Result"}]] inline mcp::Result<std::string>
    echo_result(std::string value) {
  return value;
}

[[= mcp::tool{"Sum numbers with an offset"}]] inline std::int32_t
    sum(std::vector<std::int32_t> values, std::int32_t offset) {
  std::int32_t total = offset;
  for (const std::int32_t value : values) {
    total += value;
  }
  return total;
}

[[= mcp::tool{"Scale a point"}]] inline sample::Point scale(sample::Point point,
                                                            std::int32_t factor) {
  return {.x = point.x * factor, .y = point.y * factor};
}

[[= mcp::tool{"Negate a boolean"}]] inline bool negate(bool flag) { return !flag; }

[[= mcp::tool{"Describe an optional integer"}]] inline std::string
    describe_nullable(std::optional<std::int32_t> value) {
  return value.has_value() ? std::to_string(*value) : "null";
}

[[= mcp::tool{"Format two integers"}]] inline std::string pair_text(std::int32_t a,
                                                                    std::int32_t b) {
  return std::to_string(a) + "," + std::to_string(b);
}

[[= mcp::tool{"Join two strings"}]] inline std::string join_pair(std::string first,
                                                                 std::string second) {
  return first + ":" + second;
}

struct Counter {
  [[= mcp::tool{"Add two integers"}]] std::int32_t add(std::int32_t a,
                                                       std::int32_t b) const {
    return a + b;
  }
};

} // namespace zoo

// A declaration alone, which no server here offers.
namespace unsent {

struct Window {
  std::int32_t days{3};
};

[[= mcp::tool{"Measure a span"}]] std::int32_t span(Window window = {.days = 5});

// A function that is not a tool.
std::int32_t untooled(std::int32_t days);

} // namespace unsent

namespace {

// Whether a tool's typed call compiles without its arguments: with nothing,
// with the call's options alone, and with an empty argument list.
template <std::meta::info Function>
concept called_bare = requires(mcp::Client& client) { client.call<Function>(); };
template <std::meta::info Function>
concept called_with_options =
    requires(mcp::Client& client, const mcp::CallOptions& options) {
      client.call<Function>(options);
    };
template <std::meta::info Function>
concept called_braced = requires(mcp::Client& client, const mcp::CallOptions& options) {
  client.call<Function>({});
  client.call<Function>({}, options);
};

static_assert(called_bare<^^zoo::cities> && called_with_options<^^zoo::cities> &&
              called_braced<^^zoo::cities>);
// Parameters that the server supplies, and those with a default argument, are
// not the caller's to give.
static_assert(called_bare<^^zoo::wait_for_cancel> && called_bare<^^zoo::three> &&
              called_bare<^^sample::revision>);
static_assert(called_bare<^^sample::greet> && called_with_options<^^zoo::outlook> &&
              called_bare<^^zoo::width>);
// A tool that requires an argument needs it.
static_assert(!called_bare<^^sample::add> && !called_with_options<^^sample::add>);
static_assert(!called_bare<^^zoo::forecast> && !called_with_options<^^zoo::forecast>);
static_assert(!called_bare<^^sample::count> && !called_with_options<^^sample::count>);
// So does one whose lone aggregate parameter has a default argument, which the
// server never uses.
static_assert(!called_bare<^^unsent::span> && !called_with_options<^^unsent::span> &&
              called_braced<^^unsent::span>);
// A function that is not a tool picks the overload that reports it, not the
// one that says an argument is required.
static_assert(called_bare<^^unsent::untooled> &&
              called_with_options<^^unsent::untooled>);

// Declaration-based calls use owning C++ aggregates: omitting the whole
// argument object fails compilation for tools with required fields (including
// toolbox members), while designated initializers preserve nested braces,
// optional/defaulted fields, pre-built arguments_t, and user-defined
// aggregates. Partial braced initializers follow standard C++ aggregate
// initialization (omitted members are value-initialized; -Wextra warns).
template <std::meta::info Function>
concept called_with_a_and_b =
    requires(mcp::Client& client, const mcp::CallOptions& options) {
      client.call<Function>({.a = 4, .b = 5});
      client.call<Function>({.a = 0, .b = 0});
      client.call<Function>({.a = 4, .b = 5}, options);
    };
template <std::meta::info Function>
concept called_with_only_city =
    requires(mcp::Client& client) { client.call<Function>({.city = "Oslo"}); };
template <std::meta::info Function>
concept called_with_null_value = requires(mcp::Client& client) {
  client.call<Function>({.value = std::nullopt});
  client.call<Function>({.value = {}});
};
template <std::meta::info Function>
concept called_with_prepared_args =
    requires(mcp::Client& client,
             const schemacpp::arguments_t<Function, mcp::Context>& args,
             const mcp::CallOptions& options) {
      client.call<Function>(args);
      client.call<Function>(args, options);
    };

static_assert(called_with_a_and_b<^^sample::add>);
static_assert(called_with_a_and_b<^^zoo::Counter::add>);
static_assert(!called_bare<^^zoo::Counter::add> &&
              !called_with_options<^^zoo::Counter::add>);
static_assert(!called_bare<^^zoo::echo> && !called_with_options<^^zoo::echo>);
static_assert(!called_bare<^^zoo::describe_nullable> &&
              !called_with_options<^^zoo::describe_nullable>);
static_assert(called_with_only_city<^^zoo::forecast>);
static_assert(called_with_null_value<^^zoo::describe_nullable>);
static_assert(called_with_prepared_args<^^sample::add> &&
              called_with_prepared_args<^^zoo::forecast> &&
              called_with_prepared_args<^^sample::mirror>);
// Compound required parameters accept nested braced and designated init.
static_assert(requires(mcp::Client& client) {
  client.call<^^zoo::sum>({.values = {1, 2, 3}, .offset = 0});
  client.call<^^zoo::sum>({.values = {}, .offset = 0});
  client.call<^^zoo::scale>({.point = {.x = 1.0, .y = 2.0}, .factor = 2});
});
// User-defined single-aggregate parameters keep standard C++ aggregate rules.
static_assert(requires(mcp::Client& client, const sample::Point& point) {
  client.call<^^sample::mirror>(point);
  client.call<^^sample::mirror>({.x = 1.0, .y = 2.0});
  client.call<^^sample::mirror>({.x = 1.0});
});

constexpr auto patience = 10s;

struct Query {
  std::string city;
  std::int32_t days{};
};

mcp::Server zoo_server(std::vector<std::string>& log) {
  mcp::Server server = support::sample_server(log);
  server.add<^^zoo>();
  return server;
}

mcp::ClientOptions options(const mcp::Era era) {
  return {.name = "zoo", .version = "0.3.0", .era = era};
}

std::string text_block(const mcp::Content& content, const std::size_t index = 0) {
  REQUIRE(content.size() > index);
  const auto* const text = std::get_if<mcp::TextContent>(&content[index]);
  REQUIRE(text != nullptr);
  return text->text;
}

constexpr std::array<mcp::Era, 2> eras{mcp::Era::modern, mcp::Era::legacy};

} // namespace

TEST_CASE("a loopback client opens in the era it asks for") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  struct Case {
    mcp::Era asked;
    mcp::Era got;
    std::string_view version;
  };
  for (const Case& each : {Case{mcp::Era::automatic, mcp::Era::modern, "2026-07-28"},
                           Case{mcp::Era::modern, mcp::Era::modern, "2026-07-28"},
                           Case{mcp::Era::legacy, mcp::Era::legacy, "2025-11-25"}}) {
    const mcp::Reply<mcp::Client> client = mcp::connect(server, options(each.asked));
    REQUIRE(client.has_value());
    const mcp::ServerInfo& info = client->server();
    CHECK(info.era == each.got);
    CHECK(info.protocol_version == each.version);
    CHECK(info.name == "sample");
    CHECK(info.version == "0.0.1");
    CHECK(info.capabilities.text == R"({"tools":{}})");
  }
}

TEST_CASE("a server that cannot be served does not open") {
  mcp::Server server{"broken", "1"};
  server.request_state_key("short");
  const mcp::Reply<mcp::Client> client = mcp::connect(server);
  REQUIRE_FALSE(client.has_value());
  CHECK(client.error().fault == mcp::Fault::transport);
}

TEST_CASE("the tools are listed with the server's own schemas") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());
    REQUIRE(client->ping().has_value());
    const mcp::Reply<std::vector<mcp::Tool>> tools = client->list_tools();
    REQUIRE(tools.has_value());
    REQUIRE(tools->size() == server.tools().size());
    for (std::size_t index = 0; index < tools->size(); ++index) {
      const mcp::Tool& tool = (*tools)[index];
      const schemacpp::BoundTool<mcp::Context>& bound = server.tools()[index];
      INFO(tool.name);
      CHECK(tool.name == bound.name);
      CHECK(tool.description == bound.description);
      CHECK(tool.input_schema.text == bound.input_schema.text);
      if (era == mcp::Era::modern && bound.output_schema.has_value()) {
        REQUIRE(tool.output_schema.has_value());
        CHECK(tool.output_schema->text == bound.output_schema->text);
      }
    }
  }
}

TEST_CASE("a tool is called by name, and its failure is a result") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());

    const mcp::Reply<mcp::ToolResult> added =
        client->call_tool("add", mcp::Json{R"({"a":2,"b":3})"});
    REQUIRE(added.has_value());
    CHECK_FALSE(added->is_error);
    CHECK(text_block(added->content) == "5");
    // Before 2026-07-28, structured content had to be an object.
    CHECK(added->structured_content.has_value() == (era == mcp::Era::modern));

    const mcp::Reply<mcp::ToolResult> refused = client->call_tool("refuse");
    REQUIRE(refused.has_value());
    CHECK(refused->is_error);
    CHECK(text_block(refused->content) == "not today");

    const mcp::Reply<mcp::ToolResult> unknown = client->call_tool("fly");
    REQUIRE_FALSE(unknown.has_value());
    CHECK(unknown.error().fault == mcp::Fault::rejected);
    CHECK(unknown.error().code == -32602);
    CHECK(unknown.error().message == "Unknown tool: fly");
  }
}

TEST_CASE("a tool is called with types, by its declaration or by name") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());

    const mcp::Reply<zoo::Forecast> forecast =
        client->call<^^zoo::forecast>({.city = "Oslo", .days = 3});
    REQUIRE(forecast.has_value());
    CHECK(forecast->summary == "Oslo for 3 days");
    CHECK(forecast->high == 21.5);
    // A default argument the call leaves out is the server's to fill in.
    CHECK(client->call<^^zoo::forecast>({.city = "Lima", .days = std::nullopt})
              ->summary == "Lima for 1 days");

    const mcp::Reply<zoo::Forecast> by_name =
        client->call<zoo::Forecast>("forecast", Query{.city = "Oslo", .days = 2});
    REQUIRE(by_name.has_value());
    CHECK(by_name->summary == "Oslo for 2 days");

    CHECK(client->call<^^sample::add>({.a = 2, .b = 3}) == 5);
    const mcp::Reply<void> nothing = client->call<^^sample::nothing>({});
    CHECK(nothing.has_value());

    // Strings and arrays reach a legacy client as text alone.
    CHECK(client->call<^^sample::greet>({.who = "Ada"}) == "hello Ada");
    CHECK(client->call<std::string>("greet", mcp::Json{"{}"}) == "hello world");
    CHECK(client->call<^^zoo::cities>({}) == std::vector<std::string>{"Lima", "Oslo"});
    const mcp::Reply<mcp::ToolResult> listed = client->call_tool("cities");
    REQUIRE(listed.has_value());
    CHECK(listed->structured_content.has_value() == (era == mcp::Era::modern));

    const mcp::Reply<void> refused = client->call<^^sample::refuse>({});
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().fault == mcp::Fault::tool);
    CHECK(refused.error().message == "not today");

    const mcp::Reply<std::int32_t> mismatched =
        client->call<std::int32_t>("greet", mcp::Json{"{}"});
    REQUIRE_FALSE(mismatched.has_value());
    CHECK(mismatched.error().fault == mcp::Fault::mismatch);

    // Arguments the tool's constraints reject are the tool's failure.
    const mcp::Reply<zoo::Forecast> too_long =
        client->call<^^zoo::forecast>({.city = "Oslo", .days = 9});
    REQUIRE_FALSE(too_long.has_value());
    CHECK(too_long.error().fault == mcp::Fault::tool);
  }
}

TEST_CASE("a tool that requires no argument is called without them") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());

    CHECK(client->call<^^zoo::cities>() == std::vector<std::string>{"Lima", "Oslo"});
    CHECK(client->call<^^sample::nothing>().has_value());
    // A tool whose only parameter the server supplies.
    CHECK(client->call<^^sample::revision>() == client->server().protocol_version);
    // Default arguments are the server's to fill in.
    CHECK(client->call<^^sample::greet>() == "hello world");
    CHECK(client->call<^^zoo::outlook>() == "Oslo for 2 days");
    // A lone aggregate goes as its default member initializers make it.
    CHECK(client->call<^^zoo::width>() == 3);

    // The forms with arguments mean what they meant.
    CHECK(client->call<^^zoo::outlook>({}) == "Oslo for 2 days");
    CHECK(client->call<^^zoo::outlook>({}, {}) == "Oslo for 2 days");
    CHECK(client->call<^^zoo::outlook>({.city = "Lima", .days = std::nullopt}) ==
          "Lima for 2 days");
    CHECK(client->call<^^zoo::outlook>({.city = "Lima", .days = 5}) ==
          "Lima for 5 days");
  }
}

TEST_CASE("a call without arguments takes the call's options") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());
    std::vector<mcp::ProgressReport> reports;
    const auto keep = [&reports](const mcp::ProgressReport& report) {
      reports.push_back(report);
    };

    const mcp::CallOptions watched{.progress = keep};
    CHECK(client->call<^^zoo::three>(watched) == 3);
    CHECK(reports.size() == 3);
    reports.clear();
    CHECK(client->call<^^zoo::three>(mcp::CallOptions{.progress = keep}) == 3);
    CHECK(reports.size() == 3);
    reports.clear();
    CHECK(client->call<^^zoo::three>({}, watched) == 3);
    REQUIRE(reports.size() == 3);
    CHECK(reports.back().progress == 3.0);
    CHECK(reports.back().total == 3.0);
  }

  mcp::Reply<mcp::Client> client = mcp::connect(server, options(mcp::Era::modern));
  REQUIRE(client.has_value());
  const mcp::Reply<std::string> called =
      client->call<^^zoo::wait_for_cancel>(mcp::CallOptions{.timeout = 300ms});
  REQUIRE_FALSE(called.has_value());
  CHECK(called.error().fault == mcp::Fault::timeout);
  CHECK(zoo::started.try_acquire_for(patience));
  CHECK(zoo::stopped.try_acquire_for(patience));
}

TEST_CASE("a tool that returns content blocks gives them as they are") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());

    const mcp::Reply<mcp::Content> content = client->call<^^zoo::picture>({});
    REQUIRE(content.has_value());
    REQUIRE(content->size() == 2);
    CHECK(text_block(*content) == "a cat");
    const auto* const image = std::get_if<mcp::ImageContent>(&(*content)[1]);
    REQUIRE(image != nullptr);
    CHECK(image->data == "AQID");
    CHECK(image->mime_type == "image/png");

    const mcp::Reply<mcp::ToolResult> called = client->call_tool("picture");
    REQUIRE(called.has_value());
    CHECK(called->content.size() == 2);
    CHECK_FALSE(called->structured_content.has_value());
  }
}

TEST_CASE("a call's progress reaches the caller") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());
    std::vector<mcp::ProgressReport> reports;
    const mcp::Reply<std::int32_t> counted = client->call<^^sample::count>(
        {.steps = 3}, {.progress = [&reports](const mcp::ProgressReport& report) {
          reports.push_back(report);
        }});
    CHECK(counted == 3);
    REQUIRE(reports.size() == 3);
    for (std::size_t index = 0; index < reports.size(); ++index) {
      CHECK(reports[index].progress == static_cast<double>(index + 1));
      CHECK(reports[index].total == 3.0);
    }
  }
}

TEST_CASE("cancelling a call stops the tool that runs it") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());
    mcp::Client& open = *client;
    std::stop_source stop;
    auto calling = std::async(std::launch::async, [&] {
      return open.call<^^zoo::wait_for_cancel>(
          {}, {.progress = {}, .stop = stop.get_token(), .timeout = {}});
    });
    REQUIRE(zoo::started.try_acquire_for(patience));
    stop.request_stop();
    REQUIRE(calling.wait_for(patience) == std::future_status::ready);
    const mcp::Reply<std::string> called = calling.get();
    REQUIRE_FALSE(called.has_value());
    CHECK(called.error().fault == mcp::Fault::cancelled);
    CHECK(zoo::stopped.try_acquire_for(patience));
  }
}

TEST_CASE("a call that runs out of time stops the tool that runs it") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  mcp::Reply<mcp::Client> client = mcp::connect(server, options(mcp::Era::modern));
  REQUIRE(client.has_value());
  const mcp::Reply<std::string> called =
      client->call<^^zoo::wait_for_cancel>({}, {.timeout = 300ms});
  REQUIRE_FALSE(called.has_value());
  CHECK(called.error().fault == mcp::Fault::timeout);
  CHECK(zoo::started.try_acquire_for(patience));
  CHECK(zoo::stopped.try_acquire_for(patience));
}

TEST_CASE("several threads call one client at once") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());
    constexpr int callers = 4;
    {
      const std::scoped_lock lock{zoo::meeting};
      zoo::arrived = 0;
      zoo::expected = callers;
    }
    mcp::Client& open = *client;
    std::vector<std::future<mcp::Reply<std::string>>> calls;
    for (int caller = 0; caller < callers; ++caller) {
      calls.push_back(std::async(std::launch::async,
                                 [&open] { return open.call<^^zoo::meet>({}); }));
    }
    for (std::future<mcp::Reply<std::string>>& call : calls) {
      REQUIRE(call.wait_for(patience) == std::future_status::ready);
      CHECK(call.get() == "together");
    }
  }
}

TEST_CASE("call_tool accepts JSON text directly as string literal, string, or view") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  mcp::Reply<mcp::Client> client = mcp::connect(server, options(mcp::Era::modern));
  REQUIRE(client.has_value());

  const mcp::Reply<mcp::ToolResult> from_literal =
      client->call_tool("add", R"({"a":2,"b":3})");
  REQUIRE(from_literal.has_value());
  CHECK(text_block(from_literal->content) == "5");

  const std::string owned{R"({"a":4,"b":5})"};
  const mcp::Reply<mcp::ToolResult> from_string = client->call_tool("add", owned);
  REQUIRE(from_string.has_value());
  CHECK(text_block(from_string->content) == "9");

  const std::string_view view{owned};
  const mcp::Reply<mcp::ToolResult> from_view = client->call_tool("add", view);
  REQUIRE(from_view.has_value());
  CHECK(text_block(from_view->content) == "9");

  const mcp::Reply<mcp::ToolResult> from_braced =
      client->call_tool("add", {.text = R"({"a":1,"b":6})"});
  REQUIRE(from_braced.has_value());
  CHECK(text_block(from_braced->content) == "7");
}

TEST_CASE("typed calls preserve valid zero and empty values, optional fields, "
          "defaults, and user aggregates") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());

    // Explicitly supplied zero and empty values are preserved.
    CHECK(client->call<^^sample::add>({.a = 0, .b = 0}) == 0);
    CHECK(client->call<^^sample::add>({.a = 4, .b = 0}) == 4);
    CHECK(client->call<^^zoo::echo>({.value = ""}) == "");
    CHECK(client->call<^^zoo::sum>({.values = {}, .offset = 0}) == 0);
    CHECK(client->call<^^zoo::sum>({.values = {1, 2, 3}, .offset = 4}) == 10);
    CHECK(client->call<^^zoo::negate>({.flag = false}) == true);
    CHECK(client->call<^^zoo::describe_nullable>({.value = std::nullopt}) == "null");
    CHECK(client->call<^^zoo::describe_nullable>({.value = 0}) == "0");

    // Partial aggregate initialization value-initializes omitted members to zero
    // before encoding (GCC warns with -Wextra), whereas raw JSON omitting the
    // same required member is rejected by the server.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
    CHECK(client->call<^^sample::add>({.a = 4}) == 4);
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    const mcp::Reply<mcp::ToolResult> missing = client->call_tool("add", R"({"a":4})");
    REQUIRE(missing.has_value());
    CHECK(missing->is_error);
    CHECK(missing->text().find("$.b is a required member") != std::string::npos);

    // Arguments are owned values, not borrowed references: side effects and
    // container reallocations in later initializers cannot alias or dangle
    // earlier members.
    std::int32_t counter = 0;
    CHECK(client->call<^^zoo::pair_text>({.a = ++counter, .b = ++counter}) == "1,2");
    counter = 0;
    CHECK(client->call<^^sample::add>({.a = ++counter, .b = ++counter}) == 3);

    std::vector<std::int32_t> numbers{1};
    numbers.shrink_to_fit();
    CHECK(client->call<^^sample::add>(
              {.a = numbers.front(), .b = numbers.emplace_back(2)}) == 3);

    std::vector<std::string> words{"first"};
    words.shrink_to_fit();
    CHECK(client->call<^^zoo::join_pair>(
              {.first = words.front(), .second = words.emplace_back("second")}) ==
          "first:second");

    // Optional skip_null fields and C++ default arguments still omit absent keys.
    CHECK(client->call<^^zoo::forecast>({.city = "Oslo", .days = std::nullopt})
              ->summary == "Oslo for 1 days");
    CHECK(client->call<^^zoo::outlook>({.city = "Lima", .days = std::nullopt}) ==
          "Lima for 2 days");
    CHECK(client->call<^^zoo::outlook>() == "Oslo for 2 days");

    // Nested aggregates, user-defined single aggregates, and prepared
    // schemacpp::arguments_t values continue to work.
    const mcp::Reply<sample::Point> scaled =
        client->call<^^zoo::scale>({.point = {.x = 1.5, .y = -2.0}, .factor = 2});
    REQUIRE(scaled.has_value());
    CHECK(scaled->x == 3.0);
    CHECK(scaled->y == -4.0);

    const sample::Point point{.x = 3.0, .y = -4.0};
    const mcp::Reply<sample::Point> mirrored = client->call<^^sample::mirror>(point);
    REQUIRE(mirrored.has_value());
    CHECK(mirrored->x == -3.0);
    CHECK(mirrored->y == 4.0);

    const schemacpp::arguments_t<^^sample::add, mcp::Context> prepared{.a = 6, .b = 7};
    CHECK(client->call<^^sample::add>(prepared) == 13);
  }
}

TEST_CASE("shared string declarations preserve literal text across protocol "
          "revisions") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  const std::vector<std::string> inputs{
      R"("abc")",
      R"("")",
      R"(a\nb\tc\"d\\e)",
      std::string{"line1\nline2\t\"quoted\"\\slash"},
      "ordinary text",
      "42",
      "{}",
      "",
  };
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());

    for (const std::string& input : inputs) {
      INFO("era=" << (era == mcp::Era::modern ? "modern" : "legacy")
                  << " input=" << input);
      CHECK(client->call<^^zoo::echo>({.value = input}) == input);
      CHECK(client->call<^^zoo::echo_result>({.value = input}) == input);
    }

    // By-name calls prefer structured content when supplied (modern) and keep
    // the JSON-string heuristic when only a text block arrives (legacy).
    const mcp::Reply<std::string> by_name =
        client->call<std::string>("echo", mcp::Json{R"({"value":"\"abc\""})"});
    REQUIRE(by_name.has_value());
    CHECK(*by_name == (era == mcp::Era::modern ? R"("abc")" : "abc"));
  }
}

TEST_CASE("a tool with no arguments is called typed by name") {
  std::vector<std::string> log;
  const mcp::Server server = zoo_server(log);
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());

    CHECK(client->call<std::vector<std::string>>("cities") ==
          std::vector<std::string>{"Lima", "Oslo"});
    CHECK(client->call<std::string>("greet") == "hello world");
    CHECK(client->call<void>("nothing").has_value());

    const mcp::Reply<mcp::Content> content = client->call<mcp::Content>("picture");
    REQUIRE(content.has_value());
    REQUIRE(content->size() == 2);
    CHECK(text_block(*content) == "a cat");

    std::vector<mcp::ProgressReport> reports;
    const auto keep = [&reports](const mcp::ProgressReport& report) {
      reports.push_back(report);
    };
    CHECK(client->call<std::int32_t>("three", mcp::CallOptions{.progress = keep}) == 3);
    CHECK(reports.size() == 3);
    reports.clear();
    CHECK(client->call<std::int32_t>("three", {.progress = keep}) == 3);
    CHECK(reports.size() == 3);

    const mcp::Reply<void> refused = client->call<void>("refuse");
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().fault == mcp::Fault::tool);
    CHECK(refused.error().message == "not today");

    const mcp::Reply<std::int32_t> mismatched = client->call<std::int32_t>("greet");
    REQUIRE_FALSE(mismatched.has_value());
    CHECK(mismatched.error().fault == mcp::Fault::mismatch);
  }
}
