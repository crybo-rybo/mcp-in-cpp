// Puts a JSON text on one line as it was written, for what the client sends
// as its caller or a server wrote it. JsonView::source() gives a value's own
// text and scrydantic::encode_verbatim() splices a Json byte for byte, white
// space and all, while a message on stdio is a single line.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace mcp::verbatim {

// The text without the white space between its tokens, so that it fits on one
// line. Strings and numbers keep their spelling.
[[nodiscard]] inline std::string compact(const std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (std::size_t at = 0; at < text.size(); ++at) {
    const char c = text[at];
    if (c == '"') {
      // The string, escapes and all, up to its closing quote.
      const std::size_t start = at;
      for (++at; at < text.size() && text[at] != '"'; ++at) {
        if (text[at] == '\\') {
          ++at;
        }
      }
      out += text.substr(start, at + 1 - start);
    } else if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
      out += c;
    }
  }
  return out;
}

} // namespace mcp::verbatim
