// The subscriptions/listen streams of 2026-07-28, as a connection serves them:
// what a stream agrees to, which updates reach it, and when it ends.
#include "support.hpp"

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <mcp/mcp.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using support::error;
using support::legacy;
using support::modern;
using support::result;

namespace news {

[[= mcp::resource{.uri = "news://today"}]] inline std::string today() {
  return "nothing happened";
}

[[= mcp::resource{.uri = "news://day/{day}"}]] inline std::string day(std::string day) {
  return "nothing happened on " + day;
}

[[= mcp::tool{"Count the stories"}]] inline std::int32_t count() { return 0; }

} // namespace news

namespace {

mcp::Server news_server(std::vector<std::string>& log) {
  mcp::Server server{"sample", "0.0.1"};
  server.log([&log](const std::string_view line) { log.emplace_back(line); });
  server.add<^^news>();
  return server;
}

// A subscriptions/listen request. `filter` is its `notifications` object.
std::string listen(const std::string_view id, const std::string_view filter) {
  std::string members{R"("notifications":)"};
  members += filter;
  return modern(id, "subscriptions/listen", members);
}

// The acknowledgment of the subscription `id`, which agrees to `filter`.
std::string acknowledged(const std::string_view id, const std::string_view filter) {
  std::string text{
      R"({"jsonrpc":"2.0","method":"notifications/subscriptions/acknowledged",)"};
  text += R"("params":{"_meta":{"io.modelcontextprotocol/subscriptionId":)";
  text += id;
  text += R"(},"notifications":)";
  text += filter;
  text += "}}";
  return text;
}

// The update of `uri` on the subscription `id`.
std::string updated(const std::string_view id, const std::string_view uri) {
  std::string text{R"({"jsonrpc":"2.0","method":"notifications/resources/updated",)"};
  text += R"("params":{"_meta":{"io.modelcontextprotocol/subscriptionId":)";
  text += id;
  text += R"(},"uri":")";
  text += uri;
  text += R"("}})";
  return text;
}

// The messages a sink was sent, from any thread.
class Received {
public:
  [[nodiscard]] mcp::Notify sink() {
    return [this](const std::string_view message) {
      const std::scoped_lock lock{mutex_};
      messages_.emplace_back(message);
    };
  }

  [[nodiscard]] std::vector<std::string> messages() const {
    const std::scoped_lock lock{mutex_};
    return messages_;
  }

private:
  mutable std::mutex mutex_;
  std::vector<std::string> messages_;
};

} // namespace

TEST_CASE("a subscription is acknowledged with the resources it watches") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  mcp::Connection connection{server};
  Received received;
  const mcp::Notify sink = received.sink();

  // It watches each URI the server has a resource for, a template's match
  // among them, once and in the order asked. It gets no list changes, since
  // the server's lists do not change.
  CHECK(connection.handle(
            listen("1", R"({"toolsListChanged":true,"promptsListChanged":true,)"
                        R"("resourcesListChanged":true,"resourceSubscriptions":)"
                        R"(["news://day/monday","news://elsewhere","news://today",)"
                        R"("news://day/monday"]})"),
            sink) == std::nullopt);
  CHECK(received.messages() ==
        std::vector<std::string>{acknowledged(
            "1", R"({"resourceSubscriptions":["news://day/monday","news://today"]})")});
}

TEST_CASE("a subscription to nothing the server has is acknowledged with nothing") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  mcp::Connection connection{server};
  Received received;
  const mcp::Notify sink = received.sink();

  CHECK(connection.handle(listen(R"("a")", "{}"), sink) == std::nullopt);
  CHECK(connection.handle(listen(R"("b")", R"({"toolsListChanged":true})"), sink) ==
        std::nullopt);
  CHECK(connection.handle(listen(R"("c")", R"({"resourceSubscriptions":[]})"), sink) ==
        std::nullopt);
  CHECK(connection.handle(listen(R"("d")", R"({"resourceSubscriptions":["x://y"]})"),
                          sink) == std::nullopt);
  CHECK(received.messages() == std::vector<std::string>{acknowledged(R"("a")", "{}"),
                                                        acknowledged(R"("b")", "{}"),
                                                        acknowledged(R"("c")", "{}"),
                                                        acknowledged(R"("d")", "{}")});
  server.resource_updated("x://y");
  CHECK(received.messages().size() == 4);

  // A server without resources watches none.
  std::vector<std::string> tool_log;
  const mcp::Server tools_only = support::sample_server(tool_log);
  mcp::Connection plain{tools_only};
  Received told;
  CHECK(plain.handle(listen("1", R"({"resourceSubscriptions":["news://today"]})"),
                     told.sink()) == std::nullopt);
  CHECK(told.messages() == std::vector<std::string>{acknowledged("1", "{}")});
}

TEST_CASE("an update reaches each subscription that watches its resource, and no "
          "other") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  mcp::Connection connection{server};
  mcp::Connection other{server};
  Received first;
  Received second;
  Received third;
  REQUIRE_FALSE(
      connection
          .handle(listen("1", R"({"resourceSubscriptions":["news://today"]})"),
                  first.sink())
          .has_value());
  REQUIRE_FALSE(connection
                    .handle(listen(R"("two")", R"({"resourceSubscriptions":)"
                                               R"(["news://today","news://day/1"]})"),
                            second.sink())
                    .has_value());
  REQUIRE_FALSE(
      other
          .handle(listen("1", R"({"resourceSubscriptions":["news://day/1"]})"),
                  third.sink())
          .has_value());

  server.resource_updated("news://today");
  server.resource_updated("news://day/1");
  server.resource_updated("news://day/2");

  CHECK(first.messages() ==
        std::vector<std::string>{
            acknowledged("1", R"({"resourceSubscriptions":["news://today"]})"),
            updated("1", "news://today")});
  CHECK(
      second.messages() ==
      std::vector<std::string>{
          acknowledged(R"("two")",
                       R"({"resourceSubscriptions":["news://today","news://day/1"]})"),
          updated(R"("two")", "news://today"), updated(R"("two")", "news://day/1")});
  CHECK(third.messages() ==
        std::vector<std::string>{
            acknowledged("1", R"({"resourceSubscriptions":["news://day/1"]})"),
            updated("1", "news://day/1")});
  CHECK(log.empty());
}

TEST_CASE("a session's subscription is still told on its own stream") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  mcp::Connection connection{server};
  REQUIRE(connection.handle(support::initialize("2025-11-25")).has_value());
  Received pushed;
  connection.push_to(pushed.sink());
  REQUIRE(connection.handle(legacy("1", "resources/subscribe",
                                   R"({"uri":"news://today"})")) == result("1", "{}"));
  // A modern request on the same connection listens beside the session.
  Received listened;
  REQUIRE_FALSE(
      connection
          .handle(listen("2", R"({"resourceSubscriptions":["news://today"]})"),
                  listened.sink())
          .has_value());

  server.resource_updated("news://today");
  CHECK(pushed.messages() ==
        std::vector<std::string>{
            R"({"jsonrpc":"2.0","method":"notifications/resources/updated",)"
            R"("params":{"uri":"news://today"}})"});
  CHECK(listened.messages().back() == updated("2", "news://today"));
  connection.push_to({});
}

TEST_CASE("a subscription that its client cancels is sent nothing more") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  mcp::Connection connection{server};
  Received received;
  std::stop_source cancel;
  REQUIRE_FALSE(
      connection
          .handle(listen("1", R"({"resourceSubscriptions":["news://today"]})"),
                  received.sink(), cancel.get_token())
          .has_value());
  server.resource_updated("news://today");
  cancel.request_stop();
  server.resource_updated("news://today");
  CHECK(received.messages() ==
        std::vector<std::string>{
            acknowledged("1", R"({"resourceSubscriptions":["news://today"]})"),
            updated("1", "news://today")});

  // One that is cancelled before it is served is not acknowledged.
  std::stop_source early;
  early.request_stop();
  Received unheard;
  CHECK(connection.handle(listen("2", R"({"resourceSubscriptions":["news://today"]})"),
                          unheard.sink(), early.get_token()) == std::nullopt);
  server.resource_updated("news://today");
  CHECK(unheard.messages().empty());
}

TEST_CASE("the subscriptions end when the client is gone, or the connection is") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  Received received;
  {
    mcp::Connection connection{server};
    REQUIRE_FALSE(
        connection
            .handle(listen("1", R"({"resourceSubscriptions":["news://today"]})"),
                    received.sink())
            .has_value());
    connection.client_gone();
    server.resource_updated("news://today");
    // None opens after.
    CHECK(
        connection.handle(listen("2", R"({"resourceSubscriptions":["news://today"]})"),
                          received.sink()) == std::nullopt);
    server.resource_updated("news://today");
    CHECK(received.messages().size() == 1);

    mcp::Connection lasting{server};
    REQUIRE_FALSE(
        lasting
            .handle(listen("3", R"({"resourceSubscriptions":["news://today"]})"),
                    received.sink())
            .has_value());
  }
  server.resource_updated("news://today");
  CHECK(received.messages().size() == 2);
}

TEST_CASE("a subscription's sink may end it, even while it is being sent to") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  mcp::Connection connection{server};

  // The stream is stopped from within its own sink, as a transport does when a
  // write fails.
  std::stop_source cancel;
  std::vector<std::string> sent;
  const mcp::Notify sink = [&](const std::string_view message) {
    sent.emplace_back(message);
    if (message.find("resources/updated") != std::string_view::npos) {
      cancel.request_stop();
    }
  };
  REQUIRE_FALSE(
      connection
          .handle(listen("1", R"({"resourceSubscriptions":["news://today"]})"), sink,
                  cancel.get_token())
          .has_value());
  server.resource_updated("news://today");
  server.resource_updated("news://today");
  CHECK(sent.size() == 2);

  // Stopped while its acknowledgment is sent, the stream does not open.
  std::stop_source refused;
  std::vector<std::string> acks;
  const mcp::Notify refusing = [&](const std::string_view message) {
    acks.emplace_back(message);
    refused.request_stop();
  };
  CHECK(connection.handle(listen("2", R"({"resourceSubscriptions":["news://today"]})"),
                          refusing, refused.get_token()) == std::nullopt);
  server.resource_updated("news://today");
  CHECK(acks.size() == 1);
}

TEST_CASE("a sink that throws keeps the update from no other subscription") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  mcp::Connection connection{server};
  bool acknowledged_once = false;
  const mcp::Notify throwing = [&](const std::string_view /*message*/) {
    if (acknowledged_once) {
      throw std::runtime_error{"the pipe broke"};
    }
    acknowledged_once = true;
  };
  REQUIRE_FALSE(
      connection
          .handle(listen("1", R"({"resourceSubscriptions":["news://today"]})"),
                  throwing)
          .has_value());
  Received received;
  REQUIRE_FALSE(
      connection
          .handle(listen("2", R"({"resourceSubscriptions":["news://today"]})"),
                  received.sink())
          .has_value());
  server.resource_updated("news://today");
  CHECK(received.messages().back() == updated("2", "news://today"));
  CHECK(log ==
        std::vector<std::string>{"a subscription's update failed: the pipe broke"});
}

TEST_CASE("a sink that throws on the acknowledgment leaves the subscription closed") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  mcp::Connection connection{server};
  int calls = 0;
  const mcp::Notify throwing = [&](const std::string_view /*message*/) {
    ++calls;
    throw std::runtime_error{"the pipe broke"};
  };
  CHECK(connection.handle(listen("1", R"({"resourceSubscriptions":["news://today"]})"),
                          throwing) == error("1", -32603, "Internal error"));
  server.resource_updated("news://today");
  CHECK(calls == 1);
  CHECK(log == std::vector<std::string>{
                   "a subscription's acknowledgment failed: the pipe broke"});
}

TEST_CASE("a subscription's sink is destroyed with no lock held") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  mcp::Connection connection{server};

  // What the sink holds announces another update, and opens another stream,
  // as it is destroyed. Both need the locks that sending to the sink takes.
  struct Held {
    const mcp::Server* server;
    mcp::Connection* connection;
    bool* destroyed;
    ~Held() {
      server->resource_updated("news://day/monday");
      (void)connection->handle(listen("2", "{}"), [](std::string_view) {});
      *destroyed = true;
    }
  };
  bool destroyed = false;
  std::stop_source cancel;
  {
    auto held = std::make_shared<Held>(&server, &connection, &destroyed);
    // The stream is stopped from within its own sink, so the connection holds
    // the sink until it drops the stream.
    const mcp::Notify sink = [held, &cancel](const std::string_view message) {
      if (message.find("resources/updated") != std::string_view::npos) {
        cancel.request_stop();
      }
    };
    REQUIRE_FALSE(
        connection
            .handle(listen("1", R"({"resourceSubscriptions":["news://today"]})"), sink,
                    cancel.get_token())
            .has_value());
  }
  REQUIRE_FALSE(destroyed);
  server.resource_updated("news://today");
  CHECK(destroyed);
  CHECK(log.empty());
}

TEST_CASE("a subscription's filter must be well formed") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  mcp::Connection connection{server};
  Received received;
  const mcp::Notify sink = received.sink();
  constexpr std::string_view not_strings =
      "Invalid params: notifications.resourceSubscriptions must be an array of "
      "strings";

  CHECK(connection.handle(listen("1", R"({"resourceSubscriptions":"news://today"})"),
                          sink) == error("1", -32602, not_strings));
  CHECK(
      connection.handle(listen("2", R"({"resourceSubscriptions":["news://today",3]})"),
                        sink) == error("2", -32602, not_strings));
  CHECK(connection.handle(listen("3", "[]"), sink) ==
        error("3", -32602, "Invalid params: notifications must be an object"));
  CHECK(received.messages().empty());
}

TEST_CASE("a subscription watches at most 1024 resources, and a connection keeps at "
          "most 1024 open") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  mcp::Connection connection{server};
  Received received;
  const mcp::Notify sink = received.sink();

  std::string many{R"({"resourceSubscriptions":[)"};
  for (int day = 0; day < 1025; ++day) {
    many += day == 0 ? "" : ",";
    many += R"("news://day/)" + std::to_string(day) + '"';
  }
  many += "]}";
  CHECK(connection.handle(listen("0", many), sink) ==
        error("0", -32602,
              "Invalid params: a subscription watches at most 1024 resources"));

  std::vector<std::stop_source> streams(1024);
  for (std::size_t index = 0; index < streams.size(); ++index) {
    REQUIRE_FALSE(connection
                      .handle(listen(std::to_string(index + 1), "{}"), sink,
                              streams[index].get_token())
                      .has_value());
  }
  CHECK(connection.handle(listen("2000", "{}"), sink) ==
        error("2000", -32603,
              "Internal error: too many subscriptions are open at once (at most "
              "1024)"));
  // One that ends makes room for another.
  streams.front().request_stop();
  CHECK(connection.handle(listen("2001", "{}"), sink) == std::nullopt);
  CHECK(received.messages().back() == acknowledged("2001", "{}"));
}

TEST_CASE("subscriptions open, end, and are told of updates side by side") {
  std::vector<std::string> log;
  const mcp::Server server = news_server(log);
  mcp::Connection connection{server};
  // Set when a sink runs after its stream was cancelled, or a stream does
  // not open.
  std::atomic<bool> late{false};
  std::atomic<bool> refused{false};

  std::vector<std::jthread> threads;
  for (int listener = 0; listener < 4; ++listener) {
    threads.emplace_back([&, listener] {
      for (int round = 0; round < 500; ++round) {
        std::stop_source cancel;
        // Set once the stream is cancelled, after which its sink must not run.
        auto ended = std::make_shared<std::atomic<bool>>(false);
        const mcp::Notify sink = [&, ended](const std::string_view message) {
          if (ended->load() && !message.empty()) {
            late = true;
          }
        };
        const std::string id = std::to_string((listener * 1000) + round);
        if (connection
                .handle(listen(id, R"({"resourceSubscriptions":["news://today"]})"),
                        sink, cancel.get_token())
                .has_value()) {
          refused = true;
        }
        std::this_thread::yield();
        cancel.request_stop();
        ended->store(true);
      }
    });
  }
  for (int announcer = 0; announcer < 2; ++announcer) {
    threads.emplace_back([&] {
      for (int round = 0; round < 2000; ++round) {
        server.resource_updated("news://today");
      }
    });
  }
  threads.clear();
  CHECK_FALSE(late.load());
  CHECK_FALSE(refused.load());
  CHECK(log.empty());
}
