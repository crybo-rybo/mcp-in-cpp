// The client's subscriptions to the updates of resources, in each era: what
// goes on the wire against a scripted server and a scripted HTTP client, and
// what a caller sees of this library's own server in the same process.
#include "fake_http.hpp"
#include "http_channel.hpp"
#include "scripted.hpp"
#include "support.hpp"
#include "updates.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <expected>
#include <future>
#include <map>
#include <mcp/client.hpp>
#include <mcp/http_client.hpp>
#include <mcp/mcp.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <scrydantic/scrydantic.hpp>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace watched {

// Declarations of resources, as a header shared with a server provides them.
[[= mcp::resource{.uri = "notes://{name}"}]] std::string note(std::string name);
[[= mcp::resource{.uri = "zoo://feed"}]] std::string feed();

} // namespace watched

// A resource whose URI has a variable is not watched without its arguments.
template <typename C>
concept watches_bare = requires(C& client) {
  client.template subscribe<^^watched::feed>(mcp::ResourceUpdated{});
};
template <typename C>
concept watches_note_bare = requires(C& client) {
  client.template subscribe<^^watched::note>(mcp::ResourceUpdated{});
};
static_assert(watches_bare<mcp::Client>);
static_assert(!watches_note_bare<mcp::Client>);
// A handler that takes any parameter, beside arguments or options given as
// `{}`, picks one overload.
template <typename C>
concept watches_braced_arguments = requires(C& client) {
  client.template subscribe<^^watched::feed>({}, [](const auto&) {});
};
template <typename C>
concept watches_braced_options = requires(C& client) {
  client.template subscribe<^^watched::feed>([](const auto&) {}, {});
};
static_assert(watches_braced_arguments<mcp::Client>);
static_assert(watches_braced_options<mcp::Client>);

namespace aviary {

[[= mcp::resource{.uri = "zoo://feed"}]] inline std::string feed() { return "fed"; }

[[= mcp::resource{.uri = "zoo://gate"}]] inline std::string gate() { return "open"; }

[[= mcp::resource{.uri = "notes://{name}"}]] inline std::string note(std::string name) {
  return "note " + name;
}

} // namespace aviary

namespace {

using updates::Inbox;

constexpr std::string_view subscribing = R"({"resources":{"subscribe":true}})";

std::string discovered_with(const std::string_view capabilities) {
  return std::string{R"({"_meta":{"io.modelcontextprotocol/serverInfo":)"
                     R"({"name":"script","version":"1.0"}},"capabilities":)"} +
         std::string{capabilities} +
         R"(,"resultType":"complete","supportedVersions":["2026-07-28","2025-11-25"]})";
}

std::string initialized_with(const std::string_view capabilities) {
  return std::string{R"({"capabilities":)"} + std::string{capabilities} +
         R"(,"protocolVersion":"2025-11-25","serverInfo":{"name":"script","version":"1.0"}})";
}

// A client that opened in `era` with a server of these capabilities, and its
// script, which answers nothing more until the test says how.
scripted::Opened open_in(const mcp::Era era,
                         const std::string_view capabilities = subscribing) {
  auto script = std::make_shared<scripted::Script>();
  script->respond =
      scripted::answering({{"server/discover", discovered_with(capabilities)},
                           {"initialize", initialized_with(capabilities)}});
  mcp::Reply<mcp::Client> client = scripted::open(script, scripted::options(era));
  script->respond = {};
  return {.script = std::move(script), .client = std::move(client)};
}

// The server's acknowledgment of a subscriptions/listen request, agreeing to
// the URIs of `uris`, a JSON array, or to none when it is empty.
std::string acknowledged(const std::string_view id, const std::string_view uris) {
  return std::string{R"({"jsonrpc":"2.0","method":"notifications/subscriptions/)"
                     R"(acknowledged","params":{"_meta":{"io.modelcontextprotocol/)"
                     R"(subscriptionId":)"} +
         std::string{id} + R"(},"notifications":{)" +
         (uris.empty() ? std::string{}
                       : R"("resourceSubscriptions":)" + std::string{uris}) +
         "}}}";
}

// An update of a resource: on the stream of a subscription under 2026-07-28,
// or of none in a handshake session when `id` is empty.
std::string updated(const std::string_view id, const std::string_view uri) {
  std::string text{R"({"jsonrpc":"2.0","method":"notifications/resources/updated",)"
                   R"("params":{)"};
  if (!id.empty()) {
    text += R"("_meta":{"io.modelcontextprotocol/subscriptionId":)" + std::string{id} +
            "},";
  }
  return text + R"("uri":")" + std::string{uri} + R"("}})";
}

// The URIs that a subscriptions/listen request names, as JSON.
std::string uris_of(const std::string_view message) {
  const scrydantic::Result<scrydantic::JsonView> parsed =
      scrydantic::JsonView::parse(message);
  REQUIRE(parsed.has_value());
  const std::optional<scrydantic::JsonView> uris =
      parsed->find("params")->find("notifications")->find("resourceSubscriptions");
  REQUIRE(uris.has_value());
  return uris->to_json().text;
}

std::string cancelled(const std::string_view id) {
  return R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{)"
         R"("reason":"the client ended the subscription","requestId":)" +
         std::string{id} + "}}";
}

// A server that agrees to every subscription, and answers resources/read.
void agreeing(scripted::Script& script, const scripted::Sent& sent) {
  if (sent.method == "subscriptions/listen") {
    script.deliver(acknowledged(sent.id, uris_of(sent.message)));
  } else if (sent.method == "resources/subscribe" ||
             sent.method == "resources/unsubscribe") {
    script.deliver(support::result(sent.id, "{}"));
  } else if (sent.method == "resources/read") {
    script.deliver(support::result(
        sent.id, R"({"contents":[{"uri":"zoo://feed","text":"fed"}]})"));
  }
}

std::size_t sent_of(const scripted::Script& script, const std::string_view method) {
  return static_cast<std::size_t>(
      std::ranges::count_if(script.sent(), [method](const scripted::Sent& sent) {
        return sent.method == method;
      }));
}

// The fault of a reply that should have failed, or nothing.
template <typename T> std::optional<mcp::Fault> fault_of(const mcp::Reply<T>& reply) {
  return reply ? std::nullopt : std::optional{reply.error().fault};
}

bool happened(const scripted::Script& script, const std::string_view event) {
  const std::vector<std::string> events = script.events();
  return std::ranges::find(events, event) != events.end();
}

} // namespace

// What goes on the wire, against a scripted server.

TEST_CASE("under 2026-07-28 a subscription listens for its URI until it is cancelled") {
  scripted::Opened opened = open_in(mcp::Era::modern);
  REQUIRE(opened.client.has_value());
  scripted::Script& script = *opened.script;
  script.respond = agreeing;
  Inbox inbox;
  mcp::Reply<mcp::Subscription> subscription =
      opened.client->subscribe("zoo://feed", inbox.updated());
  REQUIRE(subscription.has_value());
  CHECK(subscription->active());
  CHECK(
      std::ranges::equal(subscription->uris(), std::vector<std::string>{"zoo://feed"}));

  const std::optional<scripted::Sent> listen = script.await("subscriptions/listen");
  REQUIRE(listen.has_value());
  CHECK(listen->message ==
        scripted::request(
            listen->id, "subscriptions/listen",
            "{" + std::string{scripted::modern_meta} +
                R"(,"notifications":{"resourceSubscriptions":["zoo://feed"]}})"));
  script.deliver(updated(listen->id, "zoo://feed"));
  CHECK(inbox.await(1) == std::vector<std::string>{"zoo://feed"});

  // Another stream's update, and one of no stream, are not its own.
  script.deliver(updated("999", "zoo://gate"));
  script.deliver(updated("", "zoo://gate"));
  script.deliver(updated(listen->id, "zoo://feed/today"));
  CHECK(inbox.await(2) == std::vector<std::string>{"zoo://feed", "zoo://feed/today"});

  subscription->cancel();
  CHECK_FALSE(subscription->active());
  CHECK(happened(script, "abandon " + listen->id));
  CHECK(script.messages().back() == cancelled(listen->id));
  script.deliver(updated(listen->id, "zoo://feed"));
  CHECK(inbox.uris().size() == 2);
  // Once is enough.
  subscription->cancel();
  CHECK(sent_of(script, "notifications/cancelled") == 1);
  CHECK(inbox.ends() == 0);
}

TEST_CASE("a channel that ends a stream by closing it is told nothing more") {
  scripted::Opened opened = open_in(mcp::Era::modern);
  REQUIRE(opened.client.has_value());
  opened.script->respond = agreeing;
  opened.script->abandon_tells = true;
  Inbox inbox;
  mcp::Reply<mcp::Subscription> subscription =
      opened.client->subscribe("zoo://feed", inbox.updated());
  REQUIRE(subscription.has_value());
  const std::string id = opened.script->await("subscriptions/listen")->id;
  subscription->cancel();
  CHECK(happened(*opened.script, "abandon " + id));
  CHECK(sent_of(*opened.script, "notifications/cancelled") == 0);
}

TEST_CASE("several subscriptions under 2026-07-28 each hear only their own stream") {
  scripted::Opened opened = open_in(mcp::Era::automatic);
  REQUIRE(opened.client.has_value());
  REQUIRE(opened.client->server().era == mcp::Era::modern);
  scripted::Script& script = *opened.script;
  script.respond = agreeing;
  Inbox feed;
  Inbox both;
  mcp::Reply<mcp::Subscription> first =
      opened.client->subscribe("zoo://feed", feed.updated());
  const std::vector<std::string> uris{"zoo://gate", "zoo://feed", "zoo://gate"};
  mcp::Reply<mcp::Subscription> second = opened.client->subscribe(uris, both.updated());
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  CHECK(std::ranges::equal(second->uris(),
                           std::vector<std::string>{"zoo://gate", "zoo://feed"}));
  const std::string one = script.await("subscriptions/listen", 1)->id;
  const std::optional<scripted::Sent> two = script.await("subscriptions/listen", 2);
  REQUIRE(two.has_value());
  CHECK(one != two->id);
  // One request carries every URI of a subscription.
  CHECK(uris_of(two->message) == R"(["zoo://gate","zoo://feed"])");

  script.deliver(updated(two->id, "zoo://gate"));
  script.deliver(updated(two->id, "zoo://feed"));
  CHECK(both.await(2) == std::vector<std::string>{"zoo://gate", "zoo://feed"});
  script.deliver(updated(one, "zoo://feed"));
  CHECK(feed.await(1) == std::vector<std::string>{"zoo://feed"});
  CHECK(both.uris().size() == 2);
}

TEST_CASE("a URI the acknowledgment leaves out fails the subscription and ends it") {
  scripted::Opened opened = open_in(mcp::Era::modern);
  REQUIRE(opened.client.has_value());
  scripted::Script& script = *opened.script;
  script.respond = [](scripted::Script& server, const scripted::Sent& sent) {
    if (sent.method == "subscriptions/listen") {
      // The server agrees to the first URI only, or to none.
      server.deliver(
          acknowledged(sent.id, uris_of(sent.message).starts_with(R"(["zoo://feed")")
                                    ? R"(["zoo://feed"])"
                                    : ""));
    }
  };
  Inbox inbox;
  const mcp::Reply<mcp::Subscription> none =
      opened.client->subscribe("zoo://gone", inbox.updated());
  REQUIRE_FALSE(none.has_value());
  CHECK(none.error().fault == mcp::Fault::rejected);
  CHECK(none.error().code == -32602);
  REQUIRE(none.error().data.has_value());
  CHECK(none.error().data->text == R"({"uri":"zoo://gone"})");
  const std::string id = script.await("subscriptions/listen")->id;
  CHECK(happened(script, "abandon " + id));
  CHECK(script.messages().back() == cancelled(id));

  const std::vector<std::string> uris{"zoo://feed", "zoo://gone"};
  const mcp::Reply<mcp::Subscription> some =
      opened.client->subscribe(uris, inbox.updated());
  REQUIRE_FALSE(some.has_value());
  CHECK(some.error().data->text == R"({"uri":"zoo://gone"})");
  CHECK(sent_of(script, "notifications/cancelled") == 2);
}

TEST_CASE("a server that refuses the subscription fails it with its own error") {
  for (const mcp::Era era : {mcp::Era::modern, mcp::Era::legacy}) {
    scripted::Opened opened = open_in(era);
    REQUIRE(opened.client.has_value());
    opened.script->respond = [](scripted::Script& server, const scripted::Sent& sent) {
      if (sent.method == "subscriptions/listen" ||
          sent.method == "resources/subscribe") {
        server.deliver(scripted::error_with(sent.id, -32002, "Resource not found",
                                            R"({"uri":"zoo://gone"})"));
      }
    };
    Inbox inbox;
    const mcp::Reply<mcp::Subscription> refused =
        opened.client->subscribe("zoo://gone", inbox.updated(), inbox.ended());
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().fault == mcp::Fault::rejected);
    CHECK(refused.error().code == -32002);
    CHECK(refused.error().message == "Resource not found");
    CHECK(sent_of(*opened.script, "notifications/cancelled") == 0);
    CHECK(sent_of(*opened.script, "resources/unsubscribe") == 0);
    CHECK(inbox.ends() == 0);
  }
}

TEST_CASE("a handshake subscription that fails part way unsubscribes from the rest") {
  scripted::Opened opened = open_in(mcp::Era::legacy);
  REQUIRE(opened.client.has_value());
  opened.script->respond = [](scripted::Script& server, const scripted::Sent& sent) {
    if (sent.method == "resources/subscribe" &&
        sent.message.find("zoo://gone") != std::string::npos) {
      server.deliver(support::error(sent.id, -32002, "Resource not found"));
    } else {
      agreeing(server, sent);
    }
  };
  Inbox inbox;
  const std::vector<std::string> uris{"zoo://feed", "zoo://gone"};
  const mcp::Reply<mcp::Subscription> refused =
      opened.client->subscribe(uris, inbox.updated());
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == -32002);
  const std::vector<std::string> messages = opened.script->messages();
  REQUIRE(messages.size() >= 3);
  CHECK(messages.back().find(
            R"("method":"resources/unsubscribe","params":{"uri":"zoo://feed"})") !=
        std::string::npos);
}

TEST_CASE("a server that does not declare resources.subscribe is not asked") {
  for (const mcp::Era era : {mcp::Era::modern, mcp::Era::legacy}) {
    for (const std::string_view capabilities :
         {std::string_view{R"({"tools":{}})"}, std::string_view{R"({"resources":{}})"},
          std::string_view{R"({"resources":{"subscribe":false}})"}}) {
      scripted::Opened opened = open_in(era, capabilities);
      REQUIRE(opened.client.has_value());
      const std::size_t before = opened.script->sent().size();
      Inbox inbox;
      const mcp::Reply<mcp::Subscription> refused =
          opened.client->subscribe("zoo://feed", inbox.updated());
      REQUIRE_FALSE(refused.has_value());
      CHECK(refused.error().fault == mcp::Fault::protocol);
      CHECK(opened.script->sent().size() == before);
    }
  }
  scripted::Opened opened = open_in(mcp::Era::modern);
  Inbox inbox;
  const std::vector<std::string> nothing;
  CHECK(fault_of(opened.client->subscribe(nothing, inbox.updated())) ==
        mcp::Fault::protocol);
  CHECK(fault_of(opened.client->subscribe("", inbox.updated())) ==
        mcp::Fault::protocol);
}

TEST_CASE(
    "a subscription that ends underneath tells the caller once, after its updates") {
  struct Ending {
    std::string_view what;
    std::function<void(scripted::Script&, const std::string&)> end;
    mcp::Fault fault;
  };
  const std::array<Ending, 4> endings{
      Ending{"its stream ends",
             [](scripted::Script& script, const std::string& id) {
               script.fail(id,
                           {.fault = mcp::Fault::transport,
                            .code = 0,
                            .message = "the server ended the stream before it answered",
                            .data = std::nullopt});
             },
             mcp::Fault::transport},
      Ending{"the server ends it gracefully",
             [](scripted::Script& script, const std::string& id) {
               script.deliver(support::result(
                   id, R"({"_meta":{"io.modelcontextprotocol/subscriptionId":)" + id +
                           R"(},"resultType":"complete"})"));
             },
             mcp::Fault::transport},
      Ending{"the server cancels it",
             [](scripted::Script& script, const std::string& id) {
               script.deliver(R"({"jsonrpc":"2.0","method":"notifications/cancelled",)"
                              R"("params":{"requestId":)" +
                              id + R"(,"reason":"shutting down"}})");
             },
             mcp::Fault::transport},
      Ending{"the connection closes",
             [](scripted::Script& script, const std::string& /*id*/) {
               script.close({.fault = mcp::Fault::transport,
                             .code = 0,
                             .message = "the server's stream ended",
                             .data = std::nullopt});
             },
             mcp::Fault::transport},
  };
  for (const Ending& ending : endings) {
    INFO(ending.what);
    scripted::Opened opened = open_in(mcp::Era::modern);
    REQUIRE(opened.client.has_value());
    opened.script->respond = agreeing;
    Inbox inbox;
    mcp::Reply<mcp::Subscription> subscription =
        opened.client->subscribe("zoo://feed", inbox.updated(), inbox.ended());
    REQUIRE(subscription.has_value());
    const std::string id = opened.script->await("subscriptions/listen")->id;
    opened.script->deliver(updated(id, "zoo://feed"));
    ending.end(*opened.script, id);
    const std::optional<mcp::ClientError> why = inbox.await_end();
    REQUIRE(why.has_value());
    CHECK(why->fault == ending.fault);
    // The update came first.
    CHECK(inbox.uris() == std::vector<std::string>{"zoo://feed"});
    CHECK_FALSE(subscription->active());
    opened.script->deliver(updated(id, "zoo://feed"));
    subscription->cancel();
    CHECK(inbox.uris().size() == 1);
    CHECK(inbox.ends() == 1);
    // A stream that has ended is not cancelled.
    CHECK(sent_of(*opened.script, "notifications/cancelled") == 0);
  }
}

TEST_CASE("a handshake subscription subscribes, hears the session's updates, and "
          "unsubscribes") {
  scripted::Opened opened = open_in(mcp::Era::legacy);
  REQUIRE(opened.client.has_value());
  scripted::Script& script = *opened.script;
  script.respond = agreeing;
  Inbox first;
  Inbox second;
  mcp::Reply<mcp::Subscription> one =
      opened.client->subscribe("zoo://feed", first.updated(), first.ended());
  REQUIRE(one.has_value());
  const std::optional<scripted::Sent> subscribe = script.await("resources/subscribe");
  REQUIRE(subscribe.has_value());
  CHECK(subscribe->message == scripted::request(subscribe->id, "resources/subscribe",
                                                R"({"uri":"zoo://feed"})"));
  // A second subscription to the same URI needs no request of its own.
  mcp::Reply<mcp::Subscription> two =
      opened.client->subscribe("zoo://feed", second.updated());
  REQUIRE(two.has_value());
  CHECK(sent_of(script, "resources/subscribe") == 1);

  // Not a resource it watches, though its URI starts the same; and a part of
  // one it does.
  script.deliver(updated("", "zoo://feeding"));
  script.deliver(updated("", "zoo://feed"));
  script.deliver(updated("", "zoo://feed/today"));
  CHECK(first.await(2) == std::vector<std::string>{"zoo://feed", "zoo://feed/today"});
  CHECK(second.await(2) == std::vector<std::string>{"zoo://feed", "zoo://feed/today"});

  one->cancel();
  CHECK(sent_of(script, "resources/unsubscribe") == 0);
  two->cancel();
  const std::optional<scripted::Sent> unsubscribe =
      script.await("resources/unsubscribe");
  REQUIRE(unsubscribe.has_value());
  CHECK(unsubscribe->message == scripted::request(unsubscribe->id,
                                                  "resources/unsubscribe",
                                                  R"({"uri":"zoo://feed"})"));
  script.deliver(updated("", "zoo://feed"));
  CHECK(first.uris().size() == 2);
  CHECK(second.uris().size() == 2);
  CHECK(first.ends() == 0);
}

TEST_CASE("a handshake subscription ends with the session") {
  scripted::Opened opened = open_in(mcp::Era::legacy);
  REQUIRE(opened.client.has_value());
  opened.script->respond = agreeing;
  Inbox inbox;
  mcp::Reply<mcp::Subscription> subscription =
      opened.client->subscribe("zoo://feed", inbox.updated(), inbox.ended());
  REQUIRE(subscription.has_value());
  opened.script->close({.fault = mcp::Fault::transport,
                        .code = 0,
                        .message = "the server's stream ended",
                        .data = std::nullopt});
  const std::optional<mcp::ClientError> why = inbox.await_end();
  REQUIRE(why.has_value());
  CHECK(why->message == "the server's stream ended");
  CHECK_FALSE(subscription->active());
  // The session is gone, and so is subscribing in it.
  CHECK(fault_of(opened.client->subscribe("zoo://feed", inbox.updated())) ==
        mcp::Fault::transport);
}

TEST_CASE("a handler may call the client, and may cancel its own subscription") {
  for (const mcp::Era era : {mcp::Era::modern, mcp::Era::legacy}) {
    scripted::Opened opened = open_in(era);
    REQUIRE(opened.client.has_value());
    scripted::Script& script = *opened.script;
    script.respond = agreeing;
    mcp::Client& client = *opened.client;
    std::optional<mcp::Subscription> held;
    std::promise<std::string> read;
    Inbox inbox;
    mcp::Reply<mcp::Subscription> subscription =
        client.subscribe("zoo://feed", [&](const std::string_view uri) {
          const mcp::Reply<std::string> text = client.read<std::string>(uri);
          held->cancel();
          read.set_value(text.value_or("failed"));
        });
    REQUIRE(subscription.has_value());
    held.emplace(std::move(*subscription));
    const std::string id = era == mcp::Era::modern
                               ? script.await("subscriptions/listen")->id
                               : std::string{};
    script.deliver(updated(id, "zoo://feed"));
    std::future<std::string> reading = read.get_future();
    REQUIRE(reading.wait_for(updates::patience) == std::future_status::ready);
    CHECK(reading.get() == "fed");
    CHECK_FALSE(held->active());
    if (era == mcp::Era::modern) {
      CHECK(script.messages().back() == cancelled(id));
    } else {
      CHECK(script.await("resources/unsubscribe").has_value());
    }
    // The handler is not called again, or the promise would be set twice.
    script.deliver(updated(id, "zoo://feed"));
    mcp::Reply<mcp::Subscription> other =
        client.subscribe("zoo://feed", inbox.updated());
    REQUIRE(other.has_value());
    const std::string next = era == mcp::Era::modern
                                 ? script.await("subscriptions/listen", 2)->id
                                 : std::string{};
    script.deliver(updated(next, "zoo://feed"));
    CHECK(inbox.await(1).size() == 1);
  }
}

TEST_CASE("a handler that waits holds up only the updates after it") {
  scripted::Opened opened = open_in(mcp::Era::modern);
  REQUIRE(opened.client.has_value());
  scripted::Script& script = *opened.script;
  script.respond = agreeing;
  std::promise<void> entered;
  std::promise<void> leave;
  std::shared_future<void> leaving = leave.get_future().share();
  bool first = true;
  Inbox inbox;
  mcp::Reply<mcp::Subscription> slow =
      opened.client->subscribe("zoo://feed", [&](const std::string_view) {
        if (std::exchange(first, false)) {
          entered.set_value();
          leaving.wait();
        }
      });
  REQUIRE(slow.has_value());
  const std::string id = script.await("subscriptions/listen")->id;
  script.deliver(updated(id, "zoo://feed"));
  REQUIRE(entered.get_future().wait_for(updates::patience) ==
          std::future_status::ready);
  // While the handler runs, the client goes on, and a cancellation from another
  // thread waits for it to return.
  mcp::Reply<mcp::Subscription> other =
      opened.client->subscribe("zoo://gate", inbox.updated());
  REQUIRE(other.has_value());
  auto cancelling = std::async(std::launch::async, [&slow] { slow->cancel(); });
  CHECK(cancelling.wait_for(50ms) == std::future_status::timeout);
  leave.set_value();
  REQUIRE(cancelling.wait_for(updates::patience) == std::future_status::ready);
  script.deliver(updated(script.await("subscriptions/listen", 2)->id, "zoo://gate"));
  CHECK(inbox.await(1).size() == 1);
}

TEST_CASE("an update the same as one that waits is dropped") {
  scripted::Opened opened = open_in(mcp::Era::modern);
  REQUIRE(opened.client.has_value());
  scripted::Script& script = *opened.script;
  script.respond = agreeing;
  std::promise<void> entered;
  std::promise<void> leave;
  std::shared_future<void> leaving = leave.get_future().share();
  bool first = true;
  Inbox inbox;
  const mcp::ResourceUpdated keep = inbox.updated();
  mcp::Reply<mcp::Subscription> subscription =
      opened.client->subscribe("zoo://feed", [&](const std::string_view uri) {
        keep(uri);
        if (std::exchange(first, false)) {
          entered.set_value();
          leaving.wait();
        }
      });
  REQUIRE(subscription.has_value());
  const std::string id = script.await("subscriptions/listen")->id;
  script.deliver(updated(id, "zoo://feed"));
  REQUIRE(entered.get_future().wait_for(updates::patience) ==
          std::future_status::ready);
  // The one that runs no longer waits.
  for (const std::string_view uri :
       {"zoo://feed", "zoo://feed/a", "zoo://feed", "zoo://feed/b", "zoo://feed/a"}) {
    script.deliver(updated(id, uri));
  }
  leave.set_value();
  CHECK(inbox.await(4) == std::vector<std::string>{"zoo://feed", "zoo://feed",
                                                   "zoo://feed/a", "zoo://feed/b"});
  // Once it has been handed over, the same update waits again.
  script.deliver(updated(id, "zoo://feed/a"));
  CHECK(inbox.await(5).back() == "zoo://feed/a");
}

TEST_CASE("a cancellation waits for a handler that cancelled its own subscription") {
  scripted::Opened opened = open_in(mcp::Era::modern);
  REQUIRE(opened.client.has_value());
  scripted::Script& script = *opened.script;
  script.respond = agreeing;
  std::optional<mcp::Subscription> held;
  std::promise<void> entered;
  std::promise<void> leave;
  std::shared_future<void> leaving = leave.get_future().share();
  mcp::Reply<mcp::Subscription> subscription =
      opened.client->subscribe("zoo://feed", [&](const std::string_view) {
        held->cancel();
        entered.set_value();
        leaving.wait();
      });
  REQUIRE(subscription.has_value());
  held.emplace(std::move(*subscription));
  script.deliver(updated(script.await("subscriptions/listen")->id, "zoo://feed"));
  REQUIRE(entered.get_future().wait_for(updates::patience) ==
          std::future_status::ready);
  // The subscription is cancelled already, and its handler still runs.
  auto cancelling = std::async(std::launch::async, [&held] { held->cancel(); });
  CHECK(cancelling.wait_for(50ms) == std::future_status::timeout);
  leave.set_value();
  REQUIRE(cancelling.wait_for(updates::patience) == std::future_status::ready);
  CHECK(sent_of(script, "notifications/cancelled") == 1);
}

TEST_CASE("a subscription that ends on its own is released before the caller hears") {
  for (const mcp::Era era : {mcp::Era::modern, mcp::Era::legacy}) {
    INFO((era == mcp::Era::modern ? "2026-07-28" : "handshake"));
    scripted::Opened opened = open_in(era);
    REQUIRE(opened.client.has_value());
    scripted::Script& script = *opened.script;
    script.respond = agreeing;
    const std::string_view release =
        era == mcp::Era::modern ? "notifications/cancelled" : "resources/unsubscribe";
    std::promise<void> entered;
    std::promise<void> leave;
    std::shared_future<void> leaving = leave.get_future().share();
    bool first = true;
    std::promise<std::size_t> released_at_end;
    mcp::Reply<mcp::Subscription> subscription = opened.client->subscribe(
        "zoo://feed",
        [&](const std::string_view) {
          if (std::exchange(first, false)) {
            entered.set_value();
            leaving.wait();
          }
        },
        [&](const mcp::ClientError&) {
          released_at_end.set_value(sent_of(script, release));
        });
    REQUIRE(subscription.has_value());
    const std::string id = era == mcp::Era::modern
                               ? script.await("subscriptions/listen")->id
                               : std::string{};
    script.deliver(updated(id, "zoo://feed"));
    REQUIRE(entered.get_future().wait_for(updates::patience) ==
            std::future_status::ready);
    // The handler falls more than 1024 updates behind, which ends the
    // subscription while the caller keeps its handle.
    for (std::size_t index = 0; index <= 1024; ++index) {
      script.deliver(updated(id, "zoo://feed/" + std::to_string(index)));
    }
    leave.set_value();
    std::future<std::size_t> ending = released_at_end.get_future();
    REQUIRE(ending.wait_for(updates::patience) == std::future_status::ready);
    CHECK(ending.get() == 1);
    CHECK_FALSE(subscription->active());
    // Once is enough.
    subscription->cancel();
    CHECK(sent_of(script, release) == 1);
  }
}

TEST_CASE("a handshake cancellation waits for resources/unsubscribe a few seconds") {
  auto script = std::make_shared<scripted::Script>();
  script->respond =
      scripted::answering({{"initialize", initialized_with(subscribing)}});
  mcp::ClientOptions with = scripted::options(mcp::Era::legacy);
  // Calls wait for ever.
  with.timeout = 0ms;
  mcp::Reply<mcp::Client> client = scripted::open(script, with);
  REQUIRE(client.has_value());
  // The server never answers resources/unsubscribe.
  script->respond = scripted::answering({{"resources/subscribe", "{}"}});
  Inbox inbox;
  mcp::Reply<mcp::Subscription> subscription =
      client->subscribe("zoo://feed", inbox.updated());
  REQUIRE(subscription.has_value());
  const auto started = std::chrono::steady_clock::now();
  auto cancelling =
      std::async(std::launch::async, [&subscription] { subscription->cancel(); });
  const bool returned =
      cancelling.wait_for(updates::patience) == std::future_status::ready;
  const auto waited = std::chrono::steady_clock::now() - started;
  // Were it still waiting, closing the client would end the wait.
  client = std::unexpected(mcp::ClientError{});
  cancelling.wait();
  CHECK(returned);
  CHECK(waited >= 4s);
  CHECK(sent_of(*script, "resources/unsubscribe") == 1);
}

TEST_CASE("subscribing to several URIs in a handshake session has one time limit") {
  scripted::Opened opened = open_in(mcp::Era::legacy);
  REQUIRE(opened.client.has_value());
  scripted::Script& script = *opened.script;
  std::mutex mutex;
  std::vector<std::thread> answering;
  script.respond = [&](scripted::Script& server, const scripted::Sent& sent) {
    if (sent.method != "resources/subscribe") {
      agreeing(server, sent);
      return;
    }
    // Each URI takes the server 150 ms.
    const std::scoped_lock lock{mutex};
    answering.emplace_back([&server, id = sent.id] {
      std::this_thread::sleep_for(150ms);
      server.deliver(support::result(id, "{}"));
    });
  };
  Inbox inbox;
  const std::vector<std::string> uris{"zoo://feed", "zoo://gate", "zoo://pond"};
  const mcp::Reply<mcp::Subscription> late =
      opened.client->subscribe(uris, inbox.updated(), {.timeout = 400ms});
  {
    const std::scoped_lock lock{mutex};
    for (std::thread& each : answering) {
      each.join();
    }
  }
  REQUIRE_FALSE(late.has_value());
  CHECK(late.error().fault == mcp::Fault::timeout);
  // What it subscribed to before it ran out of time is unsubscribed.
  CHECK(sent_of(script, "resources/unsubscribe") == 2);
}

TEST_CASE("destroying a handle ends its subscription, and destroying the client ends "
          "them all quietly") {
  for (const mcp::Era era : {mcp::Era::modern, mcp::Era::legacy}) {
    scripted::Opened opened = open_in(era);
    REQUIRE(opened.client.has_value());
    std::shared_ptr<scripted::Script> script = opened.script;
    script->respond = agreeing;
    Inbox inbox;
    {
      const mcp::Reply<mcp::Subscription> scoped =
          opened.client->subscribe("zoo://feed", inbox.updated());
      REQUIRE(scoped.has_value());
    }
    CHECK(sent_of(*script, era == mcp::Era::modern ? "notifications/cancelled"
                                                   : "resources/unsubscribe") == 1);

    mcp::Reply<mcp::Subscription> kept =
        opened.client->subscribe("zoo://feed", inbox.updated(), inbox.ended());
    REQUIRE(kept.has_value());
    mcp::Subscription moved = std::move(*kept);
    CHECK(moved.active());
    CHECK_FALSE(kept->active());
    const std::size_t before = script->sent().size();
    opened.client = std::unexpected(mcp::ClientError{});
    CHECK_FALSE(moved.active());
    moved.cancel();
    CHECK(script->sent().size() == before);
    CHECK(inbox.ends() == 0);
    // A handle made empty by the default constructor does nothing either.
    mcp::Subscription empty;
    CHECK_FALSE(empty.active());
    CHECK(empty.uris().empty());
    empty = std::move(moved);
  }
}

TEST_CASE("subscribing waits for the acknowledgment as long as the call allows") {
  scripted::Opened opened = open_in(mcp::Era::modern);
  REQUIRE(opened.client.has_value());
  Inbox inbox;
  const mcp::Reply<mcp::Subscription> late =
      opened.client->subscribe("zoo://feed", inbox.updated(), {.timeout = 20ms});
  REQUIRE_FALSE(late.has_value());
  CHECK(late.error().fault == mcp::Fault::timeout);
  const std::string id = opened.script->await("subscriptions/listen")->id;
  CHECK(opened.script->messages().back() == cancelled(id));

  std::stop_source stop;
  opened.script->respond = [&stop](scripted::Script&, const scripted::Sent& sent) {
    if (sent.method == "subscriptions/listen") {
      stop.request_stop();
    }
  };
  const mcp::Reply<mcp::Subscription> stopped = opened.client->subscribe(
      "zoo://feed", inbox.updated(), {.stop = stop.get_token()});
  REQUIRE_FALSE(stopped.has_value());
  CHECK(stopped.error().fault == mcp::Fault::cancelled);
  CHECK(sent_of(*opened.script, "notifications/cancelled") == 2);
}

TEST_CASE("a subscription by declaration makes its URI as a read does") {
  scripted::Opened opened = open_in(mcp::Era::modern);
  REQUIRE(opened.client.has_value());
  opened.script->respond = agreeing;
  Inbox inbox;
  mcp::Reply<mcp::Subscription> note =
      opened.client->subscribe<^^watched::note>({.name = "to do"}, inbox.updated());
  REQUIRE(note.has_value());
  CHECK(std::ranges::equal(note->uris(), std::vector<std::string>{"notes://to%20do"}));
  mcp::Reply<mcp::Subscription> feed =
      opened.client->subscribe<^^watched::feed>(inbox.updated(), inbox.ended());
  REQUIRE(feed.has_value());
  CHECK(std::ranges::equal(feed->uris(), std::vector<std::string>{"zoo://feed"}));
  CHECK(uris_of(opened.script->await("subscriptions/listen", 2)->message) ==
        R"(["zoo://feed"])");
}

// Over HTTP, against a scripted HTTP client.

namespace {

// Messages for one event stream of the scripted server, which the test hands
// over and the stream's thread writes, until the test ends it or the client
// closes it.
class Feed {
public:
  void push(std::string message) {
    {
      const std::scoped_lock lock{mutex_};
      messages_.push_back(std::move(message));
    }
    changed_.notify_all();
  }

  void finish() {
    {
      const std::scoped_lock lock{mutex_};
      finished_ = true;
    }
    changed_.notify_all();
  }

  // Writes the stream. Returns whether the client closed it.
  bool serve(fake::Exchange& exchange) {
    exchange.events();
    std::unique_lock lock{mutex_};
    for (;;) {
      changed_.wait(lock, exchange.stop(),
                    [this] { return finished_ || !messages_.empty(); });
      if (exchange.stop().stop_requested()) {
        closed_ = true;
        changed_.notify_all();
        return true;
      }
      if (messages_.empty()) {
        return false;
      }
      std::string message = std::move(messages_.front());
      messages_.pop_front();
      lock.unlock();
      exchange.event(message);
      lock.lock();
    }
  }

  // Waits until the client has closed the stream.
  [[nodiscard]] bool await_closed() {
    std::unique_lock lock{mutex_};
    return changed_.wait_for(lock, fake::patience, [this] { return closed_; });
  }

private:
  std::mutex mutex_;
  std::condition_variable_any changed_;
  std::deque<std::string> messages_;
  bool finished_{};
  bool closed_{};
};

fake::Respond http_server(const mcp::Era era, Feed& feed) {
  auto results = std::make_shared<fake::Respond>(
      fake::serving({{"server/discover", discovered_with(subscribing)},
                     {"initialize", initialized_with(subscribing)},
                     {"resources/subscribe", "{}"},
                     {"resources/unsubscribe", "{}"}}));
  return [era, &feed, results](const fake::Request& request,
                               fake::Exchange& exchange) -> mcp::Reply<void> {
    if (era == mcp::Era::modern && request.rpc() == "subscriptions/listen") {
      feed.push(acknowledged(request.id(), uris_of(request.body)));
      feed.serve(exchange);
      return {};
    }
    if (era == mcp::Era::legacy && request.method == "GET") {
      feed.serve(exchange);
      return {};
    }
    return (*results)(request, exchange);
  };
}

mcp::Reply<mcp::Client> open_http(fake::Http& http, const mcp::Era era,
                                  const mcp::Resumption resumption = {}) {
  return mcp::Client::open(
      mcp::http_channel(std::string{fake::url}, http, {}, resumption),
      fake::options(era));
}

} // namespace

TEST_CASE("over HTTP a 2026-07-28 subscription is the stream of its request") {
  fake::Http http;
  Feed feed;
  http.answer(http_server(mcp::Era::modern, feed));
  mcp::Reply<mcp::Client> client = open_http(http, mcp::Era::modern);
  REQUIRE(client.has_value());
  Inbox inbox;
  mcp::Reply<mcp::Subscription> subscription =
      client->subscribe("zoo://feed", inbox.updated(), inbox.ended());
  REQUIRE(subscription.has_value());
  const std::optional<fake::Request> listen = http.await_rpc("subscriptions/listen");
  REQUIRE(listen.has_value());
  CHECK(listen->header("Accept") == "application/json, text/event-stream");
  CHECK(listen->header("Mcp-Method") == "subscriptions/listen");
  CHECK(listen->header("MCP-Protocol-Version") == "2026-07-28");
  feed.push(updated(listen->id(), "zoo://feed"));
  CHECK(inbox.await(1) == std::vector<std::string>{"zoo://feed"});
  // Closing the stream is the cancellation.
  subscription->cancel();
  CHECK(feed.await_closed());
  CHECK(std::ranges::count(http.methods(), std::string{"notifications/cancelled"}) ==
        0);
  CHECK(inbox.ends() == 0);
}

TEST_CASE("over HTTP a 2026-07-28 subscription whose stream ends tells the caller") {
  fake::Http http;
  Feed feed;
  http.answer(http_server(mcp::Era::modern, feed));
  mcp::Reply<mcp::Client> client = open_http(http, mcp::Era::modern);
  REQUIRE(client.has_value());
  Inbox inbox;
  mcp::Reply<mcp::Subscription> subscription =
      client->subscribe("zoo://feed", inbox.updated(), inbox.ended());
  REQUIRE(subscription.has_value());
  feed.push(updated(http.await_rpc("subscriptions/listen")->id(), "zoo://feed"));
  feed.finish();
  const std::optional<mcp::ClientError> why = inbox.await_end();
  REQUIRE(why.has_value());
  CHECK(why->fault == mcp::Fault::transport);
  CHECK(inbox.uris() == std::vector<std::string>{"zoo://feed"});
  CHECK_FALSE(subscription->active());
}

TEST_CASE("over HTTP a 2026-07-28 subscription that the server cancels closes its "
          "stream") {
  fake::Http http;
  Feed feed;
  http.answer(http_server(mcp::Era::modern, feed));
  mcp::Reply<mcp::Client> client = open_http(http, mcp::Era::modern);
  REQUIRE(client.has_value());
  Inbox inbox;
  mcp::Reply<mcp::Subscription> subscription =
      client->subscribe("zoo://feed", inbox.updated(), inbox.ended());
  REQUIRE(subscription.has_value());
  const std::string id = http.await_rpc("subscriptions/listen")->id();
  feed.push(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{)"
            R"("requestId":)" +
            id + R"(,"reason":"shutting down"}})");
  REQUIRE(inbox.await_end().has_value());
  // The server leaves the stream open, and the caller keeps the handle.
  CHECK(feed.await_closed());
  CHECK_FALSE(subscription->active());
  CHECK(std::ranges::count(http.methods(), std::string{"notifications/cancelled"}) ==
        0);
}

TEST_CASE("over HTTP a handshake subscription hears the session's GET stream") {
  fake::Http http;
  Feed feed;
  http.answer(http_server(mcp::Era::legacy, feed));
  mcp::Reply<mcp::Client> client = open_http(http, mcp::Era::legacy);
  REQUIRE(client.has_value());
  Inbox inbox;
  mcp::Reply<mcp::Subscription> subscription =
      client->subscribe("zoo://feed", inbox.updated(), inbox.ended());
  REQUIRE(subscription.has_value());
  const std::optional<fake::Request> subscribe = http.await_rpc("resources/subscribe");
  REQUIRE(subscribe.has_value());
  CHECK(subscribe->header("Mcp-Session-Id") == "s1");
  feed.push(updated("", "zoo://gate"));
  feed.push(updated("", "zoo://feed"));
  CHECK(inbox.await(1) == std::vector<std::string>{"zoo://feed"});
  subscription->cancel();
  CHECK(http.await_rpc("resources/unsubscribe").has_value());
  CHECK(inbox.ends() == 0);
}

TEST_CASE("over HTTP a handshake subscription needs the session's own stream") {
  // The server answers the session's GET with 405, as fake::serving does.
  fake::Http http;
  http.answer(fake::serving(
      {{"initialize", initialized_with(subscribing)}, {"resources/subscribe", "{}"}}));
  mcp::Reply<mcp::Client> client = open_http(http, mcp::Era::legacy);
  REQUIRE(client.has_value());
  Inbox inbox;
  const mcp::Reply<mcp::Subscription> refused =
      client->subscribe("zoo://feed", inbox.updated());
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().fault == mcp::Fault::transport);
  CHECK(refused.error().message.find("HTTP 405") != std::string::npos);
  // Nothing stays subscribed.
  CHECK(std::ranges::count(http.methods(), std::string{"resources/subscribe"}) ==
        std::ranges::count(http.methods(), std::string{"resources/unsubscribe"}));
  // A stream the server does not offer is not asked for again.
  CHECK(fault_of(client->subscribe("zoo://feed", inbox.updated())) ==
        mcp::Fault::transport);
  CHECK(std::ranges::count(http.methods(), std::string{"GET"}) == 1);
}

TEST_CASE("over HTTP a handshake subscription ends when the session's stream is "
          "lost and a later one opens it again") {
  fake::Http http;
  Feed first;
  Feed second;
  const auto legacy =
      std::make_shared<fake::Respond>(http_server(mcp::Era::legacy, first));
  std::mutex mutex;
  int gets = 0;
  bool down = false;
  http.answer([&](const fake::Request& request, fake::Exchange& exchange) {
    if (request.method == "GET") {
      std::unique_lock lock{mutex};
      ++gets;
      if (gets > 1 && down) {
        // The stream cannot be opened again, for now.
        exchange.start(503);
        return mcp::Reply<void>{};
      }
      if (gets > 1) {
        lock.unlock();
        second.serve(exchange);
        return mcp::Reply<void>{};
      }
      down = true;
    }
    return (*legacy)(request, exchange);
  });
  mcp::Reply<mcp::Client> client = open_http(
      http, mcp::Era::legacy, {.delay = 1ms, .attempts = 2, .listen_patience = 2s});
  REQUIRE(client.has_value());
  Inbox inbox;
  mcp::Reply<mcp::Subscription> subscription =
      client->subscribe("zoo://feed", inbox.updated(), inbox.ended());
  REQUIRE(subscription.has_value());
  first.push(updated("", "zoo://feed"));
  REQUIRE(inbox.await(1).size() == 1);
  first.finish();
  const std::optional<mcp::ClientError> why = inbox.await_end();
  REQUIRE(why.has_value());
  CHECK(why->fault == mcp::Fault::transport);
  CHECK_FALSE(subscription->active());
  // The server is told, though the caller keeps the handle.
  CHECK(http.await_rpc("resources/unsubscribe").has_value());
  {
    const std::scoped_lock lock{mutex};
    // The first GET, and two attempts to open it again.
    CHECK(gets == 3);
    down = false;
  }
  // Calls go on, and a later subscription opens the stream again.
  Inbox later;
  mcp::Reply<mcp::Subscription> again =
      client->subscribe("zoo://feed", later.updated(), later.ended());
  REQUIRE(again.has_value());
  CHECK(again->active());
  second.push(updated("", "zoo://feed"));
  CHECK(later.await(1) == std::vector<std::string>{"zoo://feed"});
  const std::scoped_lock lock{mutex};
  CHECK(gets == 4);
}

TEST_CASE("over HTTP a session's GET that needs authorization says so") {
  fake::Http http;
  Feed feed;
  const auto legacy =
      std::make_shared<fake::Respond>(http_server(mcp::Era::legacy, feed));
  std::atomic<bool> authorized{false};
  http.answer([&](const fake::Request& request, fake::Exchange& exchange) {
    if (request.method == "GET" && !authorized) {
      exchange.start(401,
                     {{.name = "WWW-Authenticate", .value = R"(Bearer realm="zoo")"}});
      return mcp::Reply<void>{};
    }
    return (*legacy)(request, exchange);
  });
  mcp::Reply<mcp::Client> client = open_http(http, mcp::Era::legacy);
  REQUIRE(client.has_value());
  Inbox inbox;
  const mcp::Reply<mcp::Subscription> refused =
      client->subscribe("zoo://feed", inbox.updated());
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().fault == mcp::Fault::unauthorized);
  REQUIRE(refused.error().data.has_value());
  CHECK(refused.error().data->text == R"("Bearer realm=\"zoo\"")");
  // Once the client is authorized, a later subscription opens the stream.
  authorized = true;
  mcp::Reply<mcp::Subscription> subscription =
      client->subscribe("zoo://feed", inbox.updated());
  REQUIRE(subscription.has_value());
  feed.push(updated("", "zoo://feed"));
  CHECK(inbox.await(1) == std::vector<std::string>{"zoo://feed"});
}

TEST_CASE("over HTTP a 404 to a session's GET once its stream was open ends the "
          "session") {
  fake::Http http;
  Feed feed;
  const auto legacy =
      std::make_shared<fake::Respond>(http_server(mcp::Era::legacy, feed));
  std::atomic<int> gets{0};
  http.answer([&](const fake::Request& request, fake::Exchange& exchange) {
    if (request.method == "GET" && ++gets > 1) {
      // The server has forgotten the session.
      exchange.start(404);
      return mcp::Reply<void>{};
    }
    return (*legacy)(request, exchange);
  });
  mcp::Reply<mcp::Client> client = open_http(
      http, mcp::Era::legacy, {.delay = 1ms, .attempts = 2, .listen_patience = 2s});
  REQUIRE(client.has_value());
  Inbox inbox;
  mcp::Reply<mcp::Subscription> subscription =
      client->subscribe("zoo://feed", inbox.updated(), inbox.ended());
  REQUIRE(subscription.has_value());
  feed.finish();
  const std::optional<mcp::ClientError> why = inbox.await_end();
  REQUIRE(why.has_value());
  CHECK(why->message == "the server no longer knows the session (HTTP 404)");
  CHECK(gets == 2);
  const mcp::Reply<std::vector<mcp::Tool>> tools = client->list_tools();
  REQUIRE_FALSE(tools.has_value());
  CHECK(tools.error().message == "the server no longer knows the session (HTTP 404)");
}

// Against this library's own server, in the same process.

namespace {

constexpr std::array<mcp::Era, 3> eras{mcp::Era::modern, mcp::Era::legacy,
                                       mcp::Era::automatic};

mcp::Server aviary_server() {
  mcp::Server server{"aviary", "1.0.0"};
  server.add<^^aviary>();
  return server;
}

mcp::ClientOptions options(const mcp::Era era) {
  return {.name = "zoo", .version = "0.3.0", .era = era};
}

} // namespace

TEST_CASE("a subscription hears the updates the server announces, in each era") {
  const mcp::Server server = aviary_server();
  for (const mcp::Era era : eras) {
    INFO(static_cast<int>(era));
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());
    Inbox feed;
    Inbox both;
    mcp::Reply<mcp::Subscription> one = client->subscribe("zoo://feed", feed.updated());
    REQUIRE(one.has_value());
    const std::vector<std::string> uris{"zoo://feed", "zoo://gate"};
    mcp::Reply<mcp::Subscription> two = client->subscribe(uris, both.updated());
    REQUIRE(two.has_value());

    server.resource_updated("zoo://gate");
    server.resource_updated("zoo://feed");
    CHECK(both.await(2) == std::vector<std::string>{"zoo://gate", "zoo://feed"});
    CHECK(feed.await(1) == std::vector<std::string>{"zoo://feed"});

    one->cancel();
    server.resource_updated("zoo://feed");
    CHECK(both.await(3).size() == 3);
    CHECK(feed.uris().size() == 1);
  }
}

TEST_CASE("a URI the server has no resource for fails the subscription, in each era") {
  const mcp::Server server = aviary_server();
  for (const mcp::Era era : {mcp::Era::modern, mcp::Era::legacy}) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());
    Inbox inbox;
    const mcp::Reply<mcp::Subscription> refused =
        client->subscribe("zoo://nowhere", inbox.updated());
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().fault == mcp::Fault::rejected);
    CHECK(refused.error().code == (era == mcp::Era::modern ? -32602 : -32002));
    REQUIRE(refused.error().data.has_value());
    CHECK(refused.error().data->text.find("zoo://nowhere") != std::string::npos);
  }
}

TEST_CASE("a handler reads the resource again through the client, in each era") {
  const mcp::Server server = aviary_server();
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());
    mcp::Client& open = *client;
    std::optional<mcp::Subscription> held;
    std::mutex mutex;
    std::vector<std::string> read;
    std::promise<void> done;
    mcp::Reply<mcp::Subscription> subscription =
        open.subscribe<^^aviary::note>({.name = "a"}, [&](const std::string_view uri) {
          const mcp::Reply<std::string> text = open.read<std::string>(uri);
          {
            const std::scoped_lock lock{mutex};
            read.push_back(text.value_or("failed"));
          }
          held->cancel();
          done.set_value();
        });
    REQUIRE(subscription.has_value());
    held.emplace(std::move(*subscription));
    server.resource_updated("notes://a");
    REQUIRE(done.get_future().wait_for(updates::patience) == std::future_status::ready);
    CHECK_FALSE(held->active());
    // The client goes on.
    CHECK(open.read<std::string>("zoo://gate") == "open");
    server.resource_updated("notes://a");
    const std::scoped_lock lock{mutex};
    CHECK(read == std::vector<std::string>{"note a"});
  }
}

TEST_CASE("destroying the client with subscriptions open, in each era") {
  const mcp::Server server = aviary_server();
  for (const mcp::Era era : eras) {
    std::optional<mcp::Reply<mcp::Client>> client{mcp::connect(server, options(era))};
    REQUIRE(client->has_value());
    Inbox inbox;
    mcp::Reply<mcp::Subscription> one =
        (*client)->subscribe<^^aviary::feed>(inbox.updated(), inbox.ended());
    mcp::Reply<mcp::Subscription> two =
        (*client)->subscribe("zoo://gate", inbox.updated());
    REQUIRE(one.has_value());
    REQUIRE(two.has_value());
    client.reset();
    CHECK_FALSE(one->active());
    CHECK_FALSE(two->active());
    server.resource_updated("zoo://feed");
    one->cancel();
    CHECK(inbox.ends() == 0);
    CHECK(inbox.uris().empty());
  }
}
