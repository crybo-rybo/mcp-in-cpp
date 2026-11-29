// A shared toolbox whose tools, resources and prompts are member functions of
// one object, in both eras, on the wire and through the in-process client.
#include "support.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <mcp/client.hpp>
#include <mcp/mcp.hpp>
#include <memory>
#include <meta>
#include <mutex>
#include <optional>
#include <scrydantic/scrydantic.hpp>
#include <stop_token>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

using support::legacy;
using support::modern;
using support::result;
using support::server_info;

namespace stock {

// A library whose books its tools change and its resources and prompts read.
class Library {
public:
  [[= mcp::tool{"Shelve a book"}]] std::int32_t shelve(std::string title) {
    const std::scoped_lock lock{mutex_};
    titles_.push_back(std::move(title));
    return static_cast<std::int32_t>(titles_.size());
  }

  [[= mcp::resource{.uri = "library://titles",
                    .description = "Every title",
                    .name = "titles"}]] std::vector<std::string>
      titles() {
    const std::scoped_lock lock{mutex_};
    ++reads_;
    return titles_;
  }

  [[= mcp::resource{.uri = "library://books/{index}",
                    .description = "One title, by its place on the shelf",
                    .title = "Book"}]] mcp::Result<std::string>
      book(const std::int32_t index) {
    const std::scoped_lock lock{mutex_};
    if (index < 0 || static_cast<std::size_t>(index) >= titles_.size()) {
      return mcp::fail("no book is in that place");
    }
    return titles_[static_cast<std::size_t>(index)];
  }

  [[= mcp::prompt{"Recommend books from the shelf"}]] std::string
      recommend([[= mcp::description{"A genre"}]] std::string genre,
                const std::int32_t count = 1) {
    const std::scoped_lock lock{mutex_};
    return "Recommend " + std::to_string(count) + " " + genre + " books of " +
           std::to_string(titles_.size()) + ".";
  }

  [[= mcp::prompt{.description = "Name the revision", .name = "revision"}]] std::string
      revision(const mcp::Context& context) const {
    return "served under " + std::string{context.protocol_version};
  }

  [[= mcp::resource{.uri = "library://about"}]] static std::string about() {
    return "A library.";
  }

  [[= mcp::prompt{"Count the reads"}]] std::string reads(this const Library& self) {
    const std::scoped_lock lock{self.mutex_};
    return std::to_string(self.reads_) + " reads";
  }

  [[= mcp::resource{.uri = "library://log"}]] std::string noisy(mcp::Logger logger) {
    logger.info("opening the log");
    return "logged";
  }

  // Not annotated, so not bound.
  [[nodiscard]] std::int32_t read_count() const {
    const std::scoped_lock lock{mutex_};
    return reads_;
  }

private:
  mutable std::mutex mutex_;
  std::vector<std::string> titles_{"Dune", "Emma"};
  std::int32_t reads_{};
};

// A toolbox with resources and prompts and no tools.
struct Catalog {
  std::string owner{"Ada"};

  [[= mcp::resource{.uri = "catalog://owner"}]] std::string who() const {
    return owner;
  }

  [[= mcp::resource{.uri = "catalog://items/{id}/{+rest}"}]] std::string
      item(const std::int32_t id, std::string rest) const {
    return owner + ":" + std::to_string(id + 1) + ":" + rest;
  }

  [[= mcp::prompt{"Greet the owner"}]] std::string
      greet(const std::stop_token& stop, const bool loud = false) const {
    return (stop.stop_requested() ? "stopped " : "") +
           (loud ? "HELLO " + owner : "hello " + owner);
  }
};

// Classes that the compile-time checks reject, which are never bound.
struct Rejected {
  [[= mcp::resource{.uri = "rejected://moved"}]] std::string moved() && { return {}; }
  [[= mcp::prompt{"Changes"}]] std::string changes() { return {}; }
  [[= mcp::prompt{"By value"}]] std::string taken(this Rejected&& self) {
    return self.text;
  }
  std::string text;

private:
  [[= mcp::resource{.uri = "rejected://hidden"}]] std::string hidden() { return {}; }
};

struct Plain {
  [[nodiscard]] std::int32_t value() const { return 1; }
};

} // namespace stock

namespace {

constexpr std::array<mcp::Era, 3> eras{mcp::Era::modern, mcp::Era::legacy,
                                       mcp::Era::automatic};

mcp::ClientOptions options(const mcp::Era era) {
  return {.name = "reader", .version = "0.3.0", .era = era};
}

std::string text_of(const mcp::PromptMessage& message) {
  const auto* const text = std::get_if<mcp::TextContent>(&message.content);
  REQUIRE(text != nullptr);
  return text->text;
}

std::string modern_result(const std::string_view id, const std::string_view members) {
  std::string text{"{"};
  text += server_info;
  text += ",";
  text += members;
  text += "}";
  return result(id, text);
}

// What a modern resources/read result holds, around its contents.
std::string read_result(const std::string_view id, const std::string_view contents) {
  std::string members{R"("cacheScope":"public","contents":[)"};
  members += contents;
  members += R"(],"resultType":"complete","ttlMs":0)";
  return modern_result(id, members);
}

} // namespace

// The rules a member must follow, as the static_assert of Server::add reports
// them for a resource or a prompt: Scrydantic's, under Server::add's name.
template <std::meta::info Function, typename Object = void>
consteval std::string_view member_diagnostic() {
  return scrydantic::member_call_diagnostic<Function, Object>("mcp::Server::add");
}

static_assert(member_diagnostic<^^stock::Rejected::moved, stock::Rejected>() ==
              "mcp::Server::add<^^stock::Rejected::moved>(): stock::Rejected::moved "
              "is &&-qualified, so an lvalue object cannot call it");
static_assert(member_diagnostic<^^stock::Rejected::changes, const stock::Rejected>() ==
              "mcp::Server::add<^^stock::Rejected::changes>(): "
              "stock::Rejected::changes is not a const member function, and the "
              "object is const");
static_assert(member_diagnostic<^^stock::Rejected::changes, stock::Rejected>().empty());
static_assert(member_diagnostic<^^stock::Rejected::taken, stock::Rejected>() ==
              "mcp::Server::add<^^stock::Rejected::taken>(): stock::Rejected::taken "
              "takes its explicit object parameter by rvalue reference, so an "
              "lvalue object cannot call it");
static_assert(
    member_diagnostic<
        scrydantic::annotated_functions_of(^^stock::Rejected, ^^mcp::resource).back(),
        stock::Rejected>() ==
    "mcp::Server::add<^^stock::Rejected::hidden>(): stock::Rejected::hidden is not "
    "a public member function");
static_assert(member_diagnostic<^^stock::Rejected::changes>() ==
              "mcp::Server::add<^^stock::Rejected::changes>(): "
              "stock::Rejected::changes is a non-static member function, so it "
              "needs an object of stock::Rejected");
static_assert(member_diagnostic<^^stock::Library::about>().empty());
static_assert(
    member_diagnostic<^^stock::Library::reads, const stock::Library>().empty());
static_assert(mcp::detail::toolbox_diagnostic<stock::Library>().empty());
static_assert(mcp::detail::toolbox_diagnostic<const stock::Catalog>().empty());
static_assert(mcp::detail::toolbox_diagnostic<stock::Plain>() ==
              "mcp::Server::add(): toolbox stock::Plain declares no member function "
              "that carries mcp::tool, mcp::resource or mcp::prompt");

TEST_CASE("a toolbox binds its tools, resources and prompts in declaration order") {
  mcp::Server server{"sample", "0.0.1"};
  server.add(std::make_shared<stock::Library>());
  REQUIRE(server.status());

  REQUIRE(server.tools().size() == 1);
  CHECK(server.tools()[0].name == "shelve");
  REQUIRE(server.resources().size() == 4);
  CHECK(server.resources()[0].uri == "library://titles");
  CHECK(server.resources()[0].name == "titles");
  CHECK(server.resources()[1].uri == "library://books/{index}");
  CHECK(server.resources()[1].is_template);
  CHECK(server.resources()[2].uri == "library://about");
  CHECK(server.resources()[3].uri == "library://log");
  REQUIRE(server.prompts().size() == 3);
  CHECK(server.prompts()[0].name == "recommend");
  CHECK(server.prompts()[1].name == "revision");
  CHECK(server.prompts()[2].name == "reads");

  mcp::Connection connection{server};
  // A member takes an mcp::Logger, so the server offers logging.
  CHECK(connection.handle(modern("1", "server/discover")) ==
        modern_result(
            "1",
            R"("cacheScope":"public","capabilities":{"completions":{},)"
            R"("logging":{},"prompts":{},"resources":{"subscribe":true},"tools":{}},)"
            R"("resultType":"complete",)"
            R"("supportedVersions":["2026-07-28","2025-11-25","2025-06-18"],)"
            R"("ttlMs":0)"));
  CHECK(connection.handle(modern("2", "resources/list")) ==
        modern_result(
            "2", R"("cacheScope":"public","resources":[{"description":"Every title",)"
                 R"("name":"titles","uri":"library://titles"},)"
                 R"({"name":"about","uri":"library://about"},)"
                 R"({"name":"noisy","uri":"library://log"}],"resultType":"complete",)"
                 R"("ttlMs":0)"));
  CHECK(connection.handle(modern("3", "resources/templates/list")) ==
        modern_result(
            "3",
            R"("cacheScope":"public","resourceTemplates":[)"
            R"({"description":"One title, by its place on the shelf",)"
            R"("name":"book","title":"Book","uriTemplate":"library://books/{index}"}],)"
            R"("resultType":"complete","ttlMs":0)"));
  CHECK(connection.handle(modern("4", "prompts/list")) ==
        modern_result(
            "4",
            R"("cacheScope":"public","prompts":[{"arguments":[)"
            R"({"description":"A genre","name":"genre","required":true},)"
            R"({"name":"count","required":false}],)"
            R"("description":"Recommend books from the shelf","name":"recommend"},)"
            R"({"arguments":[],"description":"Name the revision","name":"revision"},)"
            R"({"arguments":[],"description":"Count the reads","name":"reads"}],)"
            R"("resultType":"complete","ttlMs":0)"));
}

TEST_CASE("a toolbox's tools, resources and prompts share the one object") {
  const auto library = std::make_shared<stock::Library>();
  mcp::Server server{"sample", "0.0.1"};
  server.add(library);
  mcp::Connection connection{server};

  CHECK(
      connection.handle(modern("1", "resources/read", R"("uri":"library://titles")")) ==
      read_result("1", R"({"mimeType":"application/json","text":"[\"Dune\",\"Emma\"]",)"
                       R"("uri":"library://titles"})"));
  const std::optional<std::string> shelved = connection.handle(
      modern("2", "tools/call", R"("name":"shelve","arguments":{"title":"Ulysses"})"));
  REQUIRE(shelved.has_value());
  CHECK(shelved->find(R"("structuredContent":3)") != std::string::npos);
  CHECK(
      connection.handle(modern("3", "resources/read", R"("uri":"library://titles")")) ==
      read_result("3", R"({"mimeType":"application/json",)"
                       R"("text":"[\"Dune\",\"Emma\",\"Ulysses\"]",)"
                       R"("uri":"library://titles"})"));
  CHECK(connection.handle(
            modern("4", "resources/read", R"("uri":"library://books/2")")) ==
        read_result("4", R"({"mimeType":"text/plain","text":"Ulysses",)"
                         R"("uri":"library://books/2"})"));
  // The reads the resources made are the object's, as the caller sees it.
  CHECK(library->read_count() == 2);
  const std::optional<std::string> counted =
      connection.handle(modern("5", "prompts/get", R"("name":"reads")"));
  REQUIRE(counted.has_value());
  CHECK(counted->find(R"("text":"2 reads")") != std::string::npos);
}

TEST_CASE("a toolbox's resource template reads typed variables, or fails") {
  mcp::Server server{"sample", "0.0.1"};
  server.add(std::make_shared<stock::Library>());
  mcp::Connection connection{server};

  CHECK(connection.handle(
            modern("1", "resources/read", R"("uri":"library://books/1")")) ==
        read_result("1", R"({"mimeType":"text/plain","text":"Emma",)"
                         R"("uri":"library://books/1"})"));
  // The function's failure, and a variable that is not an integer.
  for (const std::string_view uri : {"library://books/7", "library://books/x"}) {
    INFO(uri);
    std::string members{R"("uri":")"};
    members += uri;
    members += R"(")";
    const std::optional<std::string> refused =
        connection.handle(modern("2", "resources/read", members));
    REQUIRE(refused.has_value());
    CHECK(refused->find(R"("error":)") != std::string::npos);
  }
  const std::optional<std::string> missing =
      connection.handle(modern("3", "resources/read", R"("uri":"library://books/7")"));
  REQUIRE(missing.has_value());
  CHECK(missing->find("no book is in that place") != std::string::npos);
}

TEST_CASE("a toolbox's prompt takes an optional argument and server-supplied ones") {
  mcp::Server server{"sample", "0.0.1"};
  server.add(std::make_shared<stock::Library>());
  mcp::Connection connection{server};

  const std::optional<std::string> two = connection.handle(
      modern("1", "prompts/get",
             R"("name":"recommend","arguments":{"genre":"sci-fi","count":"2"})"));
  REQUIRE(two.has_value());
  CHECK(two->find(R"("text":"Recommend 2 sci-fi books of 2.")") != std::string::npos);
  const std::optional<std::string> one = connection.handle(modern(
      "2", "prompts/get", R"("name":"recommend","arguments":{"genre":"crime"})"));
  REQUIRE(one.has_value());
  CHECK(one->find(R"("text":"Recommend 1 crime books of 2.")") != std::string::npos);
  const std::optional<std::string> none = connection.handle(
      modern("3", "prompts/get", R"("name":"recommend","arguments":{})"));
  REQUIRE(none.has_value());
  CHECK(none->find(R"("code":-32602)") != std::string::npos);
  const std::optional<std::string> revision =
      connection.handle(modern("4", "prompts/get", R"("name":"revision")"));
  REQUIRE(revision.has_value());
  CHECK(revision->find(R"("text":"served under 2026-07-28")") != std::string::npos);
}

TEST_CASE("a legacy session reads a toolbox's resources and renders its prompts") {
  const auto library = std::make_shared<stock::Library>();
  mcp::Server server{"sample", "0.0.1"};
  server.add(library);
  mcp::Connection connection{server};

  REQUIRE(connection.handle(support::initialize("2025-11-25")).has_value());

  CHECK(
      connection.handle(legacy(
          "3", "tools/call", R"({"name":"shelve","arguments":{"title":"Ulysses"}})")) ==
      result("3", R"({"content":[{"text":"3","type":"text"}],"isError":false})"));
  CHECK(connection.handle(
            legacy("4", "resources/read", R"({"uri":"library://books/2"})")) ==
        result("4", R"({"contents":[{"mimeType":"text/plain","text":"Ulysses",)"
                    R"("uri":"library://books/2"}]})"));
  const std::optional<std::string> revision =
      connection.handle(legacy("5", "prompts/get", R"({"name":"revision"})"));
  REQUIRE(revision.has_value());
  CHECK(revision->find(R"("text":"served under 2025-11-25")") != std::string::npos);
}

TEST_CASE("a toolbox with no tools offers its resources and prompts") {
  mcp::Server server{"sample", "0.0.1"};
  server.add(std::make_shared<const stock::Catalog>());
  REQUIRE(server.status());
  CHECK(server.tools().empty());
  CHECK(server.resources().size() == 2);
  CHECK(server.prompts().size() == 1);
  mcp::Connection connection{server};

  CHECK(connection.handle(modern("1", "server/discover")) ==
        modern_result(
            "1",
            R"("cacheScope":"public","capabilities":{"completions":{},)"
            R"("prompts":{},"resources":{"subscribe":true}},"resultType":"complete",)"
            R"("supportedVersions":["2026-07-28","2025-11-25","2025-06-18"],)"
            R"("ttlMs":0)"));
  CHECK(connection.handle(
            modern("2", "resources/read", R"("uri":"catalog://items/4/a/b")")) ==
        read_result("2", R"({"mimeType":"text/plain","text":"Ada:5:a/b",)"
                         R"("uri":"catalog://items/4/a/b"})"));
}

TEST_CASE("a toolbox lives as long as the server, and a null one is a mistake") {
  std::weak_ptr<stock::Catalog> watched;
  {
    mcp::Server server{"sample", "0.0.1"};
    {
      auto catalog = std::make_shared<stock::Catalog>();
      catalog->owner = "Grace";
      watched = catalog;
      server.add(std::move(catalog));
    }
    CHECK_FALSE(watched.expired());
    mcp::Connection connection{server};
    CHECK(connection.handle(
              modern("1", "resources/read", R"("uri":"catalog://owner")")) ==
          read_result("1", R"({"mimeType":"text/plain","text":"Grace",)"
                           R"("uri":"catalog://owner"})"));
  }
  CHECK(watched.expired());

  mcp::Server empty{"sample", "0.0.1"};
  empty.add(std::shared_ptr<stock::Library>{});
  REQUIRE_FALSE(empty.status().has_value());
  CHECK(empty.status().error().message == "a toolbox is null");
  CHECK(empty.tools().empty());
  CHECK(empty.resources().empty());
  CHECK(empty.prompts().empty());
}

TEST_CASE("a client reaches a toolbox's members by their declarations, in each era") {
  for (const mcp::Era era : eras) {
    INFO(static_cast<int>(era));
    const auto library = std::make_shared<stock::Library>();
    mcp::Server server{"sample", "0.0.1"};
    server.add(library).add(std::make_shared<const stock::Catalog>());
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());

    const mcp::Reply<std::vector<mcp::Resource>> resources = client->list_resources();
    REQUIRE(resources.has_value());
    REQUIRE(resources->size() == 4);
    CHECK((*resources)[0].uri == "library://titles");
    CHECK((*resources)[3].uri == "catalog://owner");
    const mcp::Reply<std::vector<mcp::Prompt>> prompts = client->list_prompts();
    REQUIRE(prompts.has_value());
    REQUIRE(prompts->size() == 4);
    CHECK((*prompts)[0].name == "recommend");
    CHECK((*prompts)[3].name == "greet");

    CHECK(client->call<^^stock::Library::shelve>({.title = "Ulysses"}) == 3);
    CHECK(client->read<^^stock::Library::titles>({}) ==
          std::vector<std::string>{"Dune", "Emma", "Ulysses"});
    CHECK(client->read<^^stock::Library::book>({.index = 2}) == "Ulysses");
    CHECK(client->read<^^stock::Library::about>({}) == "A library.");
    const mcp::Reply<std::string> missing =
        client->read<^^stock::Library::book>({.index = 9});
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().fault == mcp::Fault::rejected);
    CHECK(client->read<^^stock::Catalog::item>({.id = 1, .rest = "x/y"}) ==
          "Ada:2:x/y");

    const mcp::Reply<mcp::PromptResult> three =
        client->prompt<^^stock::Library::recommend>({.genre = "crime", .count = 3});
    REQUIRE(three.has_value());
    CHECK(text_of(three->messages.at(0)) == "Recommend 3 crime books of 3.");
    const mcp::Reply<mcp::PromptResult> one =
        client->prompt<^^stock::Library::recommend>(
            {.genre = "crime", .count = std::nullopt});
    REQUIRE(one.has_value());
    CHECK(text_of(one->messages.at(0)) == "Recommend 1 crime books of 3.");
    const mcp::Reply<mcp::PromptResult> reads =
        client->prompt<^^stock::Library::reads>({});
    REQUIRE(reads.has_value());
    CHECK(text_of(reads->messages.at(0)) == "1 reads");
    const mcp::Reply<mcp::PromptResult> loud =
        client->prompt<^^stock::Catalog::greet>({.loud = true});
    REQUIRE(loud.has_value());
    CHECK(text_of(loud->messages.at(0)) == "HELLO Ada");

    CHECK(library->read_count() == 1);
  }
}
