#pragma once

#include <cstdint>
#include <mcp/mcp.hpp>

namespace calculator {

[[= mcp::tool{"Add two integers"}]] std::int64_t add(std::int32_t a, std::int32_t b);

} // namespace calculator
