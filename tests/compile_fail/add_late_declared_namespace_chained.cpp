// EXPECT: mcp::Server::add(): namespace demo has no visible function
// EXPECT: mcp::prompt; check that its annotated declarations are visible in this
// EXPECT: translation unit
#include <mcp/server.hpp>
#include <string>

namespace demo {}

mcp::Server make_server() { return mcp::Server{"demo", "1.0.0"}.add<^^demo>(); }

namespace demo {
[[= mcp::resource{.uri = "demo://note"}]] std::string note() { return "hi"; }
} // namespace demo
