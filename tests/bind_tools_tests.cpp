#include "scripted.hpp"
#include "support.hpp"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <mcp/bind_tools.hpp>
#include <memory>
#include <schemacpp/tools.hpp>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Names = std::vector<std::string>;
constexpr auto catalog =
    R"({"tools":[{"name":"probe","inputSchema":{"type":"object"}}]})";

struct Session {
  std::shared_ptr<scripted::Script> script;
  std::shared_ptr<mcp::Client> client;

  Session() {
    auto opened = scripted::open_in(mcp::Era::modern);
    REQUIRE(opened.client);
    script = std::move(opened.script);
    client = std::make_shared<mcp::Client>(std::move(*opened.client));
    script->respond = scripted::answering({{"tools/list", catalog}});
  }

  auto calls() const {
    return std::ranges::count(script->sent(), std::string_view{"tools/call"},
                              &scripted::Sent::method);
  }
};

} // namespace

TEST_CASE("bind_tools keeps a selected batch alive and dispatches under server names") {
  mcp::Server server{"sample", "1"};
  server.add<^^sample>();
  REQUIRE(server.status());
  std::vector<double> progress;
  auto opened = mcp::connect(server);
  REQUIRE(opened);
  auto client = std::make_shared<mcp::Client>(std::move(*opened));
  std::weak_ptr<mcp::Client> weak = client;
  {
    auto bound = mcp::bind_tools(
        std::move(client),
        {.prefix = "srv__",
         .allowlist = Names{"count", "refuse"},
         .call_options = {.progress = [&](const mcp::ProgressReport& report) {
           progress.push_back(report.progress);
         }}});
    REQUIRE(bound);
    REQUIRE(bound->size() == 2);
    CHECK(bound->front().name == "srv__refuse");
    CHECK(bound->back().name == "srv__count");
    auto set = schemacpp::ToolSet<>::make(std::move(*bound));
    REQUIRE(set);
    CHECK_FALSE(weak.expired());
    const auto counted = set->invoke("srv__count", R"({"steps":3})");
    REQUIRE(counted);
    CHECK(counted->text == "3");
    CHECK(progress == std::vector<double>{1, 2, 3});
    const auto refused = set->invoke("srv__refuse", "{}");
    REQUIRE_FALSE(refused);
    CHECK(refused.error().stage == schemacpp::ErrorStage::handler);
    CHECK(refused.error().model_message == "not today");
  }
  CHECK(weak.expired());
}

TEST_CASE_METHOD(Session, "bind_tools preserves contracts across discovery pages") {
  script->respond = [](scripted::Script& channel, const scripted::Sent& sent) {
    const auto page =
        sent.message.contains(R"("cursor":"next")")
            ? R"({"tools":[{"name":"b","inputSchema":{},"annotations":{"title":"B"}}]})"
            : R"({"nextCursor":"next","tools":[{"name":"a","description":"first","title":"A",)"
              R"("inputSchema":{"type":"object"},"outputSchema":{"type":"integer"}}]})";
    channel.deliver(support::result(sent.id, page));
  };
  const auto tools = mcp::bind_tools(client);
  REQUIRE(tools);
  REQUIRE(tools->size() == 2);
  const auto& first = tools->front();
  CHECK(first.name == "a");
  CHECK(first.title == "A");
  CHECK(first.description == "first");
  CHECK(first.input_schema.text == R"({"type":"object"})");
  REQUIRE(first.output_schema);
  CHECK(first.output_schema->text == R"({"type":"integer"})");
  CHECK(tools->back().title == "B");
  CHECK_FALSE(tools->back().output_schema);
}

TEST_CASE_METHOD(Session, "bind_tools distinguishes no selection from invalid names") {
  REQUIRE_FALSE(mcp::bind_tools(nullptr));
  const auto none = mcp::bind_tools(client, {.allowlist = Names{}});
  REQUIRE(none);
  CHECK(none->empty());
  for (const auto& names : {Names{""}, Names{"probe", "probe"}, Names{"srv__probe"}}) {
    const auto bad = mcp::bind_tools(client, {.prefix = "srv__", .allowlist = names});
    REQUIRE_FALSE(bad);
    CHECK(bad.error().fault == mcp::Fault::protocol);
  }
  for (const auto* list :
       {R"({"tools":[{"name":"","inputSchema":{}}]})",
        R"({"tools":[{"name":"x","inputSchema":{}},{"name":"x","inputSchema":{}}]})"}) {
    script->respond = scripted::answering({{"tools/list", list}});
    const auto bad = mcp::bind_tools(client, {.prefix = "srv__"});
    REQUIRE_FALSE(bad);
    CHECK(bad.error().fault == mcp::Fault::protocol);
  }
}

TEST_CASE_METHOD(Session,
                 "bind_tools preserves JSON and text without exposing binary content") {
  const auto tools = mcp::bind_tools(client);
  REQUIRE(tools);
  REQUIRE(tools->size() == 1);
  const auto check = [&](std::string result, std::string_view expected) {
    CAPTURE(result);
    script->respond = scripted::answering({{"tools/call", std::move(result)}});
    const auto reply = tools->front().invoke("{}");
    REQUIRE(reply);
    CHECK(reply->text == expected);
  };
  check(R"({"content":[{"type":"text","text":"ignored"}],"structuredContent":[1,2]})",
        "[1,2]");
  check(R"({"content":[]})", "{}");
  check(R"({"content":[{"type":"text","text":""}]})", R"("")");
  check(R"({"content":[{"type":"text","text":"{\"a\":1}"}]})", R"("{\"a\":1}")");
  check(
      R"({"content":[{"type":"text","text":""},{"type":"text","text":"42"},)"
      R"({"type":"image","data":"AAAA","mimeType":"image/png"},{"type":"text","text":"end"}]})",
      R"("\n42\nend")");
  check(R"({"content":[{"type":"image","data":"AAAA","mimeType":"image/png"}]})",
        R"("[non-text content omitted]")");
}

TEST_CASE_METHOD(
    Session, "bind_tools separates bad arguments, tool errors and client diagnostics") {
  const auto tools = mcp::bind_tools(client);
  REQUIRE(tools);
  REQUIRE(tools->size() == 1);
  const auto& probe = tools->front();
  for (const auto* arguments : {"{broken", "[]", "null"}) {
    const auto bad = probe.invoke(arguments);
    REQUIRE_FALSE(bad);
    CHECK(bad.error().stage == schemacpp::ErrorStage::arguments);
    CHECK_FALSE(bad.error().model_message.empty());
  }
  CHECK(calls() == 0);
  int expected_calls = 1;
  SECTION("tool failure takes precedence over structured content") {
    script->respond = scripted::answering(
        {{"tools/call",
          R"({"content":[],"isError":true,"structuredContent":{"private":1}})"}});
    const auto failed = probe.invoke("{}");
    REQUIRE_FALSE(failed);
    CHECK(failed.error().model_message == "the tool failed");
  }
  SECTION("JSON-RPC rejection") {
    script->respond = [](scripted::Script& channel, const scripted::Sent& sent) {
      channel.deliver(
          scripted::error_with(sent.id, -32603, "private path", R"({"secret":1})"));
    };
    const auto failed = probe.invoke("{}");
    REQUIRE_FALSE(failed);
    CHECK(failed.error().stage == schemacpp::ErrorStage::handler);
    CHECK(failed.error().message == "private path");
    CHECK(failed.error().model_message.empty());
  }
  SECTION("the modern client can refresh routing and resend once") {
    script->respond = [](scripted::Script& channel, const scripted::Sent& sent) {
      if (sent.method == "tools/list") {
        channel.deliver(support::result(sent.id, catalog));
      } else {
        channel.deliver(support::error(sent.id, -32020, "header mismatch"));
      }
    };
    const auto failed = probe.invoke("{}");
    REQUIRE_FALSE(failed);
    CHECK(failed.error().model_message.empty());
    expected_calls = 2;
  }
  SECTION("lost connection") {
    script->respond = [](scripted::Script& channel, const scripted::Sent&) {
      channel.close({.fault = mcp::Fault::transport, .message = "private endpoint"});
    };
    const auto failed = probe.invoke("{}");
    REQUIRE_FALSE(failed);
    CHECK(failed.error().message == "private endpoint");
    CHECK(failed.error().model_message.empty());
  }
  CHECK(calls() == expected_calls);
}

TEST_CASE_METHOD(Session, "bind_tools forwards cancellation and timeouts") {
  std::stop_source stop;
  const mcp::BindToolsOptions options{
      .call_options = {.stop = stop.get_token(),
                       .timeout = std::chrono::milliseconds{100}}};
  const auto tools = mcp::bind_tools(client, options);
  REQUIRE(tools);
  REQUIRE(tools->size() == 1);
  const auto timeout = tools->front().invoke("{}");
  REQUIRE_FALSE(timeout);
  CHECK(timeout.error().stage == schemacpp::ErrorStage::handler);
  CHECK(timeout.error().model_message.empty());
  CHECK(calls() == 1);

  stop.request_stop();
  const auto cancelled = tools->front().invoke("{}");
  REQUIRE_FALSE(cancelled);
  CHECK(cancelled.error().model_message.empty());
  CHECK(calls() == 1);

  const auto discovery = mcp::bind_tools(client, options);
  REQUIRE_FALSE(discovery);
  CHECK(discovery.error().fault == mcp::Fault::cancelled);
}
