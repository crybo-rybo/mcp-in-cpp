#include <cstddef>
#include <mcp/content.hpp>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace mcp {

std::string base64(const std::span<const std::byte> bytes) {
  return schemacpp::encode_base64(bytes);
}

std::string base64(const std::string_view bytes) {
  return base64(std::as_bytes(std::span{bytes.data(), bytes.size()}));
}

ImageContent image(const std::span<const std::byte> bytes, std::string mime_type) {
  return {.data = base64(bytes), .mime_type = std::move(mime_type)};
}

AudioContent audio(const std::span<const std::byte> bytes, std::string mime_type) {
  return {.data = base64(bytes), .mime_type = std::move(mime_type)};
}

std::string text_of(const Content& content) {
  std::string text;
  for (const ContentBlock& block : content) {
    const auto* const said = std::get_if<TextContent>(&block);
    if (said == nullptr || said->text.empty()) {
      continue;
    }
    if (!text.empty()) {
      text += '\n';
    }
    text += said->text;
  }
  return text;
}

ResourceContents text_resource(std::string uri, std::string text,
                               std::string mime_type) {
  return {.uri = std::move(uri),
          .mime_type = std::move(mime_type),
          .text = std::move(text),
          .blob = std::nullopt};
}

ResourceContents blob_resource(std::string uri, const std::span<const std::byte> bytes,
                               std::string mime_type) {
  return {.uri = std::move(uri),
          .mime_type = std::move(mime_type),
          .text = std::nullopt,
          .blob = base64(bytes)};
}

} // namespace mcp
