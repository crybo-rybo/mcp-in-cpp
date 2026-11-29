// Reading back the JSON-RPC envelopes the library writes by hand.
#include "jsonrpc.hpp"

#include <catch2/catch_test_macros.hpp>
#include <optional>

using mcp::jsonrpc::error_code;
using mcp::jsonrpc::error_message;
using mcp::jsonrpc::result_message;

TEST_CASE("an error's code is read whatever its sign") {
  // JSON-RPC lets an error carry any integer as its code.
  CHECK(error_code(error_message("1", -32601, "Method not found")) == -32601);
  CHECK(error_code(error_message("1", 0, "Zero")) == 0);
  CHECK(error_code(error_message("1", 7, "Seven")) == 7);
  CHECK(error_code(result_message("1", "{}")) == std::nullopt);
  CHECK(error_code("not JSON") == std::nullopt);
}
