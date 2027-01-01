// EXPECT: mcp::HttpEndpoint borrows the server; keep a named mcp::Server alive
#include <mcp/http.hpp>

void bad() {
  mcp::HttpEndpoint endpoint{mcp::Server{"demo", "1.0.0"}};
  (void)endpoint;
}
