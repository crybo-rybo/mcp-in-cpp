// EXPECT: mcp::Connection borrows the server; keep a named mcp::Server alive
#include <mcp/server.hpp>

mcp::Server make_server() { return mcp::Server{"demo", "1.0.0"}; }

void bad() {
  mcp::Connection connection{make_server()};
  (void)connection;
}
