// EXPECT: mcp::Connection borrows the server; keep a named mcp::Server alive
#include <mcp/server.hpp>

void bad() {
  mcp::Connection connection{mcp::Server{"demo", "1.0.0"}};
  (void)connection;
}
