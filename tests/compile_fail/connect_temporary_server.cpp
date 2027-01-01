// EXPECT: mcp::connect() borrows the server; keep a named mcp::Server alive
#include <mcp/client.hpp>
#include <mcp/server.hpp>

void bad() {
  auto client = mcp::connect(mcp::Server{"demo", "1.0.0"});
  (void)client;
}
