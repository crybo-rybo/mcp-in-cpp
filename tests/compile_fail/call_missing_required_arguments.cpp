// EXPECT: this tool requires an argument, so give them: call<^^f>({...})
#include <mcp/client.hpp>

namespace demo {

[[= mcp::tool{"Add two integers"}]] int add(int a, int b);

} // namespace demo

void bad(mcp::Client& client) {
  auto reply = client.call<^^demo::add>();
  (void)reply;
}
