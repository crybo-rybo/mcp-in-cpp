#include "calculator.hpp"

#include <iostream>
#include <mcp/client.hpp>
#include <string>

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "Pass the calculator executable path.\n";
    return 2;
  }

  auto client =
      mcp::launch({.command = argv[1]}, {.name = "check", .version = "1.0.0"});
  if (!client) {
    std::cerr << "Cannot open calculator: " << client.error().message << '\n';
    return 1;
  }

  auto tools = client->list_tools();
  if (!tools) {
    std::cerr << "Cannot list tools: " << tools.error().message << '\n';
    return 1;
  }

  // This executable sees only the declaration of calculator::add.
  auto sum = client->call<^^calculator::add>({.a = 2, .b = 3});
  if (!sum) {
    std::cerr << "Typed call failed: " << sum.error().message << '\n';
    return 1;
  }
  std::cout << "2 + 3 = " << *sum << '\n';
  if (*sum != 5) {
    return 1;
  }

  // A raw call distinguishes a failed request from a tool's own error.
  auto invalid = client->call_tool("add", R"({"a":2})");
  if (!invalid) {
    std::cerr << "Request failed: " << invalid.error().message << '\n';
    return 1;
  }
  const std::string text = invalid->text();
  if (!invalid->is_error ||
      text.find("$.b is a required member") == std::string::npos) {
    std::cerr << "Expected a missing argument error, got: " << text << '\n';
    return 1;
  }
  std::cout << "Omitting b gives " << text << '\n';

  // An unknown tool fails the request itself instead of setting is_error.
  auto unknown = client->call_tool("subtract", "{}");
  if (unknown || unknown.error().fault != mcp::Fault::rejected) {
    std::cerr << "Expected Fault::rejected for an unknown tool.\n";
    return 1;
  }
  return 0;
}
