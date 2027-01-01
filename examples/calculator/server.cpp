#include "calculator.hpp"

std::int64_t calculator::add(std::int32_t a, std::int32_t b) {
  return std::int64_t{a} + b;
}

int main() {
  mcp::Server server{"calculator", "1.0.0"};
  server.add<^^calculator>();
  return mcp::serve_stdio(server);
}
