// Putting a JSON text on one line as it was written.
#include "verbatim.hpp"

#include <catch2/catch_test_macros.hpp>

using mcp::verbatim::compact;

TEST_CASE("compact text keeps strings and numbers, and loses the spaces between") {
  CHECK(compact("{ \"a b\" :\n [ 1.50 ,\t\"x\\\" y\" ] }\r\n") ==
        R"({"a b":[1.50,"x\" y"]})");
}

TEST_CASE("compact text keeps a string that does not end as it is") {
  CHECK(compact(R"([ "a b)") == R"(["a b)");
  CHECK(compact(R"([ "a \)") == R"(["a \)");
}
