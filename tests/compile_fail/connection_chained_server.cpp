// EXPECT: mcp::Connection borrows the server; keep a named mcp::Server alive
#include <mcp/server.hpp>

[[= mcp::tool{"Ping"}]] int ping() { return 1; }

void bad() {
  mcp::Connection connection{
      mcp::Server{"demo", "1.0.0"}.instructions("demo").add<^^ping>()};
  (void)connection;
}
