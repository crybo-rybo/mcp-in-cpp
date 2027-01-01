// EXPECT: mcp::Server::add(): namespace demo has no visible function
// EXPECT: mcp::prompt; check that its annotated declarations are visible in this
// EXPECT: translation unit
#include <mcp/server.hpp>
#include <string>

namespace demo {}

void configure(mcp::Server& server) { server.add<^^demo>(); }

namespace demo {
[[= mcp::resource{.uri = "demo://note"}]] std::string note() { return "hi"; }
} // namespace demo
