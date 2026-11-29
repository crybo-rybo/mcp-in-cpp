// Small pieces of text handling that more than one part of the library needs:
// ASCII case, HTTP tokens and whitespace, base64, log level names and messages
// on one line. They live here once so that the copies cannot drift apart.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <mcp/context.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mcp::text {

// The ASCII lower case of a character. Other bytes stay as they are.
[[nodiscard]] inline char lower(const char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// Whether two texts are equal when ASCII case is ignored.
[[nodiscard]] inline bool iequals(const std::string_view a,
                                  const std::string_view b) noexcept {
  return std::ranges::equal(
      a, b, [](const char x, const char y) { return lower(x) == lower(y); });
}

// Whether a text starts with a prefix when ASCII case is ignored.
[[nodiscard]] inline bool istarts_with(const std::string_view text,
                                       const std::string_view prefix) noexcept {
  return text.size() >= prefix.size() && iequals(text.substr(0, prefix.size()), prefix);
}

// A text without the spaces and tabs at its ends, as HTTP trims a header's
// value. Other whitespace, such as a line break, stays.
[[nodiscard]] inline std::string_view trim(std::string_view text) noexcept {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
    text.remove_prefix(1);
  }
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
    text.remove_suffix(1);
  }
  return text;
}

// Whether a character may be in an HTTP token (RFC 9110, `tchar`).
[[nodiscard]] inline bool is_tchar(const char c) noexcept {
  constexpr std::string_view marks = "!#$%&'*+-.^_`|~";
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
         marks.find(c) != std::string_view::npos;
}

// Whether a name is an HTTP token: not empty, and only of `tchar`.
[[nodiscard]] inline bool is_token(const std::string_view name) noexcept {
  return !name.empty() && std::ranges::all_of(name, is_tchar);
}

// The value of a base64 digit of the standard alphabet, or nothing for any
// other character, `=` among them.
[[nodiscard]] inline std::optional<std::uint32_t> base64_digit(const char c) noexcept {
  if (c >= 'A' && c <= 'Z') {
    return static_cast<std::uint32_t>(c - 'A');
  }
  if (c >= 'a' && c <= 'z') {
    return static_cast<std::uint32_t>(c - 'a' + 26);
  }
  if (c >= '0' && c <= '9') {
    return static_cast<std::uint32_t>(c - '0' + 52);
  }
  if (c == '+') {
    return 62;
  }
  if (c == '/') {
    return 63;
  }
  return std::nullopt;
}

// The bytes of base64 text up to its first `=`. What follows the `=` is not
// read, and digits that make no whole byte at the end are dropped, so any
// length is taken. Nothing when a character before the `=` is no digit.
[[nodiscard]] inline std::optional<std::string>
from_base64_until_pad(const std::string_view text) {
  std::string bytes;
  std::uint32_t buffer = 0;
  int bits = 0;
  for (const char c : text) {
    if (c == '=') {
      break;
    }
    const std::optional<std::uint32_t> digit = base64_digit(c);
    if (!digit) {
      return std::nullopt;
    }
    buffer = (buffer << 6U) | *digit;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      bytes += static_cast<char>((buffer >> static_cast<unsigned>(bits)) & 0xFFU);
    }
  }
  return bytes;
}

// The bytes of base64 text that must be digits throughout, but for any number
// of `=` at its end. Nothing when another character is in it, or when its
// last digit stands alone, which no base64 text can end with.
[[nodiscard]] inline std::optional<std::vector<std::byte>>
from_base64_whole(std::string_view text) {
  while (!text.empty() && text.back() == '=') {
    text.remove_suffix(1);
  }
  std::vector<std::byte> bytes;
  bytes.reserve(text.size() * 3 / 4);
  std::uint32_t group = 0;
  int bits = 0;
  for (const char c : text) {
    const std::optional<std::uint32_t> digit = base64_digit(c);
    if (!digit) {
      return std::nullopt;
    }
    group = (group << 6U) | *digit;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      bytes.push_back(
          static_cast<std::byte>((group >> static_cast<unsigned>(bits)) & 0xFFU));
    }
  }
  // Six bits left over cannot end base64 text.
  if (bits >= 6) {
    return std::nullopt;
  }
  return bytes;
}

// The level a log level's name in the protocol names, such as `warning`, or
// nothing for a name that is not one. Case counts.
[[nodiscard]] inline std::optional<LogLevel>
log_level_named(const std::string_view name) {
  constexpr std::array<std::string_view, 8> names{
      "debug", "info", "notice", "warning", "error", "critical", "alert", "emergency"};
  for (std::size_t level = 0; level < names.size(); ++level) {
    if (names[level] == name) {
      return static_cast<LogLevel>(level);
    }
  }
  return std::nullopt;
}

// A message on one line, as a transport that ends each message with a line
// break writes it. In valid JSON a raw line break can only be white space
// between tokens, so each one becomes a space and no value changes. Returns
// `message` itself when it has none, and otherwise its copy in `spare`.
[[nodiscard]] inline std::string_view one_line(const std::string_view message,
                                               std::string& spare) {
  if (message.find_first_of("\r\n") == std::string_view::npos) {
    return message;
  }
  spare.assign(message);
  std::ranges::replace_if(
      spare, [](const char c) { return c == '\r' || c == '\n'; }, ' ');
  return spare;
}

} // namespace mcp::text
