// A tool's title and hints: from mcp::tool_info on each path that binds
// annotated functions, from Server::annotate() for any tool, on the wire of
// both eras, and as a client reads them.
#include "scripted.hpp"
#include "support.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <mcp/client.hpp>
#include <mcp/mcp.hpp>
#include <memory>
#include <optional>
#include <schemacpp/schemacpp.hpp>
#include <string>
#include <string_view>
#include <vector>

using support::legacy;
using support::modern;
using support::result;
using support::server_info;

namespace marked {

[[
  = mcp::tool{"Delete a file"},
  = mcp::tool_info{.title = "Delete file", .destructive = true, .idempotent = true}
]] inline void erase() {}

[[ = mcp::tool{"Give a name"},
   = mcp::tool_info{.title = "Name"} ]] inline void named() {}

// A hint given as false is sent, unlike one not given.
[[
  = mcp::tool{"Look around"}, = mcp::tool_info{.read_only = true, .open_world = false}
]] inline void look() {}

[[= mcp::tool{"Do nothing"}]] inline void plain() {}

// An empty mcp::tool_info gives nothing.
[[ = mcp::tool{"Give nothing"}, = mcp::tool_info{} ]] inline void empty() {}

} // namespace marked

namespace more {

[[
  = mcp::tool{"Search the web"}, = mcp::tool_info{.title = "Search", .open_world = true}
]] inline void search() {}

} // namespace more

namespace hand {

// Bound by hand below, which reads no annotation but mcp::tool.
[[= mcp::tool{"Look a word up"}]] inline void lookup() {}

[[ = mcp::tool{"Check status"},
   = mcp::title{"Status check"} ]] inline void check_status() {}

} // namespace hand

namespace titled_by_schema {

[[ = mcp::tool{"Ping the server"}, = mcp::title{"Ping"} ]] inline void ping() {}

[[
  = mcp::tool{"Inspect state"}, = mcp::title{"Inspect"},
  = mcp::tool_info{.read_only = true}
]] inline void inspect() {}

[[
  = mcp::tool{"Reset state"}, = mcp::title{"Schema title"},
  = mcp::tool_info{.title = "Info title", .destructive = true}
]] inline void reset() {}

} // namespace titled_by_schema

namespace wrong {

// Functions that Server::add rejects at compile time, which are never added.
[[= mcp::tool_info{.title = "Orphan"}]] inline void orphan() {}

[[
  = mcp::tool{"Twice"}, = mcp::tool_info{.title = "One"},
  = mcp::tool_info{.title = "Two"}
]] inline void twice() {}

} // namespace wrong

namespace stock {

// A toolbox whose members carry mcp::tool_info.
class Shelf {
public:
  [[
    = mcp::tool{"Count the books"},
    = mcp::tool_info{.title = "Count", .read_only = true}
  ]] std::int32_t count() const {
    return 2;
  }

  [[
    = mcp::tool{"Burn the books"},
    = mcp::tool_info{.title = "Burn", .destructive = true}
  ]] void burn() const {}

  [[= mcp::tool{"Dust the shelf"}]] void dust() const {}

  [[= mcp::resource{.uri = "shelf://about"}]] static std::string about() {
    return "A shelf.";
  }
};

// A toolbox that carries mcp::tool_info on a member that is not a tool.
struct Odd {
  [[
    = mcp::resource{.uri = "odd://about"}, = mcp::tool_info{.read_only = true}
  ]] static std::string about() {
    return "odd";
  }
};

} // namespace stock

namespace {

constexpr std::string_view no_arguments =
    R"("inputSchema":{"additionalProperties":false,"properties":{},"required":[],)"
    R"("type":"object"})";

// The listing of a tool that takes no arguments and returns nothing. `title`
// and `annotations` are the JSON of those members, or empty for none.
std::string listed(const std::string_view name, const std::string_view description,
                   const std::string_view annotations = {},
                   const std::string_view title = {}) {
  std::string text{"{"};
  if (!annotations.empty()) {
    text += R"("annotations":)";
    text += annotations;
    text += ",";
  }
  text += R"("description":")";
  text += description;
  text += R"(",)";
  text += no_arguments;
  text += R"(,"name":")";
  text += name;
  text += '"';
  if (!title.empty()) {
    text += R"(,"title":")";
    text += title;
    text += '"';
  }
  text += "}";
  return text;
}

// The tools of namespace `marked`, as tools/list lists them in either era.
std::string marked_tools() {
  return listed("erase", "Delete a file",
                R"({"destructiveHint":true,"idempotentHint":true})", "Delete file") +
         "," + listed("named", "Give a name", {}, "Name") + "," +
         listed("look", "Look around",
                R"({"openWorldHint":false,"readOnlyHint":true})") +
         "," + listed("plain", "Do nothing") + "," + listed("empty", "Give nothing");
}

std::string modern_list(const std::string_view id, const std::string_view tools) {
  std::string text{"{"};
  text += server_info;
  text += R"(,"cacheScope":"public","resultType":"complete","tools":[)";
  text += tools;
  text += R"(],"ttlMs":0})";
  return result(id, text);
}

std::string legacy_list(const std::string_view id, const std::string_view tools) {
  std::string text{R"({"tools":[)"};
  text += tools;
  text += "]}";
  return result(id, text);
}

// What a client reads of each tool of a server, in order, in one era.
std::vector<mcp::ToolInfo> infos(const mcp::Server& server, const mcp::Era era) {
  mcp::Reply<mcp::Client> client =
      mcp::connect(server, {.name = "host", .version = "1.0", .era = era});
  REQUIRE(client.has_value());
  const mcp::Reply<std::vector<mcp::Tool>> tools = client->list_tools();
  REQUIRE(tools.has_value());
  std::vector<mcp::ToolInfo> found;
  for (const mcp::Tool& tool : *tools) {
    found.push_back(tool.info());
  }
  return found;
}

constexpr std::array<mcp::Era, 3> eras{mcp::Era::modern, mcp::Era::legacy,
                                       mcp::Era::automatic};

} // namespace

// A hint is not given until it is set from a bool.
static_assert(!mcp::hint{}.value().has_value());
static_assert(mcp::hint{true}.value() == true);
static_assert(mcp::hint{false}.value() == false);

// What reflection finds of each tool, by position.
static_assert(mcp::detail::facts_of(^^marked).size() == 5);
static_assert(mcp::detail::facts_of (^^marked)[0].info.title.view() == "Delete file");
static_assert(mcp::detail::facts_of (^^marked)[0].info.destructive.value() == true);
static_assert(!mcp::detail::facts_of(^^marked)[0].info.read_only.value().has_value());
static_assert(mcp::detail::facts_of (^^marked)[2].info.open_world.value() == false);
static_assert(mcp::detail::facts_of (^^marked)[3].info.title.view().empty());
static_assert(mcp::detail::facts_of(^^stock::Shelf).size() == 3);
static_assert(mcp::detail::facts_of (^^stock::Shelf)[1].info.title.view() == "Burn");

// The rules that Server::add's static_assert reports.
static_assert(mcp::detail::tool_info_diagnostic(^^marked).empty());
static_assert(mcp::detail::tool_info_diagnostic(^^stock::Shelf).empty());
static_assert(mcp::detail::tool_info_diagnostic(^^wrong::orphan) ==
              "mcp::Server::add(): void wrong::orphan() carries mcp::tool_info but not "
              "mcp::tool");
static_assert(
    mcp::detail::tool_info_diagnostic(^^wrong::twice) ==
    "mcp::Server::add(): void wrong::twice() carries mcp::tool_info more than once");
static_assert(mcp::detail::tool_info_diagnostic(^^wrong) ==
              "mcp::Server::add(): void wrong::orphan() carries mcp::tool_info but not "
              "mcp::tool");
static_assert(mcp::detail::tool_info_diagnostic(^^stock::Odd) ==
              "mcp::Server::add(): static std::string stock::Odd::about() carries "
              "mcp::tool_info but not "
              "mcp::tool");

TEST_CASE("tools/list gives each tool's title and the hints it was given") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^marked>();
  REQUIRE(server.status());
  mcp::Connection connection{server};

  CHECK(connection.handle(modern("1", "tools/list")) ==
        modern_list("1", marked_tools()));
}

TEST_CASE("a legacy session lists the same titles and hints") {
  for (const std::string_view version : {"2025-11-25", "2025-06-18"}) {
    INFO(version);
    mcp::Server server{"sample", "0.0.1"};
    server.add<^^marked>();
    mcp::Connection connection{server};
    REQUIRE(connection.handle(support::initialize(version)).has_value());

    CHECK(connection.handle(legacy("1", "tools/list")) ==
          legacy_list("1", marked_tools()));
  }
}

TEST_CASE("one function added alone keeps its title and hints") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^marked::look>().add<^^marked::plain>();
  mcp::Connection connection{server};

  CHECK(connection.handle(modern("1", "tools/list")) ==
        modern_list("1", listed("look", "Look around",
                                R"({"openWorldHint":false,"readOnlyHint":true})") +
                             "," + listed("plain", "Do nothing")));
}

TEST_CASE("a toolbox's tools keep their titles and hints") {
  mcp::Server server{"sample", "0.0.1"};
  server.add(std::make_shared<const stock::Shelf>());
  REQUIRE(server.status());
  mcp::Connection connection{server};
  REQUIRE(connection.handle(support::initialize("2025-11-25")).has_value());

  const std::optional<std::string> list = connection.handle(legacy("1", "tools/list"));
  REQUIRE(list.has_value());
  // `count` returns an integer, which has no output schema before 2026-07-28.
  CHECK(*list == legacy_list("1", listed("count", "Count the books",
                                         R"({"readOnlyHint":true})", "Count") +
                                      "," +
                                      listed("burn", "Burn the books",
                                             R"({"destructiveHint":true})", "Burn") +
                                      "," + listed("dust", "Dust the shelf")));
}

TEST_CASE("each add keeps the titles and hints of its own tools in place") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^marked::plain>()
      .add(schemacpp::bind<^^hand::lookup, mcp::Context>())
      .add<^^more>()
      .add(std::make_shared<const stock::Shelf>())
      .add<^^marked::erase>();
  REQUIRE(server.status());

  for (const mcp::Era era : eras) {
    INFO(static_cast<int>(era));
    CHECK(infos(server, era) ==
          std::vector<mcp::ToolInfo>{
              {},
              {},
              {.title = "Search", .open_world = true},
              {.title = "Count", .read_only = true},
              {.title = "Burn", .destructive = true},
              {},
              {.title = "Delete file", .destructive = true, .idempotent = true},
          });
  }
}

TEST_CASE("annotate gives a tool bound by hand a title and hints") {
  mcp::Server server{"sample", "0.0.1"};
  server.add(schemacpp::bind<^^hand::lookup, mcp::Context>());
  server.annotate("lookup",
                  {.title = "Look up", .read_only = true, .open_world = false});
  REQUIRE(server.status());
  mcp::Connection connection{server};

  CHECK(connection.handle(modern("1", "tools/list")) ==
        modern_list("1", listed("lookup", "Look a word up",
                                R"({"openWorldHint":false,"readOnlyHint":true})",
                                "Look up")));
  REQUIRE(connection.handle(support::initialize("2025-06-18")).has_value());
  CHECK(connection.handle(legacy("2", "tools/list")) ==
        legacy_list("2", listed("lookup", "Look a word up",
                                R"({"openWorldHint":false,"readOnlyHint":true})",
                                "Look up")));
}

TEST_CASE("annotate replaces what mcp::tool_info gave") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^marked>();
  server.annotate("erase",
                  {.title = "", .read_only = std::nullopt, .destructive = false});
  server.annotate("plain", {.title = "Plain"});
  // Nothing given takes the tool's title and hints away.
  server.annotate("look", {});
  REQUIRE(server.status());
  mcp::Connection connection{server};

  CHECK(connection.handle(modern("1", "tools/list")) ==
        modern_list("1",
                    listed("erase", "Delete a file", R"({"destructiveHint":false})") +
                        "," + listed("named", "Give a name", {}, "Name") + "," +
                        listed("look", "Look around") + "," +
                        listed("plain", "Do nothing", {}, "Plain") + "," +
                        listed("empty", "Give nothing")));
}

TEST_CASE("annotate of a name that is no tool's makes the server fail") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^marked>();
  server.annotate("burn", {.title = "Burn"});
  const mcp::Status status = server.status();
  REQUIRE_FALSE(status.has_value());
  CHECK(status.error().message == R"(annotate() names no tool "burn")");

  // A tool is annotated once it is added, and not before.
  mcp::Server early{"sample", "0.0.1"};
  early.annotate("lookup", {.read_only = true});
  early.add(schemacpp::bind<^^hand::lookup, mcp::Context>());
  CHECK_FALSE(early.status().has_value());
}

TEST_CASE("a client reads each tool's title and hints, in each era") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^marked>();
  for (const mcp::Era era : eras) {
    INFO(static_cast<int>(era));
    CHECK(infos(server, era) ==
          std::vector<mcp::ToolInfo>{
              {.title = "Delete file", .destructive = true, .idempotent = true},
              {.title = "Name"},
              {.read_only = true, .open_world = false},
              {},
              {},
          });
  }
}

TEST_CASE("a client passes over annotations that are malformed or unknown") {
  scripted::Opened opened = scripted::open_in(mcp::Era::modern);
  REQUIRE(opened.client.has_value());
  const std::string page =
      R"({"tools":[)"
      R"({"name":"a","inputSchema":{},"annotations":"read only"},)"
      R"({"name":"b","inputSchema":{},"title":7,"annotations":{"readOnlyHint":"yes",)"
      R"("destructiveHint":1,"idempotentHint":null,"openWorldHint":true,"color":"red"}},)"
      R"({"name":"c","inputSchema":{},"annotations":{"title":"From annotations"}},)"
      R"({"name":"d","inputSchema":{},"title":"Own","annotations":{"title":"Other",)"
      R"("readOnlyHint":false}},)"
      R"({"name":"e","inputSchema":{},"annotations":null},)"
      R"({"name":"f","inputSchema":{},"annotations":[true]}]})";
  opened.script->respond = [&](scripted::Script& script, const scripted::Sent& sent) {
    script.deliver(result(sent.id, page));
  };

  const mcp::Reply<std::vector<mcp::Tool>> tools = opened.client->list_tools();
  REQUIRE(tools.has_value());
  REQUIRE(tools->size() == 6);
  std::vector<mcp::ToolInfo> found;
  for (const mcp::Tool& tool : *tools) {
    found.push_back(tool.info());
  }
  CHECK(found == std::vector<mcp::ToolInfo>{
                     {},
                     {.open_world = true},
                     {.title = "From annotations"},
                     {.title = "Own", .read_only = false},
                     {},
                     {},
                 });
  // The annotations stay as the server wrote them.
  REQUIRE((*tools)[0].annotations.has_value());
  CHECK((*tools)[0].annotations->text == R"("read only")");
}

TEST_CASE("mcp::title sets a tool's title and combines with mcp::tool_info") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^titled_by_schema>();
  server.add(schemacpp::bind<^^hand::check_status, mcp::Context>());
  REQUIRE(server.status());

  for (const mcp::Era era : eras) {
    INFO(static_cast<int>(era));
    CHECK(infos(server, era) == std::vector<mcp::ToolInfo>{
                                    {.title = "Ping"},
                                    {.title = "Inspect", .read_only = true},
                                    {.title = "Info title", .destructive = true},
                                    {.title = "Status check"},
                                });
  }

  // Server::annotate() still overrides a title from mcp::title.
  server.annotate("ping", {.title = "Override"});
  CHECK(infos(server, mcp::Era::modern)[0] == mcp::ToolInfo{.title = "Override"});
}
