// EXPECT: namespace empty
// EXPECT: visible in this translation unit
#include <mcp/server.hpp>

namespace empty {}

void bad(mcp::Server& server) { server.add<^^empty>(); }
