// tools/call: what a tool's return value, its refusal, and its failure each
// become, and which mistakes in a request are the protocol's to report.
#include "support.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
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

[[= mcp::tool{"Format a timestamp"}]] inline std::string
    format_time(std::int64_t seconds, std::string zone = "UTC",
                bool with_date = false) {
  return std::to_string(seconds) + "@" + zone + (with_date ? "+date" : "");
}

} // namespace v08_features

TEST_CASE("schemacpp 0.8 tool binding and dependentRequired schemas work under mcp::") {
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
  CHECK(format_schema.find(R"("dependentRequired":{"with_date":["zone"]})") !=
        std::string::npos);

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
        called("1", text_content(R"($.zone is required when \"with_date\" is given)",
                                 true)));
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
  // The object is kept as the client wrote it.
  CHECK(connection.handle(
            modern("3", "tools/call",
                   R"("name":"wrap","arguments":{"item":{"b": 1, "a": 2}})")) ==
        called("3", text_content(R"([{\"b\": 1, \"a\": 2}])", false),
               R"([{"b": 1, "a": 2}])"));
  CHECK(connection.handle(
            modern("4", "tools/call", R"("name":"wrap","arguments":{"item":[1]})")) ==
        called("4", text_content("$.item must be an object", true)));
}
