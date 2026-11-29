// The streams of a handshake client over HTTP beyond those of its POSTs: the
// session's own stream, which a GET opens, and the resuming of a stream that
// ends early, against a scripted HTTP client.
#include "fake_http.hpp"
#include "http_channel.hpp"
#include "support.hpp"

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <expected>
#include <functional>
#include <future>
#include <map>
#include <mcp/client.hpp>
#include <mcp/http_client.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <scrydantic/scrydantic.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

using namespace std::chrono_literals;

using fake::Exchange;
using fake::Request;

namespace {

using Clock = std::chrono::steady_clock;

// Reconnections that wait little, for the tests that count them.
constexpr mcp::Resumption quick{.delay = 5ms, .attempts = 3, .listen_patience = 2s};

bool is_get(const Request& request) { return request.method == "GET"; }

// A GET that resumes a stream, rather than one that opens the session's.
bool resumes(const Request& request) {
  return is_get(request) && request.header("Last-Event-ID").has_value();
}

std::size_t count(const fake::Http& http,
                  const std::function<bool(const Request&)>& wanted) {
  std::size_t found = 0;
  for (const Request& request : http.requests()) {
    found += wanted(request) ? 1U : 0U;
  }
  return found;
}

// Waits until `done` holds, looking now and then. Returns whether it did.
bool eventually(const std::function<bool()>& done) {
  const Clock::time_point until = Clock::now() + fake::patience;
  while (!done()) {
    if (Clock::now() >= until) {
      return false;
    }
    std::this_thread::sleep_for(5ms);
  }
  return true;
}

// A handshake server, as fake::legacy_server is, whose GETs `get` answers and
// whose tool calls `call` answers, when they are set.
fake::Respond legacy_with(fake::Respond get, fake::Respond call = {}) {
  const auto legacy = std::make_shared<fake::Respond>(
      fake::legacy_server({{"ping", "{}"}, {"tools/list", R"({"tools":[]})"}}));
  return [legacy, get = std::move(get), call = std::move(call)](
             const Request& request, Exchange& exchange) -> mcp::Reply<void> {
    if (is_get(request) && get) {
      return get(request, exchange);
    }
    if (request.rpc() == "tools/call" && call) {
      return call(request, exchange);
    }
    return (*legacy)(request, exchange);
  };
}

// Opens the session's stream and holds it until the client closes it.
mcp::Reply<void> hold(const Request& /*request*/, Exchange& exchange) {
  exchange.events();
  static_cast<void>(exchange.closed());
  return {};
}

// What a tool call's stream ends with: its answer, as one event with an id.
std::string answer_event(const Request& request, const std::string_view id) {
  return "id: " + std::string{id} +
         "\nevent: message\ndata: " + support::result(request.id(), fake::tool_done) +
         "\n\n";
}

mcp::Reply<mcp::Client> open(fake::Http& http, mcp::ClientOptions options,
                             const mcp::Resumption resumption) {
  return mcp::Client::open(
      mcp::http_channel(std::string{fake::url}, http, {}, resumption),
      std::move(options));
}

std::string text_of(const mcp::Reply<mcp::ToolResult>& result) {
  REQUIRE(result.has_value());
  REQUIRE(result->content.size() == 1);
  const auto* const text = std::get_if<mcp::TextContent>(&result->content.front());
  REQUIRE(text != nullptr);
  return text->text;
}

// A time that the server's threads set and the test reads.
class Moment {
public:
  void mark() {
    const std::scoped_lock lock{mutex_};
    at_ = Clock::now();
  }
  [[nodiscard]] Clock::time_point at() const {
    const std::scoped_lock lock{mutex_};
    return at_;
  }

private:
  mutable std::mutex mutex_;
  Clock::time_point at_{};
};

} // namespace

TEST_CASE("a handshake client listens on the session's stream until it closes") {
  fake::Http http;
  std::promise<bool> stopped;
  http.answer(legacy_with([&stopped](const Request&, Exchange& exchange) {
    exchange.events();
    exchange.write(": open\n\n");
    stopped.set_value(exchange.closed());
    return mcp::Reply<void>{};
  }));
  std::optional<mcp::Reply<mcp::Client>> client{
      mcp::connect(fake::url, http, fake::options(mcp::Era::legacy))};
  REQUIRE(client->has_value());
  REQUIRE((*client)->list_tools().has_value());
  // The GET goes once the handshake is done, and before the requests after it.
  CHECK(http.methods() == std::vector<std::string>{"initialize",
                                                   "notifications/initialized", "GET",
                                                   "tools/list"});
  const Request get = http.requests()[2];
  CHECK(get.lines() == std::vector<std::string>{"Accept: text/event-stream",
                                                "MCP-Protocol-Version: 2025-11-25",
                                                "Mcp-Session-Id: s1"});
  CHECK(get.body.empty());

  const Clock::time_point before = Clock::now();
  client.reset();
  CHECK(Clock::now() - before < 2s);
  std::future<bool> seen = stopped.get_future();
  REQUIRE(seen.wait_for(fake::patience) == std::future_status::ready);
  CHECK(seen.get());
  CHECK(http.methods().back() == "DELETE");
}

TEST_CASE("a client opens no stream of its own under 2026-07-28") {
  for (const mcp::Era era : {mcp::Era::modern, mcp::Era::automatic}) {
    fake::Http http;
    http.answer(fake::modern_server({{"tools/call", std::string{fake::tool_done}}}));
    {
      mcp::Reply<mcp::Client> client =
          mcp::connect(fake::url, http, fake::options(era));
      REQUIRE(client.has_value());
      CHECK(client->server().era == mcp::Era::modern);
      CHECK(text_of(client->call_tool("forecast")) == "done");
    }
    CHECK(count(http, is_get) == 0);
  }
}

TEST_CASE("a handshake server that names no session is sent no GET") {
  fake::Http http;
  const fake::Respond legacy = fake::legacy_server({{"ping", "{}"}});
  http.answer([&legacy](const Request& request, Exchange& exchange) {
    if (request.rpc() == "initialize") {
      exchange.json(support::result(request.id(), fake::initialized()));
      return mcp::Reply<void>{};
    }
    return legacy(request, exchange);
  });
  {
    mcp::Reply<mcp::Client> client =
        mcp::connect(fake::url, http, fake::options(mcp::Era::legacy));
    REQUIRE(client.has_value());
    REQUIRE(client->ping().has_value());
  }
  CHECK(http.methods() ==
        std::vector<std::string>{"initialize", "notifications/initialized", "ping"});
}

TEST_CASE("a server that offers no stream of its own is not asked again") {
  fake::Http http;
  // fake::legacy_server answers a GET with 405.
  http.answer(fake::legacy_server({{"tools/list", R"({"tools":[]})"}}));
  mcp::Reply<mcp::Client> client = open(http, fake::options(mcp::Era::legacy), quick);
  REQUIRE(client.has_value());
  REQUIRE(client->list_tools().has_value());
  std::this_thread::sleep_for(50ms);
  REQUIRE(client->list_tools().has_value());
  CHECK(count(http, is_get) == 1);
}

TEST_CASE("a request on the session's stream is answered, with the form's defaults") {
  fake::Http http;
  http.answer(legacy_with([&http](const Request&, Exchange& exchange) {
    exchange.events();
    exchange.event(
        R"({"jsonrpc":"2.0","id":"q1","method":"elicitation/create","params":)"
        R"({"message":"Accept the defaults?","requestedSchema":{"type":"object",)"
        R"("properties":{"name":{"type":"string","default":"John Doe"},)"
        R"("age":{"type":"integer","default":30},)"
        R"("verified":{"type":"boolean","default":true}},"required":[]}}})");
    static_cast<void>(
        http.await([](const Request& sent) { return sent.id() == R"("q1")"; }));
    static_cast<void>(exchange.closed());
    return mcp::Reply<void>{};
  }));
  mcp::ClientOptions options = fake::options(mcp::Era::legacy);
  std::string asked;
  options.elicitation = [&asked](const mcp::FormRequest& form) {
    asked = form.message;
    return mcp::Answer<mcp::Json>{.action = mcp::Action::accept,
                                  .content = mcp::Json{"{}"}};
  };
  mcp::Reply<mcp::Client> client = mcp::connect(fake::url, http, options);
  REQUIRE(client.has_value());
  const std::optional<Request> answer =
      http.await([](const Request& sent) { return sent.id() == R"("q1")"; });
  REQUIRE(answer.has_value());
  CHECK(asked == "Accept the defaults?");
  CHECK(answer->method == "POST");
  CHECK(answer->header("Mcp-Session-Id") == "s1");
  CHECK(answer->header("MCP-Protocol-Version") == "2025-11-25");
  const scrydantic::Result<scrydantic::JsonView> body =
      scrydantic::JsonView::parse(answer->body);
  REQUIRE(body.has_value());
  const std::optional<scrydantic::JsonView> result = body->find("result");
  REQUIRE(result.has_value());
  CHECK(result->find("action")->string() == "accept");
  const std::optional<scrydantic::JsonView> content = result->find("content");
  REQUIRE(content.has_value());
  CHECK(content->find("name")->string() == "John Doe");
  CHECK(content->find("age")->unsigned_integer() == 30U);
  CHECK(content->find("verified")->to_json().text == "true");
}

TEST_CASE("notifications on the session's stream reach the client's handlers") {
  fake::Http http;
  std::promise<void> reported;
  http.answer(legacy_with(
      [&http, &reported](const Request&, Exchange& exchange) {
        exchange.events();
        exchange.event(R"({"jsonrpc":"2.0","method":"notifications/message","params":)"
                       R"({"level":"error","logger":"disk","data":"full"}})");
        // A report on a call that runs, which a server may send here too.
        const std::optional<Request> call = http.await_rpc("tools/call");
        if (call.has_value()) {
          exchange.event(
              R"({"jsonrpc":"2.0","method":"notifications/progress","params":)"
              R"({"progressToken":)" +
              call->id() + R"(,"progress":1,"total":2}})");
          reported.set_value();
        }
        static_cast<void>(exchange.closed());
        return mcp::Reply<void>{};
      },
      [&reported](const Request& request, Exchange& exchange) {
        exchange.events();
        static_cast<void>(reported.get_future().wait_for(fake::patience));
        exchange.event(support::result(request.id(), fake::tool_done));
        return mcp::Reply<void>{};
      }));
  mcp::ClientOptions options = fake::options(mcp::Era::legacy);
  std::mutex mutex;
  std::condition_variable logged;
  std::vector<mcp::LogMessage> logs;
  options.log = [&](const mcp::LogMessage& message) {
    {
      const std::scoped_lock lock{mutex};
      logs.push_back(message);
    }
    logged.notify_all();
  };
  mcp::Reply<mcp::Client> client = mcp::connect(fake::url, http, options);
  REQUIRE(client.has_value());
  {
    std::unique_lock lock{mutex};
    REQUIRE(logged.wait_for(lock, fake::patience, [&logs] { return !logs.empty(); }));
    CHECK(logs[0].level == mcp::LogLevel::error);
    CHECK(logs[0].logger == "disk");
    CHECK(logs[0].data.text == R"("full")");
  }
  std::vector<mcp::ProgressReport> reports;
  CHECK(text_of(client->call_tool(
            "slow", mcp::Json{"{}"},
            {.progress = [&reports](const mcp::ProgressReport& report) {
              reports.push_back(report);
            }})) == "done");
  REQUIRE(reports.size() == 1);
  CHECK(reports[0].progress == 1.0);
  CHECK(reports[0].total == 2.0);
}

TEST_CASE("a request's stream that ends after an event id is resumed from it") {
  fake::Http http;
  Moment ended;
  Moment resumed;
  http.answer(legacy_with(
      [&](const Request& request, Exchange& exchange) {
        if (!resumes(request)) {
          exchange.start(405);
          return mcp::Reply<void>{};
        }
        resumed.mark();
        exchange.events();
        exchange.write(answer_event(*http.await_rpc("tools/call"), "e2"));
        return mcp::Reply<void>{};
      },
      [&ended](const Request&, Exchange& exchange) {
        // The priming event of a server that closes the connection early.
        exchange.events();
        exchange.write("id: e1\nretry: 100\ndata: \n\n");
        ended.mark();
        return mcp::Reply<void>{};
      }));
  mcp::Reply<mcp::Client> client =
      mcp::connect(fake::url, http, fake::options(mcp::Era::legacy));
  REQUIRE(client.has_value());
  CHECK(text_of(client->call_tool("slow")) == "done");
  REQUIRE(count(http, resumes) == 1);
  const std::optional<Request> resume = http.await(resumes);
  CHECK(resume->lines() == std::vector<std::string>{"Accept: text/event-stream",
                                                    "MCP-Protocol-Version: 2025-11-25",
                                                    "Mcp-Session-Id: s1",
                                                    "Last-Event-ID: e1"});
  // The server's retry is waited out first.
  CHECK(resumed.at() - ended.at() >= 100ms);
}

TEST_CASE("a resumed stream that ends again is resumed from its newest event") {
  fake::Http http;
  std::mutex mutex;
  std::vector<std::string> after;
  http.answer(legacy_with(
      [&](const Request& request, Exchange& exchange) {
        if (!resumes(request)) {
          exchange.start(405);
          return mcp::Reply<void>{};
        }
        std::size_t seen = 0;
        {
          const std::scoped_lock lock{mutex};
          after.push_back(*request.header("Last-Event-ID"));
          seen = after.size();
        }
        exchange.events();
        if (seen == 1) {
          // Something new, then the connection ends again.
          exchange.write("id: e2\ndata: \n\n");
        } else {
          exchange.write(answer_event(*http.await_rpc("tools/call"), "e3"));
        }
        return mcp::Reply<void>{};
      },
      [](const Request&, Exchange& exchange) {
        exchange.events();
        exchange.write("retry: 1\nid: e1\ndata: \n\n");
        return mcp::Reply<void>{};
      }));
  mcp::Reply<mcp::Client> client =
      mcp::connect(fake::url, http, fake::options(mcp::Era::legacy));
  REQUIRE(client.has_value());
  CHECK(text_of(client->call_tool("slow")) == "done");
  const std::scoped_lock lock{mutex};
  CHECK(after == std::vector<std::string>{"e1", "e2"});
}

TEST_CASE("resuming a stream gives up after attempts that bring nothing") {
  fake::Http http;
  const std::string why = GENERATE(as<std::string>{}, "unreachable", "empty");
  http.answer(legacy_with(
      [&why](const Request& request, Exchange& exchange) -> mcp::Reply<void> {
        if (!resumes(request)) {
          exchange.start(405);
          return {};
        }
        if (why == "unreachable") {
          return std::unexpected(mcp::ClientError{.fault = mcp::Fault::transport,
                                                  .code = 0,
                                                  .message = "connection refused",
                                                  .data = std::nullopt});
        }
        // A stream that ends with nothing new.
        exchange.events();
        return {};
      },
      [](const Request&, Exchange& exchange) {
        // No retry: the client's own delay is waited.
        exchange.events();
        exchange.write("id: e1\ndata: \n\n");
        return mcp::Reply<void>{};
      }));
  mcp::Reply<mcp::Client> client = open(http, fake::options(mcp::Era::legacy), quick);
  REQUIRE(client.has_value());
  const mcp::Reply<mcp::ToolResult> result = client->call_tool("slow");
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().fault == mcp::Fault::transport);
  CHECK(result.error().message ==
        "the server ended the stream before it answered, and 3 attempts in a row to "
        "resume it brought nothing");
  CHECK(count(http, resumes) == 3);
}

TEST_CASE("a bearer token that cannot be sent to resume a stream fails the call") {
  const std::string why = GENERATE(as<std::string>{}, "throws", "line break");
  fake::Http http;
  // The token is fine until the server has ended the call's stream.
  std::atomic<bool> ended{false};
  http.answer(legacy_with(
      [](const Request&, Exchange& exchange) {
        exchange.start(405);
        return mcp::Reply<void>{};
      },
      [&ended](const Request&, Exchange& exchange) {
        exchange.events();
        exchange.write("id: e1\ndata: \n\n");
        ended = true;
        return mcp::Reply<void>{};
      }));
  mcp::HttpConnectOptions options;
  options.bearer = [&]() -> std::string {
    if (!ended) {
      return "t1";
    }
    if (why == "throws") {
      throw std::runtime_error{"no token"};
    }
    return "t2\r\nX-Evil: 1";
  };
  mcp::Reply<mcp::Client> client = mcp::Client::open(
      mcp::http_channel(std::string{fake::url}, http, std::move(options), quick),
      fake::options(mcp::Era::legacy));
  REQUIRE(client.has_value());
  const mcp::Reply<mcp::ToolResult> result = client->call_tool("slow");
  REQUIRE_FALSE(result.has_value());
  // The error is the token's, and no attempt is made without it.
  if (why == "throws") {
    CHECK(result.error().fault == mcp::Fault::unauthorized);
    CHECK(result.error().message == "the bearer token function threw");
  } else {
    CHECK(result.error().fault == mcp::Fault::protocol);
    CHECK(result.error().message ==
          "the bearer token has a line break, so it cannot be sent in a header");
  }
  CHECK(count(http, resumes) == 0);
}

TEST_CASE("a server that will not resume a stream fails the call") {
  fake::Http http;
  http.answer(legacy_with(
      [](const Request&, Exchange& exchange) {
        exchange.start(405);
        return mcp::Reply<void>{};
      },
      [](const Request&, Exchange& exchange) {
        exchange.events();
        exchange.write("id: e1\nretry: 1\ndata: \n\n");
        return mcp::Reply<void>{};
      }));
  mcp::Reply<mcp::Client> client =
      mcp::connect(fake::url, http, fake::options(mcp::Era::legacy));
  REQUIRE(client.has_value());
  const mcp::Reply<mcp::ToolResult> result = client->call_tool("slow");
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().fault == mcp::Fault::transport);
  CHECK(result.error().message == "the server ended the stream before it answered, and "
                                  "answered HTTP 405 rather than resume it");
  CHECK(count(http, resumes) == 1);
}

TEST_CASE("a handshake stream that ends without an event id is not resumed") {
  fake::Http http;
  http.answer(legacy_with({}, [](const Request&, Exchange& exchange) {
    exchange.events();
    exchange.write(": nothing to resume from\n\n");
    return mcp::Reply<void>{};
  }));
  mcp::Reply<mcp::Client> client = open(http, fake::options(mcp::Era::legacy), quick);
  REQUIRE(client.has_value());
  const mcp::Reply<mcp::ToolResult> result = client->call_tool("slow");
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().fault == mcp::Fault::transport);
  CHECK(result.error().message == "the server ended the stream before it answered");
  CHECK(count(http, resumes) == 0);
}

TEST_CASE("the session's stream is resumed from its last event when it ends") {
  fake::Http http;
  Moment ended;
  Moment resumed;
  http.answer(legacy_with([&](const Request& request, Exchange& exchange) {
    if (resumes(request)) {
      resumed.mark();
      return hold(request, exchange);
    }
    exchange.events();
    exchange.write("retry: 50\nid: g1\nevent: message\ndata: "
                   R"({"jsonrpc":"2.0","method":"notifications/message","params":)"
                   R"({"level":"error","data":"once"}})"
                   "\n\n");
    ended.mark();
    return mcp::Reply<void>{};
  }));
  mcp::Reply<mcp::Client> client =
      mcp::connect(fake::url, http, fake::options(mcp::Era::legacy));
  REQUIRE(client.has_value());
  const std::optional<Request> resume = http.await(resumes);
  REQUIRE(resume.has_value());
  CHECK(resume->lines() == std::vector<std::string>{"Accept: text/event-stream",
                                                    "MCP-Protocol-Version: 2025-11-25",
                                                    "Mcp-Session-Id: s1",
                                                    "Last-Event-ID: g1"});
  CHECK(count(http, is_get) == 2);
  CHECK(resumed.at() - ended.at() >= 50ms);
}

TEST_CASE("the session's stream gives up after attempts that bring nothing") {
  fake::Http http;
  http.answer(legacy_with([](const Request&, Exchange&) -> mcp::Reply<void> {
    return std::unexpected(mcp::ClientError{.fault = mcp::Fault::transport,
                                            .code = 0,
                                            .message = "connection refused",
                                            .data = std::nullopt});
  }));
  mcp::Reply<mcp::Client> client = open(http, fake::options(mcp::Era::legacy), quick);
  REQUIRE(client.has_value());
  REQUIRE(eventually([&http] { return count(http, is_get) >= 3; }));
  std::this_thread::sleep_for(50ms);
  CHECK(count(http, is_get) == 3);
  // The client goes on without it.
  CHECK(client->ping().has_value());
}

TEST_CASE("a server's retry of zero does not make the client ask again at once") {
  // A server that ends the session's stream at once, with no event, is
  // polled again, but no sooner than a tenth of a second after.
  fake::Http http;
  http.answer(legacy_with([](const Request&, Exchange& exchange) {
    exchange.events();
    exchange.write("retry: 0\n\n");
    return mcp::Reply<void>{};
  }));
  mcp::Reply<mcp::Client> client = open(http, fake::options(mcp::Era::legacy), quick);
  REQUIRE(client.has_value());
  REQUIRE(eventually([&http] { return count(http, is_get) >= 2; }));
  const std::size_t before = count(http, is_get);
  std::this_thread::sleep_for(300ms);
  CHECK(count(http, is_get) - before <= 4);
  CHECK(client->ping().has_value());
}

TEST_CASE("a GET that the server has nowhere to send is not asked again") {
  // A server without a GET at its endpoint may answer 404, or 400, and a 404
  // to a GET does not end the session.
  const int status = GENERATE(400, 404, 406);
  fake::Http http;
  http.answer(legacy_with([status](const Request&, Exchange& exchange) {
    exchange.start(status);
    return mcp::Reply<void>{};
  }));
  mcp::Reply<mcp::Client> client = open(http, fake::options(mcp::Era::legacy), quick);
  REQUIRE(client.has_value());
  REQUIRE(client->ping().has_value());
  std::this_thread::sleep_for(50ms);
  REQUIRE(client->ping().has_value());
  CHECK(count(http, is_get) == 1);
}

TEST_CASE("a request's stream that the server no longer knows fails its call") {
  fake::Http http;
  http.answer(legacy_with(
      [](const Request& request, Exchange& exchange) {
        exchange.start(resumes(request) ? 404 : 405);
        return mcp::Reply<void>{};
      },
      [](const Request&, Exchange& exchange) {
        exchange.events();
        exchange.write("id: e1\nretry: 1\ndata: \n\n");
        return mcp::Reply<void>{};
      }));
  mcp::Reply<mcp::Client> client =
      mcp::connect(fake::url, http, fake::options(mcp::Era::legacy));
  REQUIRE(client.has_value());
  const mcp::Reply<mcp::ToolResult> result = client->call_tool("slow");
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().fault == mcp::Fault::transport);
  CHECK(result.error().message == "the server ended the stream before it answered, and "
                                  "answered HTTP 404 rather than resume it");
  // The session goes on.
  CHECK(client->ping().has_value());
}

TEST_CASE("the requests after the handshake wait for the session's stream") {
  SECTION("until the server answers the GET") {
    fake::Http http;
    std::mutex mutex;
    bool open = false;
    bool open_first = false;
    const auto legacy = fake::legacy_server({{"ping", "{}"}});
    http.answer([&](const Request& request, Exchange& exchange) {
      if (is_get(request)) {
        std::this_thread::sleep_for(100ms);
        {
          const std::scoped_lock lock{mutex};
          open = true;
        }
        return hold(request, exchange);
      }
      if (request.rpc() == "ping") {
        const std::scoped_lock lock{mutex};
        open_first = open;
      }
      return legacy(request, exchange);
    });
    mcp::Reply<mcp::Client> client =
        mcp::connect(fake::url, http, fake::options(mcp::Era::legacy));
    REQUIRE(client.has_value());
    REQUIRE(client->ping().has_value());
    const std::scoped_lock lock{mutex};
    CHECK(open_first);
  }
  SECTION("for no longer than the patience") {
    fake::Http http;
    http.answer(legacy_with([](const Request&, Exchange& exchange) {
      // The status never comes, until the client closes.
      static_cast<void>(exchange.closed());
      return mcp::Reply<void>{};
    }));
    mcp::Resumption resumption = quick;
    resumption.listen_patience = 50ms;
    mcp::Reply<mcp::Client> client =
        open(http, fake::options(mcp::Era::legacy), resumption);
    REQUIRE(client.has_value());
    const Clock::time_point before = Clock::now();
    REQUIRE(client->ping().has_value());
    CHECK(Clock::now() - before < fake::patience);
  }
}

TEST_CASE("closing the client ends a wait to reconnect at once") {
  SECTION("the session's stream") {
    fake::Http http;
    std::promise<void> ended;
    http.answer(legacy_with([&ended](const Request&, Exchange& exchange) {
      exchange.events();
      exchange.write("retry: 600000\nid: g1\ndata: \n\n");
      ended.set_value();
      return mcp::Reply<void>{};
    }));
    std::optional<mcp::Reply<mcp::Client>> client{
        mcp::connect(fake::url, http, fake::options(mcp::Era::legacy))};
    REQUIRE(client->has_value());
    REQUIRE(ended.get_future().wait_for(fake::patience) == std::future_status::ready);
    const Clock::time_point before = Clock::now();
    client.reset();
    CHECK(Clock::now() - before < 2s);
    CHECK(count(http, is_get) == 1);
  }
  SECTION("a request's stream, whose call gives up") {
    fake::Http http;
    http.answer(legacy_with(
        [](const Request&, Exchange& exchange) {
          exchange.start(405);
          return mcp::Reply<void>{};
        },
        [](const Request&, Exchange& exchange) {
          exchange.events();
          exchange.write("retry: 600000\nid: e1\ndata: \n\n");
          return mcp::Reply<void>{};
        }));
    std::optional<mcp::Reply<mcp::Client>> client{
        mcp::connect(fake::url, http, fake::options(mcp::Era::legacy))};
    REQUIRE(client->has_value());
    const Clock::time_point before = Clock::now();
    const mcp::Reply<mcp::ToolResult> result =
        (*client)->call_tool("slow", mcp::Json{"{}"}, {.timeout = 100ms});
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().fault == mcp::Fault::timeout);
    client.reset();
    CHECK(Clock::now() - before < 2s);
    CHECK(count(http, resumes) == 0);
  }
}
