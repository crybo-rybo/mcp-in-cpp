#include <expected>
#include <mcp/bind_tools.hpp>
#include <mcp/content.hpp>
#include <memory>
#include <optional>
#include <schemacpp/error.hpp>
#include <schemacpp/json.hpp>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace mcp {
namespace {

std::unexpected<ClientError> invalid(std::string message) {
  return std::unexpected(
      ClientError{.fault = Fault::protocol, .message = std::move(message)});
}

schemacpp::Result<schemacpp::Json> result_of(Reply<ToolResult> reply) {
  if (!reply) {
    return std::unexpected(schemacpp::Error{
        .message = std::move(reply.error().message),
        .stage = schemacpp::ErrorStage::handler,
    });
  }
  if (reply->is_error) {
    auto error = schemacpp::tool_error(detail::tool_failed(*reply).message);
    error.stage = schemacpp::ErrorStage::handler;
    return std::unexpected(std::move(error));
  }
  if (reply->structured_content) {
    return std::move(*reply->structured_content);
  }
  if (reply->content.empty()) {
    return schemacpp::Json{.text = "{}"};
  }

  // Unlike text_of(), preserve empty text blocks, including leading newlines.
  std::optional<std::string> text;
  for (auto& block : reply->content) {
    if (auto* part = std::get_if<TextContent>(&block)) {
      if (text) {
        *text += '\n';
        *text += part->text;
      } else {
        text = std::move(part->text);
      }
    }
  }
  if (!text) {
    return schemacpp::Json{.text = R"("[non-text content omitted]")"};
  }
  return schemacpp::Json{.text = schemacpp::escape_json_string(*text)};
}

} // namespace

Reply<std::vector<schemacpp::BoundTool<>>> bind_tools(std::shared_ptr<Client> client,
                                                      BindToolsOptions options) {
  if (!client) {
    return invalid("client must not be null");
  }
  std::unordered_set<std::string_view> requested;
  if (options.allowlist) {
    for (const auto& name : *options.allowlist) {
      if (name.empty() || !requested.insert(name).second) {
        return invalid("empty or duplicate name in allowlist: " + name);
      }
    }
  }

  auto tools = client->list_tools(options.call_options);
  if (!tools) {
    return std::unexpected(std::move(tools).error());
  }
  std::unordered_set<std::string_view> seen;
  std::vector<schemacpp::BoundTool<>> bound;
  bound.reserve(options.allowlist ? requested.size() : tools->size());
  for (auto& tool : *tools) {
    if (tool.name.empty() || !seen.insert(tool.name).second) {
      return invalid("empty or duplicate server tool name: " + tool.name);
    }
    if (options.allowlist && !requested.erase(tool.name)) {
      continue;
    }
    if (tool.title.empty() && tool.annotations) {
      tool.title = tool.info().title;
    }
    bound.push_back({
        .name = options.prefix + tool.name,
        .description = std::move(tool.description),
        .input_schema = std::move(tool.input_schema),
        .output_schema = std::move(tool.output_schema),
        .invoke = [client, name = tool.name,
                   call = options.call_options](const schemacpp::JsonView& arguments)
            -> schemacpp::Result<schemacpp::Json> {
          if (!arguments.is_object()) {
            return std::unexpected(schemacpp::Error{
                .message = "tool arguments must be an object",
                .model_message = "tool arguments must be an object",
                .stage = schemacpp::ErrorStage::arguments,
            });
          }
          return result_of(client->call_tool(name, arguments.source(), call));
        },
        .title =
            tool.title.empty() ? std::nullopt : std::optional{std::move(tool.title)},
    });
  }
  if (!requested.empty()) {
    return invalid("unknown tool in allowlist: " + std::string{*requested.begin()});
  }
  return bound;
}

} // namespace mcp
