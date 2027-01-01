/// @file
/// Bind a connected client's tools for a schema-cpp consumer.
#pragma once

#include <mcp/client.hpp>
#include <memory>
#include <optional>
#include <schemacpp/bound_tool.hpp>
#include <string>
#include <vector>

namespace mcp {

struct BindToolsOptions {
  /// Prepended to exposed names only. Dispatch uses the original name.
  std::string prefix{};
  /// Original server names. Omit to bind all, pass an empty vector to bind none.
  std::optional<std::vector<std::string>> allowlist{};
  /// Forwarded to list_tools() and each call_tool().
  CallOptions call_options{};
};

/// Discover once and bind in server order. A null client, empty or duplicate
/// names, or an unknown selection fail with Fault::protocol. Discovery errors
/// propagate unchanged. Each handler retains the client and calls it
/// synchronously, adding no retries. Borrowed resources (such as a loopback
/// server) and callback captures must still outlive their uses.
///
/// Return structured content when present, otherwise newline-separated text
/// as a JSON string, {} for no blocks, or a fixed notice for non-text blocks
/// alone. Only a tool's own error text is meant for the model. Client errors
/// leave Error::model_message empty.
[[nodiscard]] Reply<std::vector<schemacpp::BoundTool<>>>
bind_tools(std::shared_ptr<Client> client, BindToolsOptions options = {});

} // namespace mcp
