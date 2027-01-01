// Serves one tool to one request, binds it through <mcp/bind_tools.hpp>, and
// checks both answers.
#include <iostream>
#include <mcp/bind_tools.hpp>
#include <mcp/mcp.hpp>
#include <memory>
#include <optional>
#include <schemacpp/tools.hpp>
#include <string>
#include <utility>
#include <vector>

namespace installed {

[[= mcp::tool{"Add two integers"}]] int add(int a, int b) { return a + b; }

} // namespace installed

int main() {
  mcp::Server server{"consumer", "1.0.0"};
  server.add<^^installed>();
  mcp::Connection connection{server};
  const std::optional<std::string> response = connection.handle(
      R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"add",)"
      R"("arguments":{"a":2,"b":3},"_meta":{"io.modelcontextprotocol/protocolVersion":)"
      R"("2026-07-28","io.modelcontextprotocol/clientCapabilities":{}}}})");
  if (!response || response->find(R"("structuredContent":5)") == std::string::npos) {
    std::cerr << "unexpected response: " << response.value_or("none") << '\n';
    return 1;
  }

  {
    auto opened = mcp::connect(server);
    if (!opened) {
      std::cerr << "connect failed: " << opened.error().message << '\n';
      return 1;
    }
    auto bound = mcp::bind_tools(
        std::make_shared<mcp::Client>(std::move(*opened)),
        {.prefix = "calc__", .allowlist = std::vector<std::string>{"add"}});
    if (!bound || bound->size() != 1 || bound->front().name != "calc__add") {
      std::cerr << "bind_tools failed: "
                << (bound ? "unexpected tool batch" : bound.error().message) << '\n';
      return 1;
    }
    auto set = schemacpp::ToolSet<>::make(std::move(*bound));
    if (!set) {
      std::cerr << "ToolSet::make failed: " << set.error().message << '\n';
      return 1;
    }
    const auto invoked = set->invoke("calc__add", R"({"a":2,"b":3})");
    if (!invoked || invoked->text != "5") {
      std::cerr << "bound invoke failed: "
                << (invoked ? invoked->text : invoked.error().message) << '\n';
      return 1;
    }
  }

  std::cout << "the installed package serves and binds a tool\n";
  return 0;
}
