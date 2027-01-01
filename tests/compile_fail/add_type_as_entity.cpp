// EXPECT: takes a namespace or a function; add a std::shared_ptr of a class
#include <mcp/server.hpp>

struct Box {
  [[= mcp::tool{"Ping"}]] int ping() const { return 1; }
};

void bad(mcp::Server& server) { server.add<^^Box>(); }
