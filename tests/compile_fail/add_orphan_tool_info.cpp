// EXPECT: carries mcp::tool_info but not mcp::tool
#include <mcp/server.hpp>

[[= mcp::tool_info{.title = "Orphan"}]] void orphan() {}

void bad(mcp::Server& server) { server.add<^^orphan>(); }
