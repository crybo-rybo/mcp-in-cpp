// EXPECT: mcp::connect() borrows the server; keep a named mcp::Server alive
#include <mcp/client.hpp>
#include <mcp/server.hpp>

mcp::Server make_server() { return mcp::Server{"demo", "1.0.0"}; }

void bad() {
  auto client = mcp::connect(make_server());
  (void)client;
}
