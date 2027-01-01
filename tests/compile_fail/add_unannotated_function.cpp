// EXPECT: int plain(int)
// EXPECT: mcp::tool, mcp::resource or mcp::prompt
#include <mcp/server.hpp>

int plain(int value) { return value; }

void bad(mcp::Server& server) { server.add<^^plain>(); }
