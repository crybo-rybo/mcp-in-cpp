// The small text helpers that more than one part of the library shares.
#include "text.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <initializer_list>
#include <mcp/context.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using mcp::LogLevel;
using mcp::text::base64_digit;
using mcp::text::from_base64_until_pad;
using mcp::text::from_base64_whole;
using mcp::text::iequals;
using mcp::text::is_tchar;
using mcp::text::is_token;
using mcp::text::istarts_with;
using mcp::text::log_level_named;
using mcp::text::lower;
using mcp::text::one_line;
using mcp::text::trim;

namespace {

// The bytes as text, or nothing when there are none.
std::optional<std::string> spelled(const std::optional<std::vector<std::byte>>& bytes) {
  if (!bytes.has_value()) {
    return std::nullopt;
  }
  std::string text;
  for (const std::byte byte : *bytes) {
    text += static_cast<char>(byte);
  }
  return text;
}

} // namespace

TEST_CASE("lower changes only the ASCII capitals") {
  CHECK(lower('A') == 'a');
  CHECK(lower('Z') == 'z');
  CHECK(lower('a') == 'a');
  CHECK(lower('@') == '@');
  CHECK(lower('[') == '[');
  CHECK(lower('5') == '5');
  CHECK(lower('\xC3') == '\xC3');
  CHECK(lower('\x80') == '\x80');
}

TEST_CASE("iequals ignores ASCII case and nothing else") {
  CHECK(iequals("", ""));
  CHECK(iequals("Content-Type", "content-TYPE"));
  CHECK(iequals("Mcp-Session-Id", "MCP-SESSION-ID"));
  CHECK_FALSE(iequals("Accept", "Accepts"));
  CHECK_FALSE(iequals("", "a"));
  // '@' and '`' are 'A' and 'a' less one, and are not one letter.
  CHECK_FALSE(iequals("@", "`"));
  CHECK_FALSE(iequals("[", "{"));
  // Bytes past ASCII are compared as they are: "Ä" is not "ä".
  CHECK(iequals("\xC3\x84", "\xC3\x84"));
  CHECK_FALSE(iequals("\xC3\x84", "\xC3\xA4"));
}

TEST_CASE("istarts_with tests a prefix with ASCII case ignored") {
  CHECK(istarts_with("Mcp-Param-Name", "mcp-"));
  CHECK(istarts_with("mcp-", "MCP-"));
  CHECK(istarts_with("", ""));
  CHECK(istarts_with("text", ""));
  CHECK_FALSE(istarts_with("", "a"));
  CHECK_FALSE(istarts_with("Mcp", "mcp-"));
  CHECK_FALSE(istarts_with("X-Mcp-", "mcp-"));
  CHECK_FALSE(istarts_with("\xC3\x84x", "\xC3\xA4"));
}

TEST_CASE("trim takes spaces and tabs from the ends only") {
  CHECK(trim("") == "");
  CHECK(trim(" \t ") == "");
  CHECK(trim("value") == "value");
  CHECK(trim(" \t a b \t") == "a b");
  // Line breaks and other whitespace stay.
  CHECK(trim(" \r\n ") == "\r\n");
  CHECK(trim("\va\f") == "\va\f");
  // A no-break space is two bytes of UTF-8, not a space.
  CHECK(trim("\xC2\xA0x\xC2\xA0") == "\xC2\xA0x\xC2\xA0");
}

TEST_CASE("a token is one or more of RFC 9110's tchar") {
  CHECK(is_token("Mcp-Param-Name"));
  CHECK(is_token("!#$%&'*+-.^_`|~"));
  CHECK(is_token("0"));
  CHECK_FALSE(is_token(""));
  CHECK_FALSE(is_token("a b"));
  CHECK_FALSE(is_token("a:b"));
  CHECK_FALSE(is_token("(x)"));
  CHECK_FALSE(is_token("caf\xC3\xA9"));
  CHECK(is_tchar('~'));
  CHECK_FALSE(is_tchar('"'));
  CHECK_FALSE(is_tchar('\0'));
}

TEST_CASE("base64_digit reads the standard alphabet and nothing else") {
  CHECK(base64_digit('A') == 0U);
  CHECK(base64_digit('Z') == 25U);
  CHECK(base64_digit('a') == 26U);
  CHECK(base64_digit('z') == 51U);
  CHECK(base64_digit('0') == 52U);
  CHECK(base64_digit('9') == 61U);
  CHECK(base64_digit('+') == 62U);
  CHECK(base64_digit('/') == 63U);
  // Padding, the URL-safe digits, and the neighbours of each range are not
  // digits.
  for (const char c :
       {'=', '-', '_', '@', '[', '`', '{', '*', ',', '.', ':', '\0', '\xC3'}) {
    INFO(static_cast<int>(c));
    CHECK(base64_digit(c) == std::nullopt);
  }
}

TEST_CASE("from_base64_until_pad reads up to the first padding") {
  CHECK(from_base64_until_pad("") == "");
  CHECK(from_base64_until_pad("YWRk") == "add");
  CHECK(from_base64_until_pad("Zm9vYmFy") == "foobar");
  CHECK(from_base64_until_pad("Zg==") == "f");
  CHECK(from_base64_until_pad("Zm8=") == "fo");
  CHECK(from_base64_until_pad("SGVsbG8sIOS4lueVjA==") ==
        "Hello, \xE4\xB8\x96\xE7\x95\x8C");
  // Padding may be left out, and a lone last digit is dropped.
  CHECK(from_base64_until_pad("Zg") == "f");
  CHECK(from_base64_until_pad("Z") == "");
  CHECK(from_base64_until_pad("Zm9vY") == "foo");
  // What follows the first `=` is not read, whatever it is.
  CHECK(from_base64_until_pad("Zg=garbage!") == "f");
  CHECK(from_base64_until_pad("=") == "");
  // Bits past the last whole byte need not be zero.
  CHECK(from_base64_until_pad("Zh==") == "f");
  // Anything but a digit before the padding is not base64.
  CHECK(from_base64_until_pad("Zm9v YmFy") == std::nullopt);
  CHECK(from_base64_until_pad("-_") == std::nullopt);
  CHECK(from_base64_until_pad("Zm9v\xC3\xA9") == std::nullopt);
}

TEST_CASE("from_base64_whole takes padding only at the end") {
  CHECK(spelled(from_base64_whole("")) == "");
  CHECK(spelled(from_base64_whole("Zm9vYmFy")) == "foobar");
  CHECK(spelled(from_base64_whole("Zg==")) == "f");
  CHECK(spelled(from_base64_whole("Zm8=")) == "fo");
  CHECK(spelled(from_base64_whole("/w==")) == "\xFF");
  // Padding may be left out, or be more than it needs.
  CHECK(spelled(from_base64_whole("Zg")) == "f");
  CHECK(spelled(from_base64_whole("Zg=====")) == "f");
  CHECK(spelled(from_base64_whole("====")) == "");
  // Bits past the last whole byte need not be zero.
  CHECK(spelled(from_base64_whole("Zh==")) == "f");
  // A lone last digit cannot end base64 text.
  CHECK(from_base64_whole("Z") == std::nullopt);
  CHECK(from_base64_whole("Z===") == std::nullopt);
  CHECK(from_base64_whole("Zm9vY") == std::nullopt);
  // Padding inside the text, or anything but a digit, is not base64.
  CHECK(from_base64_whole("Zg==Zg==") == std::nullopt);
  CHECK(from_base64_whole("Zm9v YmFy") == std::nullopt);
  CHECK(from_base64_whole("-_") == std::nullopt);
  CHECK(from_base64_whole("Zm9v\xC3\xA9") == std::nullopt);
}

TEST_CASE("a log level is named as the protocol spells it") {
  CHECK(log_level_named("debug") == LogLevel::debug);
  CHECK(log_level_named("info") == LogLevel::info);
  CHECK(log_level_named("notice") == LogLevel::notice);
  CHECK(log_level_named("warning") == LogLevel::warning);
  CHECK(log_level_named("error") == LogLevel::error);
  CHECK(log_level_named("critical") == LogLevel::critical);
  CHECK(log_level_named("alert") == LogLevel::alert);
  CHECK(log_level_named("emergency") == LogLevel::emergency);
  // Case counts, and other names are none.
  CHECK(log_level_named("Warning") == std::nullopt);
  CHECK(log_level_named("DEBUG") == std::nullopt);
  CHECK(log_level_named("warn") == std::nullopt);
  CHECK(log_level_named("debug ") == std::nullopt);
  CHECK(log_level_named("") == std::nullopt);
}

TEST_CASE("one_line puts a message on one line and changes none of its values") {
  std::string spare;
  // A message on one line already is the message itself, and not a copy.
  const std::string_view flat = R"({"a":"b\nc"})";
  CHECK(one_line(flat, spare).data() == flat.data());
  CHECK(spare.empty());
  // Each raw CR and LF becomes a space, and the escapes in a string stay.
  CHECK(one_line("{\r\n  \"a\": \"b\\nc\",\r  \"d\": [1,\n2]\n}", spare) ==
        R"({    "a": "b\nc",   "d": [1, 2] })");
}
