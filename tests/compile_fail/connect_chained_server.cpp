// EXPECT: mcp::connect() borrows the server; keep a named mcp::Server alive
#include <mcp/client.hpp>
#include <mcp/server.hpp>

[[= mcp::tool{"Ping"}]] int ping() { return 1; }

void bad() {
  auto client =
      mcp::connect(mcp::Server{"demo", "1.0.0"}.add<^^ping>().instructions("demo"));
  (void)client;
}
