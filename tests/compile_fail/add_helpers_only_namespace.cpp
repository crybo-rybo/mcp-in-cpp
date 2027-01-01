// EXPECT: namespace helpers
// EXPECT: visible in this translation unit
#include <mcp/server.hpp>

namespace helpers {
int helper() { return 1; }
} // namespace helpers

void bad(mcp::Server& server) { server.add<^^helpers>(); }
