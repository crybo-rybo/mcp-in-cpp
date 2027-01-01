// tools/call: what a tool's return value, its refusal, and its failure each
// become, and which mistakes in a request are the protocol's to report.
#include "support.hpp"

#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mcp/client.hpp>
#include <mcp/mcp.hpp>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

using support::called;
using support::error;
using support::modern;
using support::text_content;

TEST_CASE("a returned value is text for the model and structured content") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);
  mcp::Connection connection{server};

  CHECK(connection.handle(
            modern("1", "tools/call", R"("name":"add","arguments":{"a":2,"b":3})")) ==
        called("1", text_content("5", false), "5"));
  CHECK(connection.handle(modern("2", "tools/call",
                                 R"("name":"mirror","arguments":{"x":1,"y":-2})")) ==
        called("2", text_content(R"({\"x\":-1,\"y\":2})", false), R"({"x":-1,"y":2})"));
  CHECK(log.empty());
}

TEST_CASE("a returned string is the text itself, not its JSON spelling") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);
  mcp::Connection connection{server};

  CHECK(connection.handle(modern(
            "1", "tools/call", R"("name":"greet","arguments":{"who":"\"Ada\"\n"})")) ==
        called("1", text_content(R"(hello \"Ada\"\n)", false), R"("hello \"Ada\"\n")"));
}

TEST_CASE("a call may leave its arguments out") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);
  mcp::Connection connection{server};

  // `greet` then runs with its own default argument.
  CHECK(connection.handle(modern("1", "tools/call", R"("name":"greet")")) ==
        called("1", text_content("hello world", false), R"("hello world")"));
  CHECK(connection.handle(
            modern("2", "tools/call", R"("name":"greet","arguments":{})")) ==
        called("2", text_content("hello world", false), R"("hello world")"));
}

TEST_CASE("a tool that returns nothing has no content") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);
  mcp::Connection connection{server};

  CHECK(connection.handle(modern("1", "tools/call", R"("name":"nothing")")) ==
        called("1", R"("content":[],"isError":false)"));
}

TEST_CASE("a call may carry members the server has no use for") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);
  mcp::Connection connection{server};

  // Answers to questions the tool never asks.
  CHECK(connection.handle(modern("1", "tools/call",
                                 R"("name":"add","arguments":{"a":2,"b":3},"task":{},)"
                                 R"("inputResponses":{"x":{"action":"accept"}})")) ==
        called("1", text_content("5", false), "5"));
}

TEST_CASE("a requestState that the server did not sign is invalid params") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);
  mcp::Connection connection{server};

  CHECK(connection.handle(
            modern("1", "tools/call",
                   R"("name":"add","arguments":{"a":2,"b":3},"requestState":"abc")")) ==
        R"({"error":{"code":-32602,"data":{"reason":"invalid_request_state"},)"
        R"("message":"Invalid or expired requestState"},"id":1,"jsonrpc":"2.0"})");
}

TEST_CASE("a malformed call is a protocol error") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);
  mcp::Connection connection{server};

  CHECK(connection.handle(modern("1", "tools/call")) ==
        error("1", -32602, "Invalid params: name must be a string"));
  CHECK(connection.handle(modern("2", "tools/call", R"("name":7)")) ==
        error("2", -32602, "Invalid params: name must be a string"));
  CHECK(connection.handle(
            modern("3", "tools/call", R"("name":"add","arguments":[2,3])")) ==
        error("3", -32602, "Invalid params: arguments must be an object"));
  CHECK(connection.handle(modern("4", "tools/call", R"("name":"fly")")) ==
        error("4", -32602, "Unknown tool: fly"));
  CHECK(log.empty());
}

TEST_CASE("arguments the tool cannot take are a tool error the model can read") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);
  mcp::Connection connection{server};

  CHECK(connection.handle(
            modern("1", "tools/call", R"("name":"add","arguments":{"a":"2","c":1})")) ==
        called("1", text_content(R"($ contains unknown member \"c\"\n)"
                                 R"($.a must be an integer\n)"
                                 "$.b is a required member",
                                 true)));
  CHECK(log.empty());
}

TEST_CASE("a tool's refusal is a tool error with the tool's words for the model") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);
  mcp::Connection connection{server};

  // The host's text, "the door is locked", is not sent.
  CHECK(connection.handle(modern("1", "tools/call", R"("name":"refuse")")) ==
        called("1", text_content("not today", true)));
  CHECK(log.empty());
}

TEST_CASE("a tool that throws fails the call and keeps its reason on the server") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);
  mcp::Connection connection{server};

  CHECK(connection.handle(modern("1", "tools/call", R"("name":"explode")")) ==
        called("1", text_content("the tool failed", true)));
  CHECK(log == std::vector<std::string>{"tool explode threw: a secret detail"});

  // The connection goes on serving.
  CHECK(connection.handle(
            modern("2", "tools/call", R"("name":"add","arguments":{"a":2,"b":3})")) ==
        called("2", text_content("5", false), "5"));
}

TEST_CASE("a result that breaks its own output schema is not sent") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);
  mcp::Connection connection{server};

  CHECK(connection.handle(modern("1", "tools/call", R"("name":"overflow")")) ==
        called("1", text_content("the tool failed", true)));
  CHECK(log == std::vector<std::string>{
                   "tool overflow failed: result $.value must be at most 100"});
}

TEST_CASE("progress reaches a client that asked for it") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);
  mcp::Connection connection{server};

  std::vector<std::string> sent;
  const mcp::Notify notify = [&sent](const std::string_view message) {
    sent.emplace_back(message);
  };

  SECTION("with the client's own token, and only while each report is greater") {
    CHECK(
        connection.handle(
            R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"count",)"
            R"("arguments":{"steps":2},"_meta":{"progressToken":"t-1",)"
            R"("io.modelcontextprotocol/protocolVersion":"2026-07-28",)"
            R"("io.modelcontextprotocol/clientCapabilities":{}}}})",
            notify) == called("1", text_content("2", false), "2"));
    CHECK(sent == std::vector<std::string>{
                      R"({"jsonrpc":"2.0","method":"notifications/progress",)"
                      R"("params":{"progress":1,"progressToken":"t-1","total":2}})",
                      R"({"jsonrpc":"2.0","method":"notifications/progress",)"
                      R"("params":{"progress":2,"progressToken":"t-1","total":2}})"});
  }

  SECTION("with an integer token, in a legacy session too") {
    REQUIRE(connection.handle(support::initialize("2025-11-25")).has_value());
    CHECK(connection
              .handle(support::legacy("1", "tools/call",
                                      R"({"name":"count","arguments":{"steps":1},)"
                                      R"("_meta":{"progressToken":7}})"),
                      notify)
              .has_value());
    CHECK(sent == std::vector<std::string>{
                      R"({"jsonrpc":"2.0","method":"notifications/progress",)"
                      R"("params":{"progress":1,"progressToken":7,"total":1}})"});
  }

  SECTION("and no one else") {
    CHECK(connection.handle(
              modern("1", "tools/call", R"("name":"count","arguments":{"steps":2})"),
              notify) == called("1", text_content("2", false), "2"));
    CHECK(sent.empty());
  }
}

TEST_CASE("a parameter the server supplies is not in the tool's input schema") {
  std::vector<std::string> log;
  const mcp::Server server = support::sample_server(log);

  for (const auto& tool : server.tools()) {
    if (tool.name == "count") {
      CHECK(tool.input_schema.text ==
            std::string{R"({"additionalProperties":false,"properties":{"steps":)"} +
                std::string{support::int32_schema} +
                R"(},"required":["steps"],"type":"object"})");
    }
    if (tool.name == "revision") {
      CHECK(
          tool.input_schema.text ==
          R"({"additionalProperties":false,"properties":{},"required":[],"type":"object"})");
    }
  }
}

namespace media {

[[= mcp::tool{"Show a picture and say what it is"}]] inline mcp::Content picture() {
  const std::array<std::byte, 3> png{std::byte{0x89}, std::byte{'P'}, std::byte{'N'}};
  return {mcp::TextContent{"a picture:"}, mcp::image(png, "image/png"),
          mcp::EmbeddedResource{mcp::text_resource("test://note", "a note")},
          mcp::ResourceLink{.uri = "test://more", .name = "more"}};
}

[[= mcp::tool{"Play a sound, or refuse"}]] inline mcp::Result<mcp::Content>
    sound(const bool play) {
  if (!play) {
    return std::unexpected(mcp::tool_error("not now"));
  }
  return mcp::Content{mcp::audio(std::as_bytes(std::span{"hi", 2}), "audio/wav")};
}

[[= mcp::tool{"Add two integers"}]] inline std::int32_t add(std::int32_t a,
                                                            std::int32_t b) {
  return a + b;
}

struct Gallery {
  [[= mcp::tool{"Describe the gallery"}]] mcp::Content describe() const {
    return {mcp::TextContent{"empty"}};
  }
};

} // namespace media

TEST_CASE("a tool that returns content sends its blocks, with no output schema") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^media>();
  mcp::Connection connection{server};

  const std::optional<std::string> listed =
      connection.handle(modern("1", "tools/list"));
  REQUIRE(listed.has_value());
  // `add` keeps its output schema; the content tools have none.
  CHECK(listed->find(R"("name":"picture","outputSchema")") == std::string::npos);
  CHECK(listed->find(R"("name":"sound","outputSchema")") == std::string::npos);
  CHECK(listed->find(R"("name":"add","outputSchema")") != std::string::npos);

  CHECK(
      connection.handle(modern("2", "tools/call", R"("name":"picture")")) ==
      called(
          "2",
          R"("content":[{"text":"a picture:","type":"text"},)"
          R"({"data":"iVBO","mimeType":"image/png","type":"image"},)"
          R"({"resource":{"mimeType":"text/plain","text":"a note","uri":"test://note"},)"
          R"("type":"resource"},{"name":"more","type":"resource_link","uri":"test://more"}],)"
          R"("isError":false)"));
  CHECK(
      connection.handle(
          modern("3", "tools/call", R"("name":"sound","arguments":{"play":true})")) ==
      called(
          "3",
          R"("content":[{"data":"aGk=","mimeType":"audio/wav","type":"audio"}],"isError":false)"));
  CHECK(connection.handle(modern("4", "tools/call",
                                 R"("name":"sound","arguments":{"play":false})")) ==
        called("4", text_content("not now", true)));
}

TEST_CASE("a toolbox's tool may return content too") {
  mcp::Server server{"sample", "0.0.1"};
  server.add(std::make_shared<const media::Gallery>());
  mcp::Connection connection{server};
  CHECK(connection.handle(modern("1", "tools/call", R"("name":"describe")")) ==
        called("1", text_content("empty", false)));
}

TEST_CASE("text_of joins the text blocks and passes over the rest") {
  const std::array<std::byte, 1> pixel{std::byte{0}};
  const mcp::Content content{
      mcp::TextContent{.text = "first"},
      mcp::image(pixel, "image/png"),
      mcp::TextContent{.text = ""},
      mcp::ResourceLink{.uri = "file:///notes.txt", .name = "notes"},
      mcp::TextContent{.text = "second\nline"},
  };
  CHECK(mcp::text_of(content) == "first\nsecond\nline");
  CHECK(mcp::text_of({}).empty());
  CHECK(mcp::text_of({mcp::image(pixel, "image/png")}).empty());

  const mcp::ToolResult result{.content = content};
  CHECK(result.text() == "first\nsecond\nline");
}

TEST_CASE("base64 spells every length of input") {
  CHECK(mcp::base64("") == "");
  CHECK(mcp::base64("f") == "Zg==");
  CHECK(mcp::base64("fo") == "Zm8=");
  CHECK(mcp::base64("foo") == "Zm9v");
  CHECK(mcp::base64("foobar") == "Zm9vYmFy");
}

namespace v05_features {

struct[[= mcp::transparent]] Port {
  [[= mcp::range{.min = 1, .max = 65535}]] std::uint16_t value{};
};

enum class[[= mcp::description{"Transport mode"}]] Mode : std::uint8_t { tcp, udp };

struct[[= mcp::description{"Port range to scan"}]] Span {
  Port low{.value = 1};
  Port high{.value = 80};
  Mode mode{Mode::tcp};

  [[= mcp::validator]] mcp::Status ordered() const {
    return low.value <= high.value ? mcp::Status{}
                                   : mcp::fail("low must be at most high");
  }
};

[[= mcp::tool{"Scan a port range"}]] inline mcp::Result<std::string>
    scan(Span span, [[= mcp::format{"email"}]] std::string contact,
         [[= mcp::deprecated]] bool legacy = false) {
  if (legacy) {
    return mcp::fail("legacy mode is no longer supported");
  }
  return contact + ":" + std::to_string(span.low.value) + "-" +
         std::to_string(span.high.value);
}

} // namespace v05_features

TEST_CASE("schemacpp 0.5 annotations and helpers work under mcp::") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^v05_features>();
  mcp::Connection connection{server};

  REQUIRE(server.tools().size() == 1);
  const std::string& schema = server.tools()[0].input_schema.text;
  CHECK(schema.find(R"("format":"email")") != std::string::npos);
  CHECK(schema.find(R"("deprecated":true)") != std::string::npos);
  CHECK(schema.find(R"("description":"Port range to scan")") != std::string::npos);
  CHECK(schema.find(R"("description":"Transport mode")") != std::string::npos);
  CHECK(schema.find(R"("maximum":65535,"minimum":1,"type":"integer")") !=
        std::string::npos);

  CHECK(connection.handle(
            modern("1", "tools/call",
                   R"("name":"scan","arguments":{"span":{"low":80,"high":443},)"
                   R"("contact":"ops@example.com"})")) ==
        called("1", text_content("ops@example.com:80-443", false),
               R"("ops@example.com:80-443")"));

  // Member validator rejection reaches the model as a tool error.
  CHECK(connection.handle(
            modern("2", "tools/call",
                   R"("name":"scan","arguments":{"span":{"low":443,"high":80},)"
                   R"("contact":"ops@example.com"})")) ==
        called("2", text_content("$.span low must be at most high", true)));

  // Transparent wrapper constraint runs at the wrapper's path.
  CHECK(connection.handle(
            modern("3", "tools/call",
                   R"("name":"scan","arguments":{"span":{"low":0,"high":80},)"
                   R"("contact":"ops@example.com"})")) ==
        called("3", text_content("$.span.low must be at least 1", true)));

  // mcp::fail() refusal reaches the model as a tool error.
  CHECK(connection.handle(
            modern("4", "tools/call",
                   R"("name":"scan","arguments":{"span":{"low":80,"high":80},)"
                   R"("contact":"ops@example.com","legacy":true})")) ==
        called("4", text_content("legacy mode is no longer supported", true)));
}

namespace lenient_tools {

[[= mcp::tool{"Add two integers"}]] inline std::int32_t add(std::int32_t a,
                                                            std::int32_t b) {
  return a + b;
}

struct Counter {
  [[= mcp::tool{"Step by n"}]] std::int32_t step(std::int32_t n) const { return n + 1; }
};

} // namespace lenient_tools

TEST_CASE("Server::add forwards DecodeOptions to tool argument decoding") {
  constexpr mcp::DecodeOptions lenient{.coerce_scalars = true};
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^lenient_tools>(lenient);
  server.add(std::make_shared<const lenient_tools::Counter>(), lenient);
  mcp::Connection connection{server};

  CHECK(connection.handle(modern("1", "tools/call",
                                 R"("name":"add","arguments":{"a":"2","b":"3"})")) ==
        called("1", text_content("5", false), "5"));
  CHECK(connection.handle(
            modern("2", "tools/call", R"("name":"step","arguments":{"n":"4"})")) ==
        called("2", text_content("5", false), "5"));
}

namespace v07_features {

enum class Priority : std::uint8_t {
  low[[= mcp::title{"Low priority"}]],
  high[[= mcp::title{"High priority"}]],
};

struct Options {
  [[= mcp::default_on_error]] std::int32_t retries{3};
};

[[= mcp::tool{"Schedule a job"}]] inline std::string
    schedule(Priority priority, std::uint16_t count, Options options = {}) {
  return std::string{priority == Priority::high ? "high" : "low"} + ":" +
         std::to_string(count) + ":" + std::to_string(options.retries);
}

} // namespace v07_features

TEST_CASE("schemacpp 0.7 annotations and schema behavior work under mcp::") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^v07_features>();
  mcp::Connection connection{server};

  REQUIRE(server.tools().size() == 1);
  const std::string& schema = server.tools()[0].input_schema.text;
  CHECK(schema.find(R"("oneOf":[{"const":"low","title":"Low priority"},)"
                    R"({"const":"high","title":"High priority"}])") !=
        std::string::npos);
  CHECK(schema.find(R"("count":{"minimum":0,"type":"integer"})") != std::string::npos);

  // default_on_error keeps the default when a member fails to decode.
  CHECK(connection.handle(
            modern("1", "tools/call",
                   R"("name":"schedule","arguments":{"priority":"high","count":2,)"
                   R"("options":{"retries":"bad"}})")) ==
        called("1", text_content("high:2:3", false), R"("high:2:3")"));

  // Machine-width integer limits are omitted from the schema, but decoding
  // still enforces them and names the limit.
  CHECK(connection.handle(modern(
            "2", "tools/call",
            R"("name":"schedule","arguments":{"priority":"low","count":70000})")) ==
        called("2", text_content("$.count must be at most 65535", true)));
}

namespace v08_features {

struct MultiplyArgs {
  std::int32_t left;
  std::int32_t right;
};

struct FormatTimeArgs {
  std::int64_t seconds{};
  std::string zone{"UTC"};
  bool with_date{false};
};

[[= mcp::tool{"Format a timestamp"}]] inline std::string
    format_time(FormatTimeArgs args) {
  return std::to_string(args.seconds) + "@" + args.zone +
         (args.with_date ? "+date" : "");
}

} // namespace v08_features

TEST_CASE("schemacpp 0.8 tool binding and defaulted arg structs work under mcp::") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^v08_features>();
  server.add(schemacpp::make_tool<v08_features::MultiplyArgs, mcp::Context>(
      "multiply", "Multiply two integers",
      [](const mcp::Context&, const v08_features::MultiplyArgs& args) {
        return args.left * args.right;
      }));
  server.annotate("multiply", {.title = "Multiply", .read_only = true});
  REQUIRE(server.status().has_value());

  REQUIRE(server.tools().size() == 2);
  const std::string& format_schema = server.tools()[0].input_schema.text;
  CHECK(format_schema.find(R"("default":"UTC")") != std::string::npos);
  CHECK(format_schema.find(R"("default":false)") != std::string::npos);

  const schemacpp::BoundTool<mcp::Context>& multiply = server.tools()[1];
  CHECK(multiply.name == "multiply");
  CHECK(multiply.input_schema.text ==
        R"({"additionalProperties":false,"properties":{"left":{"type":"integer"},)"
        R"("right":{"type":"integer"}},"required":["left","right"],"type":"object"})");
  REQUIRE(multiply.output_schema.has_value());
  CHECK(multiply.output_schema->text == R"({"type":"integer"})");

  mcp::Connection connection{server};
  CHECK(connection.handle(modern(
            "1", "tools/call",
            R"("name":"format_time","arguments":{"seconds":42,"with_date":true})")) ==
        called("1", text_content("42@UTC+date", false), R"("42@UTC+date")"));
  CHECK(connection.handle(
            modern("2", "tools/call",
                   R"("name":"format_time","arguments":{"seconds":42,"zone":"CET",)"
                   R"("with_date":true})")) ==
        called("2", text_content("42@CET+date", false), R"("42@CET+date")"));
  CHECK(connection.handle(
            modern("3", "tools/call",
                   R"("name":"multiply","arguments":{"left":6,"right":7})")) ==
        called("3", text_content("42", false), "42"));

  // Combining a second tool with the same name fails server.status().
  server.add(schemacpp::make_tool<v08_features::MultiplyArgs, mcp::Context>(
      "multiply", "Duplicate multiply",
      [](const v08_features::MultiplyArgs&) { return 0; }));
  CHECK_FALSE(server.status().has_value());
}

namespace v011_features {

[[= mcp::tool{"Upper-case the ASCII letters of a file"}]] inline std::vector<std::byte>
    shout(std::vector<std::byte> data) {
  for (std::byte& byte : data) {
    if (byte >= std::byte{'a'} && byte <= std::byte{'z'}) {
      byte = std::byte{static_cast<unsigned char>(std::to_integer<int>(byte) - 32)};
    }
  }
  return data;
}

[[= mcp::tool{"Wrap an object in a list"}]] inline mcp::JsonArray
    wrap(mcp::JsonObject item) {
  return {.text = "[" + item.text + "]"};
}

} // namespace v011_features

TEST_CASE("schemacpp 0.11 bytes and raw JSON kinds work under mcp::") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^v011_features>();
  REQUIRE(server.tools().size() == 2);

  const schemacpp::BoundTool<mcp::Context>& shout = server.tools()[0];
  CHECK(shout.input_schema.text.find(
            R"("data":{"contentEncoding":"base64","type":"string"})") !=
        std::string::npos);
  REQUIRE(shout.output_schema.has_value());
  CHECK(shout.output_schema->text == R"({"contentEncoding":"base64","type":"string"})");

  const schemacpp::BoundTool<mcp::Context>& wrap = server.tools()[1];
  CHECK(wrap.input_schema.text.find(R"("item":{"type":"object"})") !=
        std::string::npos);
  REQUIRE(wrap.output_schema.has_value());
  CHECK(wrap.output_schema->text == R"({"type":"array"})");

  mcp::Connection connection{server};
  // "Hi" in, "HI" out, as base64 both ways.
  CHECK(connection.handle(modern("1", "tools/call",
                                 R"("name":"shout","arguments":{"data":"SGk="})")) ==
        called("1", text_content("SEk=", false), R"("SEk=")"));
  CHECK(connection.handle(modern("2", "tools/call",
                                 R"("name":"shout","arguments":{"data":"SGk"})")) ==
        called("2", text_content("$.data must be valid base64", true)));
  // The object keeps its key order and drops whitespace between tokens.
  CHECK(
      connection.handle(
          modern("3", "tools/call",
                 R"("name":"wrap","arguments":{"item":{"b": 1, "a": 2}})")) ==
      called("3", text_content(R"([{\"b\":1,\"a\":2}])", false), R"([{"b":1,"a":2}])"));
  CHECK(connection.handle(
            modern("4", "tools/call", R"("name":"wrap","arguments":{"item":[1]})")) ==
        called("4", text_content("$.item must be an object", true)));
}

namespace v012_features {

inline void trim_spaces(std::string& text) {
  while (!text.empty() && text.front() == ' ') {
    text.erase(text.begin());
  }
  while (!text.empty() && text.back() == ' ') {
    text.pop_back();
  }
}

struct Verdict {
  std::string reasoning;
  bool answer{false};
};

[[= mcp::tool{"Judge a claim"}]] inline Verdict judge(
    [[ = mcp::normalize<&trim_spaces>, = mcp::length{.min = 1} ]] std::string claim,
    [[= mcp::alias{"ctx"}]] std::string context) {
  return {.reasoning = claim + " (" + context + ")", .answer = true};
}

struct Scale {
  [[= mcp::range{.min = 0.1f}]] float factor{0.1f};
  mcp::literal<"v1"> version{};
  [[= mcp::skip]] int internal_id{42};
};

[[= mcp::tool{"Check a scale"}]] inline Scale check_scale(Scale scale) { return scale; }

struct Labels {
  [[= mcp::properties{.min = 1, .max = 2}]] std::map<std::string, std::string> tags;
  [[= mcp::extra]] std::map<std::string, std::string> extra_fields{};
};

[[= mcp::tool{"Echo labels"}]] inline std::size_t count_labels(Labels labels) {
  return labels.tags.size() + labels.extra_fields.size();
}

} // namespace v012_features

namespace v012_strict {

enum class Scope : std::uint8_t {
  all[[= mcp::title{"All documents"}]],
  recent[[= mcp::title{"Recent documents"}]],
};

struct SearchQuery {
  [[ = mcp::description{"Search text"},
     = mcp::length{.min = 1, .max = 64} ]] std::string query;
  [[= mcp::range{.min = 1, .max = 20}]] std::int32_t limit{10};
  std::optional<Scope> scope{};
};

struct Hit {
  std::string path;
  std::int32_t score{0};
};

[[= mcp::tool{"Search documents"}]] inline Hit search(SearchQuery request) {
  return {.path = request.query, .score = request.limit};
}

class StrictBox {
public:
  [[= mcp::tool{"Ping a strict toolbox"}]] Hit ping(SearchQuery request) const {
    return {.path = request.query, .score = request.limit};
  }
};

} // namespace v012_strict

namespace v012_compact {

struct Coord {
  double x{};
  double y{};
};

[[= mcp::tool{"Distance between two coordinates"}]] inline double span(Coord from,
                                                                       Coord to) {
  return (to.x - from.x) + (to.y - from.y);
}

} // namespace v012_compact

TEST_CASE(
    "schema-cpp 0.12 declaration order, output schemas and annotations work under "
    "mcp::") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^v012_features>();
  REQUIRE(server.status());
  REQUIRE(server.tools().size() == 3);

  // Input and output schemas keep declaration order (reasoning before answer),
  // and output schemas require initialized members without emitting defaults.
  const schemacpp::BoundTool<mcp::Context>& judge = server.tools()[0];
  CHECK(judge.output_kind == mcp::JsonKind::object);
  CHECK(judge.input_schema.text.find(R"("properties":{"claim":)") != std::string::npos);
  CHECK(judge.input_schema.text.find(R"("required":["claim","context"])") !=
        std::string::npos);
  REQUIRE(judge.output_schema.has_value());
  CHECK(judge.output_schema->text ==
        R"({"additionalProperties":false,)"
        R"("properties":{"reasoning":{"type":"string"},"answer":{"type":"boolean"}},)"
        R"("required":["reasoning","answer"],"type":"object"})");

  // Float bounds and defaults use shortest decimal spelling (0.1), and literal
  // and skip work under mcp::.
  const schemacpp::BoundTool<mcp::Context>& scale = server.tools()[1];
  CHECK(scale.input_schema.text.find(
            R"("default":0.1,"minimum":0.1,"type":"number")") != std::string::npos);
  CHECK(scale.input_schema.text.find(R"("const":"v1")") != std::string::npos);
  CHECK(scale.input_schema.text.find("internal_id") == std::string::npos);

  const schemacpp::BoundTool<mcp::Context>& labels = server.tools()[2];
  CHECK(labels.output_kind == mcp::JsonKind::number);
  CHECK(labels.input_schema.text.find(R"("maxProperties":2,"minProperties":1)") !=
        std::string::npos);

  // tools/list preserves the declaration-order properties of embedded schemas.
  mcp::Connection connection{server};
  const std::optional<std::string> listed =
      connection.handle(modern("0", "tools/list"));
  REQUIRE(listed.has_value());
  CHECK(
      listed->find(
          R"("properties":{"reasoning":{"type":"string"},"answer":{"type":"boolean"}})") !=
      std::string::npos);

  // normalize runs before length checks, and alias accepts the legacy key.
  CHECK(connection.handle(
            modern("1", "tools/call",
                   R"("name":"judge","arguments":{"claim":"  ok  ","ctx":"notes"})")) ==
        called("1",
               text_content(R"json({\"answer\":true,\"reasoning\":\"ok (notes)\"})json",
                            false),
               R"json({"answer":true,"reasoning":"ok (notes)"})json"));
  CHECK(connection.handle(
            modern("2", "tools/call",
                   R"("name":"judge","arguments":{"claim":"   ","ctx":"notes"})")) ==
        called("2", text_content("$.claim must have at least 1 character", true)));

  // properties and extra work together.
  CHECK(connection.handle(modern(
            "3", "tools/call",
            R"("name":"count_labels","arguments":{"tags":{"a":"1"},"other":"x"})")) ==
        called("3", text_content("2", false), "2"));
  CHECK(connection.handle(modern("4", "tools/call",
                                 R"("name":"count_labels","arguments":{"tags":{}})")) ==
        called("4", text_content("$.tags must have at least 1 property", true)));

  // EncodeOptions and JsonSpelling are re-exported under mcp::.
  const mcp::EncodeOptions opts{.json = mcp::JsonSpelling::canonical};
  const mcp::Result<mcp::Json> canonical =
      schemacpp::encode(mcp::Json{.text = R"({"b":1,"a":2})"}, opts);
  REQUIRE(canonical.has_value());
  CHECK(canonical->text == R"({"a":2,"b":1})");
}

TEST_CASE("Server::add supports SchemaMode::strict and SchemaMode::compact") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^v012_strict, mcp::SchemaMode::strict>();
  server.add<mcp::SchemaMode::strict>(std::make_shared<const v012_strict::StrictBox>());
  server.add<^^v012_compact, mcp::SchemaMode::compact>();
  REQUIRE(server.status());
  REQUIRE(server.tools().size() == 3);

  for (const std::size_t index : {std::size_t{0}, std::size_t{1}}) {
    const schemacpp::BoundTool<mcp::Context>& strict_tool = server.tools()[index];
    INFO(strict_tool.name);
    // Strict schemas require every member and fold defaults and numeric bounds
    // into descriptions.
    CHECK(strict_tool.input_schema.text.find(
              R"("required":["query","limit","scope"])") != std::string::npos);
    CHECK(strict_tool.input_schema.text.find("Must be at least 1.") !=
          std::string::npos);
    CHECK(strict_tool.input_schema.text.find("Default: 10.") != std::string::npos);
    CHECK(strict_tool.input_schema.text.find(R"("minimum")") == std::string::npos);
    CHECK(strict_tool.input_schema.text.find(R"("enum":["all","recent"])") !=
          std::string::npos);
    // Output schemas stay standard.
    REQUIRE(strict_tool.output_schema.has_value());
    CHECK(strict_tool.output_schema->text ==
          R"({"additionalProperties":false,)"
          R"("properties":{"path":{"type":"string"},"score":{"type":"integer"}},)"
          R"("required":["path","score"],"type":"object"})");
  }

  // Compact schemas share repeated types via $defs / $ref.
  const schemacpp::BoundTool<mcp::Context>& compact_tool = server.tools()[2];
  CHECK(compact_tool.input_schema.text.find(R"("$defs")") != std::string::npos);
  CHECK(compact_tool.input_schema.text.find(R"("$ref")") != std::string::npos);

  // Strict tools decode and enforce all constraints normally at run time.
  mcp::Connection connection{server};
  CHECK(
      connection.handle(modern(
          "1", "tools/call",
          R"("name":"search","arguments":{"query":"mcp","limit":5,"scope":"all"})")) ==
      called("1", text_content(R"({\"path\":\"mcp\",\"score\":5})", false),
             R"({"path":"mcp","score":5})"));
  CHECK(connection.handle(modern(
            "2", "tools/call",
            R"("name":"ping","arguments":{"query":"mcp","limit":99,"scope":null})")) ==
        called("2", text_content("$.limit must be at most 20", true)));
}

namespace validation_behavior {

std::atomic<int> pattern_only_calls{0};
std::atomic<int> checked_code_calls{0};
std::atomic<int> struct_default_calls{0};
std::atomic<int> fn_default_calls{0};
std::atomic<int> strict_search_calls{0};

inline mcp::Status uppercase(const std::string& value) {
  if (value.empty() ||
      value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos) {
    return mcp::fail("use uppercase ASCII letters");
  }
  return {};
}

[[= mcp::tool{"Handle a code with pattern metadata only"}]] inline std::string
    code_pattern_only([[= mcp::pattern{"^[A-Z]+$"}]] std::string value) {
  ++pattern_only_calls;
  return value;
}

[[= mcp::tool{"Handle a code with pattern and validator"}]] inline std::string
    code_checked([[ = mcp::pattern{"^[A-Z]+$"},
                    = mcp::check<&uppercase> ]] std::string value) {
  ++checked_code_calls;
  return value;
}

struct Filter {
  std::string query;
  [[= mcp::range{.min = 1, .max = 20}]] std::int32_t limit{10};
  std::optional<std::string> tag;
  [[= mcp::skip_null]] std::optional<std::int32_t> offset;
};

[[= mcp::tool{"Filter items"}]] inline std::string filter(Filter request) {
  return request.query + ":" + std::to_string(request.limit) + ":" +
         request.tag.value_or("-") + ":" +
         (request.offset.has_value() ? std::to_string(*request.offset) : "-");
}

struct BadDefault {
  [[= mcp::range{.min = 1}]] std::int32_t limit{0};
};

[[= mcp::tool{"Use a struct member default"}]] inline std::int32_t
    with_struct_default(BadDefault request) {
  ++struct_default_calls;
  return request.limit;
}

[[= mcp::tool{"Use a function default"}]] inline std::int32_t
    with_fn_default([[= mcp::range{.min = 1}]] const std::int32_t limit = 0) {
  ++fn_default_calls;
  return limit;
}

struct StrictQuery {
  [[= mcp::length{.min = 1, .max = 64}]] std::string query;
  [[= mcp::range{.min = 1, .max = 20}]] std::int32_t limit{10};
  [[= mcp::skip_null]] std::optional<std::string> scope;
};

[[= mcp::tool{"Search with strict schema"}]] inline std::string
    strict_search(StrictQuery request) {
  ++strict_search_calls;
  return request.query + ":" + std::to_string(request.limit) + ":" +
         request.scope.value_or("-");
}

} // namespace validation_behavior

TEST_CASE("pattern is schema metadata while check rejects invalid input before the "
          "handler runs") {
  mcp::Server server{"sample", "0.0.1"};
  server.add<^^validation_behavior::code_pattern_only>();
  server.add<^^validation_behavior::code_checked>();
  REQUIRE(server.status());
  REQUIRE(server.tools().size() == 2);

  for (const schemacpp::BoundTool<mcp::Context>& tool : server.tools()) {
    CHECK(tool.input_schema.text.find(R"("pattern":"^[A-Z]+$")") != std::string::npos);
  }

  mcp::Connection connection{server};

  validation_behavior::pattern_only_calls = 0;
  CHECK(connection.handle(
            modern("1", "tools/call",
                   R"("name":"code_pattern_only","arguments":{"value":"123"})")) ==
        called("1", text_content("123", false), R"("123")"));
  CHECK(validation_behavior::pattern_only_calls == 1);

  validation_behavior::checked_code_calls = 0;
  const std::optional<std::string> rejected = connection.handle(modern(
      "2", "tools/call", R"("name":"code_checked","arguments":{"value":"123"})"));
  REQUIRE(rejected.has_value());
  CHECK(rejected->find(R"("isError":true)") != std::string::npos);
  CHECK(rejected->find("use uppercase ASCII letters") != std::string::npos);
  CHECK(validation_behavior::checked_code_calls == 0);

  CHECK(
      connection.handle(modern(
          "3", "tools/call", R"("name":"code_checked","arguments":{"value":"ABC"})")) ==
      called("3", text_content("ABC", false), R"("ABC")"));
  CHECK(validation_behavior::checked_code_calls == 1);
}

TEST_CASE("nullable optionals, skip_null, struct initializers and validate_defaults "
          "behave distinctly") {
  SECTION("nullable values, omitted keys, skip_null, and struct initializers") {
    mcp::Server server{"sample", "0.0.1"};
    server.add<^^validation_behavior::filter>();
    REQUIRE(server.status());
    mcp::Connection connection{server};

    CHECK(connection.handle(
              modern("1", "tools/call",
                     R"("name":"filter","arguments":{"query":"books","tag":null})")) ==
          called("1", text_content("books:10:-:-", false), R"("books:10:-:-")"));
    CHECK(connection.handle(
              modern("2", "tools/call",
                     R"("name":"filter","arguments":{"query":"books","tag":null,)"
                     R"("offset":null})")) ==
          called("2", text_content("books:10:-:-", false), R"("books:10:-:-")"));
    CHECK(connection.handle(modern(
              "3", "tools/call", R"("name":"filter","arguments":{"query":"books"})")) ==
          called("3", text_content("$.tag is a required member", true)));
    CHECK(
        connection.handle(
            modern("4", "tools/call",
                   R"("name":"filter","arguments":{"query":"books","tag":"sci-fi",)"
                   R"("limit":5,"offset":2})")) ==
        called("4", text_content("books:5:sci-fi:2", false), R"("books:5:sci-fi:2")"));
  }

  SECTION("validate_defaults checks omitted struct member initializers but cannot "
          "inspect function defaults") {
    mcp::Server unchecked{"sample", "0.0.1"};
    unchecked.add<^^validation_behavior::with_struct_default>();
    REQUIRE(unchecked.status());
    mcp::Connection unchecked_conn{unchecked};

    validation_behavior::struct_default_calls = 0;
    CHECK(unchecked_conn.handle(modern(
              "1", "tools/call", R"("name":"with_struct_default","arguments":{})")) ==
          called("1", text_content("0", false), "0"));
    CHECK(validation_behavior::struct_default_calls == 1);

    std::vector<std::string> log;
    mcp::Server checked{"sample", "0.0.1"};
    checked.log([&log](const std::string_view line) { log.emplace_back(line); });
    checked.add<^^validation_behavior::with_struct_default>(
        {.validate_defaults = true});
    checked.add<^^validation_behavior::with_fn_default>({.validate_defaults = true});
    REQUIRE(checked.status());
    mcp::Connection checked_conn{checked};

    validation_behavior::struct_default_calls = 0;
    CHECK(checked_conn.handle(modern(
              "2", "tools/call", R"("name":"with_struct_default","arguments":{})")) ==
          called("2", text_content("the tool failed", true)));
    CHECK(validation_behavior::struct_default_calls == 0);
    REQUIRE(log.size() == 1);
    CHECK(log.front().find("default $.limit must be at least 1") != std::string::npos);

    CHECK(checked_conn.handle(
              modern("3", "tools/call",
                     R"("name":"with_struct_default","arguments":{"limit":3})")) ==
          called("3", text_content("3", false), "3"));
    CHECK(validation_behavior::struct_default_calls == 1);

    // Function default arguments are invisible to reflection, so omitting the
    // argument bypasses validate_defaults while passing an invalid value still fails.
    validation_behavior::fn_default_calls = 0;
    CHECK(checked_conn.handle(modern("4", "tools/call",
                                     R"("name":"with_fn_default","arguments":{})")) ==
          called("4", text_content("0", false), "0"));
    CHECK(validation_behavior::fn_default_calls == 1);

    validation_behavior::fn_default_calls = 0;
    CHECK(checked_conn.handle(
              modern("5", "tools/call",
                     R"("name":"with_fn_default","arguments":{"limit":0})")) ==
          called("5", text_content("$.limit must be at least 1", true)));
    CHECK(validation_behavior::fn_default_calls == 0);
  }
}

TEST_CASE("SchemaMode::strict with and without require_all_members handles omitted "
          "fields and range checks") {
  mcp::Server schema_only{"sample", "0.0.1"};
  schema_only.add<^^validation_behavior::strict_search, mcp::SchemaMode::strict>();
  REQUIRE(schema_only.status());

  mcp::Server both_required{"sample", "0.0.1"};
  both_required.add<^^validation_behavior::strict_search, mcp::SchemaMode::strict>(
      {.require_all_members = true});
  REQUIRE(both_required.status());

  for (const mcp::Server* const server : {&schema_only, &both_required}) {
    REQUIRE(server->tools().size() == 1);
    CHECK(server->tools().front().input_schema.text.find(
              R"("required":["query","limit","scope"])") != std::string::npos);
  }

  SECTION("without require_all_members, omitted initialized and skip_null fields fall "
          "back to defaults while supplied values are still range-checked") {
    mcp::Connection connection{schema_only};
    validation_behavior::strict_search_calls = 0;
    CHECK(connection.handle(
              modern("1", "tools/call",
                     R"("name":"strict_search","arguments":{"query":"mcp"})")) ==
          called("1", text_content("mcp:10:-", false), R"("mcp:10:-")"));
    CHECK(validation_behavior::strict_search_calls == 1);

    validation_behavior::strict_search_calls = 0;
    CHECK(connection.handle(
              modern("2", "tools/call",
                     R"("name":"strict_search","arguments":{"query":"mcp","limit":99,)"
                     R"("scope":null})")) ==
          called("2", text_content("$.limit must be at most 20", true)));
    CHECK(validation_behavior::strict_search_calls == 0);
  }

  SECTION("with require_all_members, omitted fields are rejected before the handler "
          "runs alongside range checks") {
    mcp::Connection connection{both_required};
    validation_behavior::strict_search_calls = 0;
    const std::optional<std::string> missing_two = connection.handle(modern(
        "1", "tools/call", R"("name":"strict_search","arguments":{"query":"mcp"})"));
    REQUIRE(missing_two.has_value());
    CHECK(missing_two->find(R"("isError":true)") != std::string::npos);
    CHECK(missing_two->find("$.limit is a required member") != std::string::npos);
    CHECK(missing_two->find("$.scope is a required member") != std::string::npos);
    CHECK(validation_behavior::strict_search_calls == 0);

    const std::optional<std::string> missing_scope = connection.handle(
        modern("2", "tools/call",
               R"("name":"strict_search","arguments":{"query":"mcp","limit":5})"));
    REQUIRE(missing_scope.has_value());
    CHECK(missing_scope->find(R"("isError":true)") != std::string::npos);
    CHECK(missing_scope->find("$.scope is a required member") != std::string::npos);
    CHECK(validation_behavior::strict_search_calls == 0);

    CHECK(connection.handle(
              modern("3", "tools/call",
                     R"("name":"strict_search","arguments":{"query":"mcp","limit":5,)"
                     R"("scope":null})")) ==
          called("3", text_content("mcp:5:-", false), R"("mcp:5:-")"));
    CHECK(validation_behavior::strict_search_calls == 1);

    validation_behavior::strict_search_calls = 0;
    CHECK(connection.handle(
              modern("4", "tools/call",
                     R"("name":"strict_search","arguments":{"query":"mcp","limit":99,)"
                     R"("scope":null})")) ==
          called("4", text_content("$.limit must be at most 20", true)));
    CHECK(validation_behavior::strict_search_calls == 0);
  }
}
