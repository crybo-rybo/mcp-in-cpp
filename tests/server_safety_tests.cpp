// Lifetime safety at borrowing boundaries (#40) and compile-time registration
// checks for Server::add<Entity>() (#41).
#include "support.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <mcp/client.hpp>
#include <mcp/http.hpp>
#include <mcp/mcp.hpp>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace safety {

int plain(int value) { return value; }

inline constexpr int not_callable = 42;

namespace helpers {
int helper() { return 1; }
} // namespace helpers

namespace empty {}

namespace resource_only {
[[= mcp::resource{.uri = "safety://note", .description = "A note"}]] inline std::string
    note() {
  return "hello";
}
} // namespace resource_only

namespace prompt_only {
[[= mcp::prompt{"Say hello"}]] inline std::string greeting(std::string who = "world") {
  return "hi " + who;
}
} // namespace prompt_only

namespace mixed {
inline std::int32_t offset() { return 10; }

[[= mcp::tool{"Add ten"}]] inline std::int32_t add_ten(const std::int32_t value) {
  return value + offset();
}

[[= mcp::resource{.uri = "safety://mixed"}]] inline std::string info() {
  return "mixed";
}

[[= mcp::prompt{"Summarize"}]] inline std::string summary() { return "summary"; }
} // namespace mixed

struct Box {
  [[= mcp::tool{"Ping"}]] std::int32_t ping() const { return 1; }
};

mcp::Server make_server() {
  mcp::Server server{"safety", "1.0.0"};
  server.add<^^mixed>();
  return server;
}

const mcp::Server make_const_server() { return make_server(); }

} // namespace safety

namespace {

template <typename T>
concept connectable = requires(T&& server) { mcp::connect(std::forward<T>(server)); };

template <typename T>
concept stdio_servable = requires(T&& server, std::istream& in, std::ostream& out) {
  mcp::serve_stdio(std::forward<T>(server), in, out);
};

// Named lvalue servers (const and mutable) are accepted; rvalues are rejected.
static_assert(connectable<mcp::Server&>);
static_assert(connectable<const mcp::Server&>);
static_assert(!connectable<mcp::Server>);
static_assert(!connectable<mcp::Server&&>);
static_assert(!connectable<const mcp::Server&&>);

static_assert(std::is_constructible_v<mcp::Connection, mcp::Server&>);
static_assert(std::is_constructible_v<mcp::Connection, const mcp::Server&>);
static_assert(!std::is_constructible_v<mcp::Connection, mcp::Server>);
static_assert(!std::is_constructible_v<mcp::Connection, mcp::Server&&>);
static_assert(!std::is_constructible_v<mcp::Connection, const mcp::Server&&>);

static_assert(std::is_constructible_v<mcp::HttpEndpoint, mcp::Server&>);
static_assert(std::is_constructible_v<mcp::HttpEndpoint, const mcp::Server&>);
static_assert(!std::is_constructible_v<mcp::HttpEndpoint, mcp::Server>);
static_assert(!std::is_constructible_v<mcp::HttpEndpoint, mcp::Server&&>);
static_assert(!std::is_constructible_v<mcp::HttpEndpoint, const mcp::Server&&>);

// Synchronous serve_stdio accepts both named and temporary servers.
static_assert(stdio_servable<mcp::Server&>);
static_assert(stdio_servable<const mcp::Server&>);
static_assert(stdio_servable<mcp::Server>);
static_assert(stdio_servable<mcp::Server&&>);
static_assert(stdio_servable<const mcp::Server&&>);

// Fluent configuration preserves value category so chained temporaries stay
// rvalues and cannot slip past deleted rvalue overloads.
static_assert(std::same_as<decltype(std::declval<mcp::Server&>().instructions("x")),
                           mcp::Server&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&&>().instructions("x")),
                           mcp::Server&&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&>().list_ttl(
                               std::chrono::milliseconds{1})),
                           mcp::Server&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&&>().list_ttl(
                               std::chrono::milliseconds{1})),
                           mcp::Server&&>);
static_assert(
    std::same_as<decltype(std::declval<mcp::Server&>().request_state_key("k")),
                 mcp::Server&>);
static_assert(
    std::same_as<decltype(std::declval<mcp::Server&&>().request_state_key("k")),
                 mcp::Server&&>);
static_assert(
    std::same_as<decltype(std::declval<mcp::Server&>().log({})), mcp::Server&>);
static_assert(
    std::same_as<decltype(std::declval<mcp::Server&&>().log({})), mcp::Server&&>);
static_assert(
    std::same_as<decltype(std::declval<mcp::Server&>().add<^^safety::mixed>()),
                 mcp::Server&>);
static_assert(
    std::same_as<decltype(std::declval<mcp::Server&&>().add<^^safety::mixed>()),
                 mcp::Server&&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&>().add(
                               std::declval<std::shared_ptr<safety::Box>>())),
                           mcp::Server&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&&>().add(
                               std::declval<std::shared_ptr<safety::Box>>())),
                           mcp::Server&&>);
static_assert(
    std::same_as<decltype(std::declval<mcp::Server&>().add<mcp::SchemaMode::strict>(
                     std::declval<std::shared_ptr<safety::Box>>())),
                 mcp::Server&>);
static_assert(
    std::same_as<decltype(std::declval<mcp::Server&&>().add<mcp::SchemaMode::strict>(
                     std::declval<std::shared_ptr<safety::Box>>())),
                 mcp::Server&&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&>().add(
                               std::declval<schemacpp::BoundTool<mcp::Context>>())),
                           mcp::Server&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&&>().add(
                               std::declval<schemacpp::BoundTool<mcp::Context>>())),
                           mcp::Server&&>);
static_assert(
    std::same_as<decltype(std::declval<mcp::Server&>().add(
                     std::declval<std::vector<schemacpp::BoundTool<mcp::Context>>>())),
                 mcp::Server&>);
static_assert(
    std::same_as<decltype(std::declval<mcp::Server&&>().add(
                     std::declval<std::vector<schemacpp::BoundTool<mcp::Context>>>())),
                 mcp::Server&&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&>().annotate("t", {})),
                           mcp::Server&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&&>().annotate("t", {})),
                           mcp::Server&&>);
static_assert(
    std::same_as<decltype(std::declval<mcp::Server&>().completes(
                     mcp::PromptReference{"p"}, "a", mcp::CompletionProvider{})),
                 mcp::Server&>);
static_assert(
    std::same_as<decltype(std::declval<mcp::Server&&>().completes(
                     mcp::PromptReference{"p"}, "a", mcp::CompletionProvider{})),
                 mcp::Server&&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&>().completes(
                               mcp::ResourceTemplateReference{"r://{x}"}, "x",
                               mcp::CompletionProvider{})),
                           mcp::Server&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&&>().completes(
                               mcp::ResourceTemplateReference{"r://{x}"}, "x",
                               mcp::CompletionProvider{})),
                           mcp::Server&&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&>().add(
                               std::declval<std::vector<mcp::BoundResource>>())),
                           mcp::Server&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&&>().add(
                               std::declval<std::vector<mcp::BoundResource>>())),
                           mcp::Server&&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&>().add(
                               std::declval<std::vector<mcp::BoundPrompt>>())),
                           mcp::Server&>);
static_assert(std::same_as<decltype(std::declval<mcp::Server&&>().add(
                               std::declval<std::vector<mcp::BoundPrompt>>())),
                           mcp::Server&&>);

// Entity diagnostics for Server::add<Entity>().
static_assert(mcp::detail::entity_diagnostic(^^safety::resource_only).empty());
static_assert(mcp::detail::entity_diagnostic(^^safety::prompt_only).empty());
static_assert(mcp::detail::entity_diagnostic(^^safety::mixed).empty());
static_assert(mcp::detail::entity_diagnostic(^^safety::resource_only::note).empty());
static_assert(mcp::detail::entity_diagnostic(^^safety::prompt_only::greeting).empty());
static_assert(mcp::detail::entity_diagnostic(^^safety::mixed::add_ten).empty());
static_assert(mcp::detail::entity_diagnostic(^^safety::Box).empty());

static_assert(
    mcp::detail::entity_diagnostic(^^safety::plain) ==
    "mcp::Server::add(): int safety::plain(int) carries none of mcp::tool, "
    "mcp::resource or mcp::prompt; add one of those annotations to register it");
static_assert(
    mcp::detail::entity_diagnostic(^^safety::helpers) ==
    "mcp::Server::add(): namespace safety::helpers has no visible function carrying "
    "mcp::tool, mcp::resource or mcp::prompt; check that its annotated declarations "
    "are visible in this translation unit");
static_assert(
    mcp::detail::entity_diagnostic(^^safety::empty) ==
    "mcp::Server::add(): namespace safety::empty has no visible function carrying "
    "mcp::tool, mcp::resource or mcp::prompt; check that its annotated declarations "
    "are visible in this translation unit");
static_assert(mcp::detail::entity_diagnostic(^^safety::not_callable)
                  .find("is neither a namespace nor a function") !=
              std::string_view::npos);

class CaptureResponse final : public mcp::HttpResponse {
public:
  void start(const int status, const std::span<const mcp::HttpHeader>) override {
    status_ = status;
  }

  bool write(const std::string_view data) override {
    body_ += data;
    return true;
  }

  [[nodiscard]] int status() const { return status_; }
  [[nodiscard]] const std::string& body() const { return body_; }

private:
  int status_{};
  std::string body_{};
};

} // namespace

TEST_CASE("named const and mutable servers from factories work with all borrowers") {
  auto verify = [](auto& server) {
    REQUIRE(server.status());

    mcp::Connection connection{server};
    const std::optional<std::string> discovered =
        connection.handle(support::modern("1", "server/discover"));
    REQUIRE(discovered.has_value());
    CHECK(discovered->find("\"safety\"") != std::string::npos);

    mcp::HttpEndpoint endpoint{server};
    const std::vector<mcp::HttpHeader> headers{
        {.name = "Host", .value = "localhost"},
        {.name = "Content-Type", .value = "application/json"},
        {.name = "Accept", .value = "application/json, text/event-stream"},
        {.name = "MCP-Protocol-Version", .value = "2026-07-28"},
        {.name = "Mcp-Method", .value = "tools/list"},
    };
    const std::string body = support::modern("2", "tools/list");
    CaptureResponse response;
    endpoint.handle({.method = "POST", .headers = headers, .body = body}, response);
    CHECK(response.status() == 200);
    CHECK(response.body().find("\"add_ten\"") != std::string::npos);

    mcp::Reply<mcp::Client> client = mcp::connect(server);
    REQUIRE(client.has_value());
    const mcp::Reply<std::int32_t> answer =
        client->call<^^safety::mixed::add_ten>({.value = 5});
    REQUIRE(answer.has_value());
    CHECK(*answer == 15);
  };

  mcp::Server mutable_server = safety::make_server();
  verify(mutable_server);

  const mcp::Server const_server = safety::make_const_server();
  verify(const_server);

  const mcp::Server chained_server =
      mcp::Server{"safety", "1.0.0"}.instructions("chained").add<^^safety::mixed>();
  verify(chained_server);
}

TEST_CASE("serve_stdio stays usable with named, factory, and chained servers") {
  const std::string request =
      support::modern("1", "tools/call",
                      R"("arguments":{"value":2},"name":"add_ten")") +
      "\n";

  {
    std::istringstream in{request};
    std::ostringstream out;
    CHECK(mcp::serve_stdio(safety::make_server(), in, out) == 0);
    CHECK(out.str().find("12") != std::string::npos);
  }
  {
    std::istringstream in{request};
    std::ostringstream out;
    CHECK(mcp::serve_stdio(mcp::Server{"safety", "1.0.0"}.add<^^safety::mixed>(), in,
                           out) == 0);
    CHECK(out.str().find("12") != std::string::npos);
  }
}

TEST_CASE("Server::add accepts resource-only, prompt-only, and mixed namespaces") {
  {
    mcp::Server server{"resources", "1.0.0"};
    server.add<^^safety::resource_only>();
    REQUIRE(server.status());
    CHECK(server.tools().empty());
    REQUIRE(server.resources().size() == 1);
    CHECK(server.resources()[0].uri == "safety://note");
    CHECK(server.prompts().empty());
  }
  {
    mcp::Server server{"prompts", "1.0.0"};
    server.add<^^safety::prompt_only>();
    REQUIRE(server.status());
    CHECK(server.tools().empty());
    CHECK(server.resources().empty());
    REQUIRE(server.prompts().size() == 1);
    CHECK(server.prompts()[0].name == "greeting");
  }
  {
    mcp::Server server{"mixed", "1.0.0"};
    server.add<^^safety::mixed>();
    REQUIRE(server.status());
    REQUIRE(server.tools().size() == 1);
    CHECK(server.tools()[0].name == "add_ten");
    REQUIRE(server.resources().size() == 1);
    CHECK(server.resources()[0].uri == "safety://mixed");
    REQUIRE(server.prompts().size() == 1);
    CHECK(server.prompts()[0].name == "summary");
  }
  {
    mcp::Server server{"single", "1.0.0"};
    server.add<^^safety::resource_only::note>().add<^^safety::prompt_only::greeting>();
    REQUIRE(server.status());
    CHECK(server.tools().empty());
    CHECK(server.resources().size() == 1);
    CHECK(server.prompts().size() == 1);
  }
}

TEST_CASE("a server can be constructed empty and populated later") {
  mcp::Server server{"empty", "1.0.0"};
  REQUIRE(server.status());
  CHECK(server.tools().empty());
  CHECK(server.resources().empty());
  CHECK(server.prompts().empty());

  {
    mcp::Reply<mcp::Client> client = mcp::connect(server);
    REQUIRE(client.has_value());
    const mcp::Reply<std::vector<mcp::Tool>> tools = client->list_tools();
    REQUIRE(tools.has_value());
    CHECK(tools->empty());
  }

  server.add<^^safety::mixed>();
  REQUIRE(server.status());
  CHECK(server.tools().size() == 1);
  CHECK(server.resources().size() == 1);
  CHECK(server.prompts().size() == 1);
}
