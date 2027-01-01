// EXPECT: mcp::HttpEndpoint borrows the server; keep a named mcp::Server alive
#include <mcp/http.hpp>

mcp::Server make_server() { return mcp::Server{"demo", "1.0.0"}; }

void bad() {
  mcp::HttpEndpoint endpoint{make_server()};
  (void)endpoint;
}
