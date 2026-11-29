// Completion providers: what mcp::completes names on a parameter of a prompt
// or a resource template, what a toolbox's member suggests from the toolbox's
// state, and what Server::completes() sets at run time, in each era.
#include "support.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <mcp/client.hpp>
#include <mcp/mcp.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

using support::error;
using support::legacy;
using support::modern;
using support::result;
using support::server_info;

namespace trip {

enum class Season : std::uint8_t { spring, summer, autumn, winter };

inline std::vector<std::string> city_names(const std::string_view typed) {
  std::vector<std::string> found;
  for (const std::string_view city : {"Lima", "Lisbon", "London", "Oslo"}) {
    if (city.starts_with(typed)) {
      found.emplace_back(city);
    }
  }
  return found;
}

// Narrows by the city chosen already, and names the revision it serves.
inline mcp::Result<std::vector<std::string>>
streets(const mcp::Context& context, const mcp::CompletionRequest& request) {
  const auto city = request.arguments.find("city");
  if (city == request.arguments.end()) {
    return mcp::fail("choose a city first");
  }
  return std::vector<std::string>{city->second + " " + std::string{request.value},
                                  std::string{context.protocol_version}};
}

// Pages its own suggestions.
inline mcp::Completion paged(const mcp::CompletionRequest& request) {
  return {
      .values = {std::string{request.value} + "1", std::string{request.value} + "2"},
      .total = 40,
      .has_more = true};
}

inline mcp::Result<mcp::Completion> revision(const mcp::Context& context,
                                             const std::string_view typed) {
  return mcp::Completion{
      .values = {std::string{context.protocol_version}, std::string{typed}}};
}

inline std::vector<std::string> numbered(const std::size_t count) {
  std::vector<std::string> values;
  for (std::size_t value = 0; value < count; ++value) {
    values.push_back("v" + std::to_string(value));
  }
  return values;
}

inline std::vector<std::string> many(const std::string_view /*typed*/) {
  return numbered(150);
}

inline mcp::Completion many_unknown(const std::string_view /*typed*/) {
  return {.values = numbered(120), .total = std::nullopt, .has_more = false};
}

inline mcp::Result<std::vector<std::string>> refused(const std::string_view typed) {
  return mcp::fail("nothing begins with " + std::string{typed});
}

inline mcp::Result<std::vector<std::string>> broken(const std::string_view /*typed*/) {
  mcp::Error error;
  error.message = "the index is corrupt";
  return std::unexpected(std::move(error));
}

inline std::vector<std::string> thrown(const std::string_view /*typed*/) {
  throw std::runtime_error{"the atlas is gone"};
}

[[= mcp::prompt{"Plan a trip"}]] inline std::string
    plan([[= mcp::completes{city_names}]] std::string city,
         [[= mcp::completes{streets}]] std::string street, Season season,
         std::string note = "") {
  return city + street + note + (season == Season::winter ? " in winter" : "");
}

// A provider on an enum parameter replaces its enumerators.
[[= mcp::prompt{"Schedule a trip"}]] inline std::string
    schedule([[= mcp::completes{revision}]] Season when,
             [[ = mcp::name{"pageToken"}, = mcp::completes{paged} ]] std::string page) {
  return page + (when == Season::spring ? " in spring" : "");
}

[[= mcp::prompt{"Push the limits"}]] inline std::string
    limits([[= mcp::completes{many}]] std::string a,
           [[= mcp::completes{many_unknown}]] std::string b,
           [[= mcp::completes{refused}]] std::string c,
           [[= mcp::completes{broken}]] std::string d,
           [[= mcp::completes{thrown}]] std::string e) {
  return a + b + c + d + e;
}

[[= mcp::resource{.uri = "trip://{city}/{season}"}]] inline std::string
    forecast([[= mcp::completes{city_names}]] std::string city, Season season) {
  return city + (season == Season::summer ? " is warm" : " is cold");
}

} // namespace trip

// Resources with a scoped-enum parameter that is not a URI variable, which no
// completion names.
namespace app {

enum class Mode : std::uint8_t { brief, full };

[[= mcp::resource{.uri = "app://status"}]] inline std::string
    status(const Mode mode = Mode::brief) {
  return mode == Mode::brief ? "up" : "up since dawn";
}

[[= mcp::resource{.uri = "app://log/{day}"}]] inline std::string
    log(std::string day, const Mode mode = Mode::full) {
  return day + (mode == Mode::brief ? "" : ": all quiet");
}

} // namespace app

namespace stock {

// A toolbox whose provider reads the cities its tool remembers.
class Atlas {
public:
  [[= mcp::tool{"Remember a city"}]] void remember(std::string city) {
    const std::scoped_lock lock{mutex_};
    cities_.push_back(std::move(city));
  }

  std::vector<std::string> known(const std::string_view typed) const {
    const std::scoped_lock lock{mutex_};
    std::vector<std::string> found;
    for (const std::string& city : cities_) {
      if (city.starts_with(typed)) {
        found.push_back(city);
      }
    }
    return found;
  }

  std::vector<std::string> recent(const std::string_view typed) {
    return {std::string{typed}};
  }

  [[= mcp::prompt{"Visit a city"}]] std::string
      visit([[= mcp::completes{&Atlas::known}]] std::string city) const {
    return "Visit " + city;
  }

  [[= mcp::resource{.uri = "atlas://{city}"}]] std::string
      page([[= mcp::completes{&Atlas::known}]] std::string city) const {
    return "About " + city;
  }

private:
  mutable std::mutex mutex_;
  std::vector<std::string> cities_;
};

struct Other {};

} // namespace stock

// What the static_asserts of Server::add and Server::completes() reject.
namespace wrong {

inline std::vector<std::string> takes_int(int /*unused*/) { return {}; }
inline int returns_int(std::string_view /*unused*/) { return 0; }

[[= mcp::prompt{"Takes the wrong thing"}]] inline std::string
    argument([[= mcp::completes{takes_int}]] std::string city) {
  return city;
}

[[= mcp::prompt{"Returns the wrong thing"}]] inline std::string
    returned([[= mcp::completes{returns_int}]] std::string city) {
  return city;
}

[[= mcp::prompt{"Completes twice"}]] inline std::string twice([[
  = mcp::completes{trip::city_names}, = mcp::completes{trip::city_names}
]] std::string city) {
  return city;
}

[[= mcp::prompt{"Names a member without a toolbox"}]] inline std::string
    member([[= mcp::completes{&stock::Atlas::known}]] std::string city) {
  return city;
}

[[= mcp::tool{"A tool's parameters are not completed"}]] inline std::string
    tool([[= mcp::completes{trip::city_names}]] std::string city) {
  return city;
}

// A defaulted parameter that the URI template does not name is never
// completed.
[[= mcp::resource{.uri = "wrong://fixed"}]] inline std::string
    fixed([[= mcp::completes{trip::city_names}]] std::string city = "Oslo") {
  return city;
}

[[= mcp::resource{.uri = "wrong://{day}"}]] inline std::string
    day(std::string day, [[= mcp::completes{trip::city_names}]] std::string city = "") {
  return day + city;
}

// What the server supplies is never completed.
[[= mcp::prompt{"Completes the context"}]] inline std::string
    context([[= mcp::completes{trip::city_names}]] const mcp::Context& /*unused*/,
            std::string city) {
  return city;
}

[[= mcp::resource{.uri = "wrong://{city}/stop"}]] inline std::string
    stop(std::string city,
         [[= mcp::completes{trip::city_names}]] std::stop_token token) {
  return token.stop_requested() ? "" : city;
}

using CityFunction = std::vector<std::string>(std::string_view);
using KnownMember = std::vector<std::string> (stock::Atlas::*)(std::string_view) const;

[[= mcp::prompt{"Names a null function"}]] inline std::string
    null([[= mcp::completes{static_cast<CityFunction*>(nullptr)}]] std::string city) {
  return city;
}

// A toolbox whose provider is a null member pointer.
struct Atlas : stock::Atlas {
  [[= mcp::prompt{"Names a null member"}]] std::string
      null([[= mcp::completes{static_cast<KnownMember>(nullptr)}]] std::string city) {
    return city;
  }
};

} // namespace wrong

using CityPointer = std::vector<std::string> (*)(std::string_view);
using IntPointer = std::vector<std::string> (*)(int);
using IntResult = int (*)(std::string_view);

static_assert(mcp::detail::provider_problem<CityPointer, void>().empty());
static_assert(mcp::detail::provider_problem<IntPointer, void>() ==
              "takes neither a std::string_view nor a const mcp::CompletionRequest&, "
              "after an optional const mcp::Context&");
static_assert(mcp::detail::provider_problem<IntResult, void>() ==
              "returns neither a std::vector<std::string> nor an mcp::Completion, nor "
              "a Result of either");
static_assert(
    mcp::detail::provider_problem<decltype(&stock::Atlas::known), stock::Atlas>()
        .empty());
static_assert(
    mcp::detail::provider_problem<decltype(&stock::Atlas::known), const stock::Atlas>()
        .empty());
static_assert(
    mcp::detail::provider_problem<decltype(&stock::Atlas::known), void>() ==
    "is a member function; add a std::shared_ptr of its class to the server as a "
    "toolbox");
static_assert(
    mcp::detail::provider_problem<decltype(&stock::Atlas::known), stock::Other>() ==
    "is a member of a class that the toolbox is not");
static_assert(mcp::detail::provider_problem<decltype(&stock::Atlas::recent),
                                            const stock::Atlas>() ==
              "is not a const member function, and the toolbox is const");

template <std::meta::info Function,
          mcp::detail::completing Kind = mcp::detail::completing::prompt,
          typename Object = void>
consteval std::string_view diagnostic_of() {
  return mcp::detail::completion_diagnostic<
      Function, Kind, scrydantic::arguments_t<Function, mcp::Context>, Object>();
}

constexpr mcp::detail::completing resource = mcp::detail::completing::resource;

static_assert(diagnostic_of<^^trip::plan>().empty());
static_assert(diagnostic_of<^^wrong::argument>() ==
              "mcp::Server::add(): the parameter city of std::string "
              "wrong::argument(std::string) has a "
              "provider that takes neither a std::string_view nor a const "
              "mcp::CompletionRequest&, after an optional const mcp::Context&");
static_assert(diagnostic_of<^^wrong::returned>() ==
              "mcp::Server::add(): the parameter city of std::string "
              "wrong::returned(std::string) has a "
              "provider that returns neither a std::vector<std::string> nor an "
              "mcp::Completion, nor a Result of either");
static_assert(diagnostic_of<^^wrong::twice>() ==
              "mcp::Server::add(): the parameter city of std::string "
              "wrong::twice(std::string) carries "
              "mcp::completes more than once");
static_assert(diagnostic_of<^^wrong::member>() ==
              "mcp::Server::add(): the parameter city of std::string "
              "wrong::member(std::string) has a "
              "provider that is a member function; add a std::shared_ptr of its "
              "class to the server as a toolbox");
static_assert(diagnostic_of<^^trip::forecast, resource>().empty());
static_assert(diagnostic_of<^^app::status, resource>().empty());
static_assert(diagnostic_of<^^app::log, resource>().empty());
static_assert(diagnostic_of<^^wrong::fixed, resource>() ==
              "mcp::Server::add(): the parameter city of std::string "
              "wrong::fixed(std::string) is not a variable of the URI template, and "
              "mcp::completes completes only a resource template's variables");
static_assert(diagnostic_of<^^wrong::day, resource>() ==
              "mcp::Server::add(): the parameter city of std::string "
              "wrong::day(std::string, std::string) is not a variable of the URI "
              "template, and mcp::completes completes only a resource template's "
              "variables");
static_assert(diagnostic_of<^^wrong::context>() ==
              "mcp::Server::add(): a parameter of std::string "
              "wrong::context(const mcp::Context&, std::string) is supplied by the "
              "server, and mcp::completes completes only what a client gives");
static_assert(diagnostic_of<^^wrong::stop, resource>() ==
              "mcp::Server::add(): the parameter token of std::string "
              "wrong::stop(std::string, std::stop_token) is supplied by the server, "
              "and mcp::completes completes only what a client gives");
static_assert(diagnostic_of<^^wrong::null>() ==
              "mcp::Server::add(): the parameter city of std::string "
              "wrong::null(std::string) has a provider that is a null pointer");
static_assert(diagnostic_of<^^wrong::Atlas::null, mcp::detail::completing::prompt,
                            wrong::Atlas>() ==
              "mcp::Server::add(): the parameter city of std::string "
              "wrong::Atlas::null(std::string) has a provider that is a null "
              "pointer");
static_assert(diagnostic_of<^^stock::Atlas::visit, mcp::detail::completing::prompt,
                            const stock::Atlas>()
                  .empty());
static_assert(mcp::detail::tool_completes_diagnostic(^^trip).empty());
static_assert(mcp::detail::tool_completes_diagnostic(^^stock::Atlas).empty());
static_assert(mcp::detail::tool_completes_diagnostic(^^wrong::tool) ==
              "mcp::Server::add(): std::string wrong::tool(std::string) is a tool, and "
              "mcp::completes "
              "completes only the parameters of a prompt or a resource template");
static_assert(mcp::detail::runtime_provider_diagnostic<CityPointer>().empty());
static_assert(mcp::detail::runtime_provider_diagnostic<IntPointer>() ==
              "mcp::Server::completes(): the provider takes neither a "
              "std::string_view nor a const mcp::CompletionRequest&, after an "
              "optional const mcp::Context&");
static_assert(
    mcp::detail::runtime_provider_diagnostic<decltype(&stock::Atlas::known)>() ==
    "mcp::Server::completes(): the provider is a pointer to member; give a "
    "function object that calls it on its object");

namespace {

constexpr std::array<mcp::Era, 3> eras{mcp::Era::modern, mcp::Era::legacy,
                                       mcp::Era::automatic};

mcp::ClientOptions options(const mcp::Era era) {
  return {.name = "zoo", .version = "0.3.0", .era = era};
}

mcp::Server trip_server(std::vector<std::string>& log) {
  mcp::Server server{"sample", "0.0.1"};
  server.log([&log](const std::string_view line) { log.emplace_back(line); });
  server.add<^^trip>();
  return server;
}

// A completion/complete request of the modern revision for an argument of a
// prompt, with further members such as `"context":{...}`, or none.
std::string complete_prompt(const std::string_view id, const std::string_view prompt,
                            const std::string_view argument,
                            const std::string_view value,
                            const std::string_view more = {}) {
  std::string members = R"("ref":{"type":"ref/prompt","name":")";
  members += prompt;
  members += R"("},"argument":{"name":")";
  members += argument;
  members += R"(","value":")";
  members += value;
  members += R"("})";
  if (!more.empty()) {
    members += ",";
    members += more;
  }
  return modern(id, "completion/complete", members);
}

std::string completed(const std::string_view id, const std::string_view completion) {
  std::string text{"{"};
  text += server_info;
  text += R"(,"completion":)";
  text += completion;
  text += R"(,"resultType":"complete"})";
  return result(id, text);
}

std::vector<std::string> values_of(const mcp::Reply<mcp::Completion>& completion) {
  REQUIRE(completion.has_value());
  return completion->values;
}

} // namespace

TEST_CASE("a provider suggests values for a prompt's argument") {
  std::vector<std::string> log;
  const mcp::Server server = trip_server(log);
  REQUIRE(server.status());
  mcp::Connection connection{server};

  CHECK(connection.handle(complete_prompt("1", "plan", "city", "L")) ==
        completed(
            "1", R"({"hasMore":false,"total":3,"values":["Lima","Lisbon","London"]})"));
  // The server filters nothing: what was typed is the provider's to read.
  CHECK(connection.handle(complete_prompt("2", "plan", "city", "Z")) ==
        completed("2", R"({"hasMore":false,"total":0,"values":[]})"));
  // A provider that pages its own is sent as it says, and an unknown total is
  // left out.
  CHECK(connection.handle(complete_prompt("3", "schedule", "pageToken", "p")) ==
        completed("3", R"({"hasMore":true,"total":40,"values":["p1","p2"]})"));
  CHECK(connection.handle(complete_prompt("4", "schedule", "when", "x")) ==
        completed("4", R"({"hasMore":false,"values":["2026-07-28","x"]})"));
  // An argument without a provider is suggested nothing.
  CHECK(connection.handle(complete_prompt("5", "plan", "note", "a")) ==
        completed("5", R"({"hasMore":false,"total":0,"values":[]})"));
  CHECK(connection.handle(complete_prompt("6", "plan", "nope", "a")) ==
        completed("6", R"({"hasMore":false,"total":0,"values":[]})"));
}

TEST_CASE("a provider reads the arguments chosen already") {
  std::vector<std::string> log;
  const mcp::Server server = trip_server(log);
  mcp::Connection connection{server};

  CHECK(
      connection.handle(
          complete_prompt("1", "plan", "street", "Rua",
                          R"("context":{"arguments":{"city":"Lisbon"}})")) ==
      completed("1",
                R"({"hasMore":false,"total":2,"values":["Lisbon Rua","2026-07-28"]})"));
  // A provider's refusal is the client's to fix.
  CHECK(connection.handle(complete_prompt("2", "plan", "street", "Rua")) ==
        error("2", -32602, "Invalid params: choose a city first"));
  CHECK(connection.handle(complete_prompt("3", "plan", "street", "Rua",
                                          R"("context":{"arguments":null})")) ==
        error("3", -32602, "Invalid params: choose a city first"));
  CHECK(connection.handle(complete_prompt("4", "plan", "street", "Rua",
                                          R"("context":{"arguments":{"city":1}})")) ==
        error("4", -32602,
              "Invalid params: context.arguments must be an object of strings"));
  CHECK(connection.handle(complete_prompt("5", "plan", "street", "Rua",
                                          R"("context":{"arguments":[]})")) ==
        error("5", -32602,
              "Invalid params: context.arguments must be an object of strings"));
  // A context that is not an object is refused as a malformed one is, and an
  // absent or null one is no context.
  CHECK(connection.handle(
            complete_prompt("8", "plan", "street", "Rua", R"("context":123)")) ==
        error("8", -32602, "Invalid params: context must be an object"));
  CHECK(connection.handle(
            complete_prompt("9", "plan", "street", "Rua", R"("context":["city"])")) ==
        error("9", -32602, "Invalid params: context must be an object"));
  CHECK(connection.handle(
            complete_prompt("10", "plan", "street", "Rua", R"("context":null)")) ==
        error("10", -32602, "Invalid params: choose a city first"));
  CHECK(connection.handle(
            complete_prompt("11", "plan", "city", "Li", R"("context":{})")) ==
        completed("11", R"({"hasMore":false,"total":2,"values":["Lima","Lisbon"]})"));
  CHECK(connection.handle(modern("6", "completion/complete",
                                 R"("ref":{"type":"ref/prompt","name":"plan"},)"
                                 R"("argument":{"name":"city"})")) ==
        error("6", -32602,
              "Invalid params: argument must have a name and a value that are "
              "strings"));
  CHECK(connection.handle(modern("7", "completion/complete",
                                 R"("ref":{"type":"ref/prompt","name":"plan"})")) ==
        error("7", -32602,
              "Invalid params: argument must have a name and a value that are "
              "strings"));
}

TEST_CASE("a scoped enum is suggested its enumerators unless it has a provider") {
  std::vector<std::string> log;
  const mcp::Server server = trip_server(log);
  mcp::Connection connection{server};

  // Those that begin with what was typed, ignoring case.
  CHECK(connection.handle(complete_prompt("1", "plan", "season", "S")) ==
        completed("1", R"({"hasMore":false,"total":2,"values":["spring","summer"]})"));
  CHECK(connection.handle(complete_prompt("2", "plan", "season", "")) ==
        completed("2", R"({"hasMore":false,"total":4,)"
                       R"("values":["spring","summer","autumn","winter"]})"));
  CHECK(connection.handle(complete_prompt("3", "plan", "season", "x")) ==
        completed("3", R"({"hasMore":false,"total":0,"values":[]})"));
  // The provider of `when` replaces its enumerators.
  CHECK(connection.handle(complete_prompt("4", "schedule", "when", "s")) ==
        completed("4", R"({"hasMore":false,"values":["2026-07-28","s"]})"));
}

TEST_CASE("a resource template's variables are completed") {
  std::vector<std::string> log;
  const mcp::Server server = trip_server(log);
  mcp::Connection connection{server};

  CHECK(connection.handle(
            modern("1", "completion/complete",
                   R"("ref":{"type":"ref/resource","uri":"trip://{city}/{season}"},)"
                   R"("argument":{"name":"city","value":"O"})")) ==
        completed("1", R"({"hasMore":false,"total":1,"values":["Oslo"]})"));
  CHECK(connection.handle(
            modern("2", "completion/complete",
                   R"("ref":{"type":"ref/resource","uri":"trip://{city}/{season}"},)"
                   R"("argument":{"name":"season","value":"au"},)"
                   R"("context":{"arguments":{"city":"Oslo"}})")) ==
        completed("2", R"({"hasMore":false,"total":1,"values":["autumn"]})"));
}

TEST_CASE("a resource's enum parameter that is not a URI variable is not completed") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^app>();
  REQUIRE(server.status());
  mcp::Connection connection{server};

  // A defaulted parameter of a fixed URI, or of a template that does not name
  // it, is not given its enumerators.
  CHECK(
      connection.handle(modern("1", "completion/complete",
                               R"("ref":{"type":"ref/resource","uri":"app://status"},)"
                               R"("argument":{"name":"mode","value":"b"})")) ==
      completed("1", R"({"hasMore":false,"total":0,"values":[]})"));
  CHECK(connection.handle(
            modern("2", "completion/complete",
                   R"("ref":{"type":"ref/resource","uri":"app://log/{day}"},)"
                   R"("argument":{"name":"mode","value":"f"})")) ==
        completed("2", R"({"hasMore":false,"total":0,"values":[]})"));
  mcp::Reply<mcp::Client> client = mcp::connect(server);
  REQUIRE(client.has_value());
  CHECK(client->read<std::string>("app://status") == "up");
  CHECK(client->read<std::string>("app://log/monday") == "monday: all quiet");
}

TEST_CASE("a completion sends 100 values at most") {
  std::vector<std::string> log;
  const mcp::Server server = trip_server(log);
  mcp::Connection connection{server};

  const auto values = [](const std::size_t count) {
    std::string text = "[";
    for (std::size_t value = 0; value < count; ++value) {
      text += (value == 0 ? R"(")" : R"(,")") + std::string{"v"} +
              std::to_string(value) + R"(")";
    }
    return text + "]";
  };
  // A list says how many there are in all.
  CHECK(connection.handle(complete_prompt("1", "limits", "a", "")) ==
        completed("1", R"({"hasMore":true,"total":150,"values":)" + values(100) + "}"));
  // A provider that does not know its total is not given one.
  CHECK(connection.handle(complete_prompt("2", "limits", "b", "")) ==
        completed("2", R"({"hasMore":true,"values":)" + values(100) + "}"));
}

TEST_CASE("a provider that fails or throws fails the request, and the server goes on") {
  std::vector<std::string> log;
  const mcp::Server server = trip_server(log);
  mcp::Connection connection{server};

  CHECK(connection.handle(complete_prompt("1", "limits", "c", "q")) ==
        error("1", -32602, "Invalid params: nothing begins with q"));
  CHECK(log.empty());
  CHECK(connection.handle(complete_prompt("2", "limits", "d", "q")) ==
        error("2", -32603, "Internal error"));
  CHECK(connection.handle(complete_prompt("3", "limits", "e", "q")) ==
        error("3", -32603, "Internal error"));
  CHECK(log ==
        std::vector<std::string>{
            "completion of prompt limits argument d failed: the index is corrupt",
            "completion of prompt limits argument e threw: the atlas is gone"});
  CHECK(connection.handle(complete_prompt("4", "plan", "city", "Os")) ==
        completed("4", R"({"hasMore":false,"total":1,"values":["Oslo"]})"));
}

TEST_CASE("a legacy session completes as a modern request does") {
  std::vector<std::string> log;
  const mcp::Server server = trip_server(log);
  mcp::Connection connection{server};
  REQUIRE(connection.handle(support::initialize("2025-11-25")).has_value());

  CHECK(connection.handle(legacy("1", "completion/complete",
                                 R"({"ref":{"type":"ref/prompt","name":"plan"},)"
                                 R"("argument":{"name":"street","value":"Via"},)"
                                 R"("context":{"arguments":{"city":"Lima"}}})")) ==
        result("1", R"({"completion":{"hasMore":false,"total":2,)"
                    R"("values":["Lima Via","2025-11-25"]}})"));
  CHECK(connection.handle(legacy("2", "completion/complete",
                                 R"({"ref":{"type":"ref/prompt","name":"limits"},)"
                                 R"("argument":{"name":"e","value":""}})")) ==
        error("2", -32603, "Internal error"));
}

TEST_CASE("a client completes through a provider in each era") {
  std::vector<std::string> log;
  const mcp::Server server = trip_server(log);
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());
    CHECK(client->server().has("completions"));

    const mcp::Reply<mcp::Completion> city =
        client->complete(mcp::PromptReference{"plan"}, "city", "Li");
    CHECK(values_of(city) == std::vector<std::string>{"Lima", "Lisbon"});
    CHECK(city->total == 2);
    CHECK_FALSE(city->has_more);

    const std::string version = era == mcp::Era::legacy ? "2025-11-25" : "2026-07-28";
    CHECK(values_of(client->complete(mcp::PromptReference{"plan"}, "street", "Rua",
                                     {{"city", "Lisbon"}})) ==
          std::vector<std::string>{"Lisbon Rua", version});
    CHECK(values_of(client->complete(
              mcp::ResourceTemplateReference{"trip://{city}/{season}"}, "season", "w",
              {{"city", "Oslo"}})) == std::vector<std::string>{"winter"});

    const mcp::Reply<mcp::Completion> paged =
        client->complete(mcp::PromptReference{"schedule"}, "pageToken", "t");
    REQUIRE(paged.has_value());
    CHECK(paged->total == 40);
    CHECK(paged->has_more);

    const mcp::Reply<mcp::Completion> many =
        client->complete(mcp::PromptReference{"limits"}, "b", "");
    REQUIRE(many.has_value());
    CHECK(many->values.size() == 100);
    CHECK_FALSE(many->total.has_value());
    CHECK(many->has_more);

    const mcp::Reply<mcp::Completion> refused =
        client->complete(mcp::PromptReference{"limits"}, "c", "q");
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().fault == mcp::Fault::rejected);
    CHECK(refused.error().code == -32602);

    const mcp::Reply<mcp::Completion> thrown =
        client->complete(mcp::PromptReference{"limits"}, "e", "q");
    REQUIRE_FALSE(thrown.has_value());
    CHECK(thrown.error().code == -32603);
  }
}

TEST_CASE("a toolbox's member suggests from the toolbox's state") {
  mcp::Server server{"atlas", "0.0.1"};
  const auto atlas = std::make_shared<stock::Atlas>();
  server.add(atlas);
  REQUIRE(server.status());
  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());
    CHECK(values_of(client->complete(mcp::PromptReference{"visit"}, "city", "")) ==
          (era == eras.front() ? std::vector<std::string>{}
                               : std::vector<std::string>{"Quito", "Quebec"}));
    if (era == eras.front()) {
      REQUIRE(client->call_tool("remember", R"({"city":"Quito"})").has_value());
      REQUIRE(client->call_tool("remember", R"({"city":"Quebec"})").has_value());
    }
    CHECK(values_of(client->complete(mcp::PromptReference{"visit"}, "city", "Qui")) ==
          std::vector<std::string>{"Quito"});
    CHECK(values_of(client->complete(mcp::ResourceTemplateReference{"atlas://{city}"},
                                     "city", "Que")) ==
          std::vector<std::string>{"Quebec"});
  }
}

TEST_CASE("Server::completes sets a provider at run time") {
  std::vector<std::string> log;
  mcp::Server server = trip_server(log);
  // A function object that captures state, in place of the annotation's.
  const auto notes = std::make_shared<std::vector<std::string>>(
      std::vector<std::string>{"bring an umbrella", "book a guide"});
  server.completes(mcp::PromptReference{"plan"}, "note",
                   [notes](const std::string_view typed) {
                     std::vector<std::string> found;
                     for (const std::string& note : *notes) {
                       if (note.starts_with(typed)) {
                         found.push_back(note);
                       }
                     }
                     return found;
                   });
  server.completes(
      mcp::PromptReference{"plan"}, "city", [](const mcp::CompletionRequest& request) {
        return mcp::Completion{.values = {"Rome " + std::string{request.value}},
                               .total = 1,
                               .has_more = false};
      });
  server.completes(
      mcp::ResourceTemplateReference{"trip://{city}/{season}"}, "season",
      mcp::CompletionProvider{
          [](const mcp::Context& /*unused*/,
             const mcp::CompletionRequest& request) -> mcp::Result<mcp::Completion> {
            return mcp::Completion{.values = {std::string{request.value} + "!"}};
          }});
  REQUIRE(server.status());

  for (const mcp::Era era : eras) {
    mcp::Reply<mcp::Client> client = mcp::connect(server, options(era));
    REQUIRE(client.has_value());
    CHECK(values_of(client->complete(mcp::PromptReference{"plan"}, "note", "b")) ==
          std::vector<std::string>{"bring an umbrella", "book a guide"});
    CHECK(values_of(client->complete(mcp::PromptReference{"plan"}, "city", "x")) ==
          std::vector<std::string>{"Rome x"});
    CHECK(values_of(
              client->complete(mcp::ResourceTemplateReference{"trip://{city}/{season}"},
                               "season", "s")) == std::vector<std::string>{"s!"});
    // The template's other variable keeps its annotation's provider.
    CHECK(values_of(
              client->complete(mcp::ResourceTemplateReference{"trip://{city}/{season}"},
                               "city", "Os")) == std::vector<std::string>{"Oslo"});
  }
  notes->push_back("bake bread");
  mcp::Reply<mcp::Client> client = mcp::connect(server);
  REQUIRE(client.has_value());
  CHECK(values_of(client->complete(mcp::PromptReference{"plan"}, "note", "ba")) ==
        std::vector<std::string>{"bake bread"});
}

TEST_CASE("Server::completes given an empty provider or a null function suggests "
          "nothing") {
  std::vector<std::string> log;
  mcp::Server server = trip_server(log);
  server.completes(mcp::PromptReference{"plan"}, "city",
                   static_cast<wrong::CityFunction*>(nullptr));
  // An empty provider turns off the enumerators of a scoped enum.
  server.completes(mcp::PromptReference{"plan"}, "season", mcp::CompletionProvider{});
  server.completes(mcp::ResourceTemplateReference{"trip://{city}/{season}"}, "season",
                   mcp::CompletionProvider{});
  REQUIRE(server.status());
  mcp::Connection connection{server};

  CHECK(connection.handle(complete_prompt("1", "plan", "city", "L")) ==
        completed("1", R"({"hasMore":false,"total":0,"values":[]})"));
  CHECK(connection.handle(complete_prompt("2", "plan", "season", "s")) ==
        completed("2", R"({"hasMore":false,"total":0,"values":[]})"));
  CHECK(connection.handle(
            modern("3", "completion/complete",
                   R"("ref":{"type":"ref/resource","uri":"trip://{city}/{season}"},)"
                   R"("argument":{"name":"season","value":"s"})")) ==
        completed("3", R"({"hasMore":false,"total":0,"values":[]})"));
  // What it did not set keeps its provider.
  CHECK(connection.handle(complete_prompt("4", "schedule", "when", "s")) ==
        completed("4", R"({"hasMore":false,"values":["2026-07-28","s"]})"));
}

TEST_CASE("Server::completes naming what is not there makes the server fail") {
  const auto status_after = [](const auto& set) {
    std::vector<std::string> log;
    mcp::Server server = trip_server(log);
    set(server);
    const mcp::Status status = server.status();
    REQUIRE_FALSE(status.has_value());
    return status.error().message;
  };
  const auto none = [](const std::string_view /*typed*/) {
    return std::vector<std::string>{};
  };
  CHECK(status_after([&](mcp::Server& server) {
          server.completes(mcp::PromptReference{"fly"}, "city", none);
        }) == R"(completes() names no prompt "fly")");
  CHECK(status_after([&](mcp::Server& server) {
          server.completes(mcp::PromptReference{"plan"}, "days", none);
        }) == R"(completes() names no argument "days" of prompt "plan")");
  CHECK(status_after([&](mcp::Server& server) {
          server.completes(mcp::ResourceTemplateReference{"trip://{town}"}, "town",
                           none);
        }) == R"(completes() names no resource template "trip://{town}")");
  CHECK(
      status_after([&](mcp::Server& server) {
        server.completes(mcp::ResourceTemplateReference{"trip://{city}/{season}"},
                         "day", none);
      }) ==
      R"(completes() names no variable "day" of resource template "trip://{city}/{season}")");
  // The first problem is the one reported.
  CHECK(status_after([&](mcp::Server& server) {
          server.completes(mcp::PromptReference{"fly"}, "city", none);
          server.completes(mcp::PromptReference{"swim"}, "city", none);
        }) == R"(completes() names no prompt "fly")");
}

TEST_CASE("a prompt or a resource bound by hand carries its providers") {
  const auto get = [](const mcp::Context& /*unused*/,
                      const scrydantic::JsonView& /*unused*/)
      -> mcp::Result<std::vector<mcp::PromptMessage>> { return {}; };
  const auto read = [](const mcp::Context& /*unused*/,
                       const std::string_view /*unused*/,
                       const scrydantic::JsonView& /*unused*/)
      -> mcp::Result<std::vector<mcp::ResourceContents>> { return {}; };
  const mcp::CompletionProvider echo =
      [](const mcp::Context& /*unused*/,
         const mcp::CompletionRequest& request) -> mcp::Result<mcp::Completion> {
    return mcp::Completion{.values = {std::string{request.value}}};
  };

  mcp::Server server{"hand", "0.0.1"};
  std::vector<mcp::BoundPrompt> prompts;
  prompts.push_back({.name = "greet",
                     .arguments = {{.name = "who"}, {.name = "how"}},
                     .get = get,
                     .completions = {{"who", echo}, {"how", {}}}});
  server.add(std::move(prompts));
  std::vector<mcp::BoundResource> resources;
  resources.push_back({.uri = "hand://{+path}",
                       .is_template = true,
                       .name = "file",
                       .read = read,
                       .completions = {{"path", echo}}});
  server.add(std::move(resources));
  REQUIRE(server.status());

  mcp::Reply<mcp::Client> client = mcp::connect(server);
  REQUIRE(client.has_value());
  CHECK(values_of(client->complete(mcp::PromptReference{"greet"}, "who", "Ann")) ==
        std::vector<std::string>{"Ann"});
  // An empty provider suggests nothing.
  CHECK(values_of(client->complete(mcp::PromptReference{"greet"}, "how", "k")).empty());
  CHECK(values_of(client->complete(mcp::ResourceTemplateReference{"hand://{+path}"},
                                   "path", "a/b")) == std::vector<std::string>{"a/b"});

  mcp::Server unknown{"hand", "0.0.1"};
  std::vector<mcp::BoundPrompt> stray;
  stray.push_back({.name = "greet", .get = get, .completions = {{"who", echo}}});
  unknown.add(std::move(stray));
  REQUIRE_FALSE(unknown.status().has_value());
  CHECK(unknown.status().error().message ==
        R"(prompt "greet" has no argument "who" to complete)");

  mcp::Server fixed{"hand", "0.0.1"};
  std::vector<mcp::BoundResource> plain;
  plain.push_back({.uri = "hand://about",
                   .name = "about",
                   .read = read,
                   .completions = {{"x", echo}}});
  fixed.add(std::move(plain));
  REQUIRE_FALSE(fixed.status().has_value());
  CHECK(fixed.status().error().message ==
        R"(resource "hand://about" has no variable "x" to complete)");
}
