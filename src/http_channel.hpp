// The client's channel over Streamable HTTP, which connect() opens a client
// with, and which the tests drive on its own.
#pragma once

#include <chrono>
#include <cstddef>
#include <mcp/channel.hpp>
#include <mcp/http_client.hpp>
#include <memory>
#include <string>

namespace mcp {

// How a channel resumes an event stream that ended before it should have.
struct Resumption {
  // How long it waits before it reconnects, when the server named no `retry`.
  std::chrono::milliseconds delay{std::chrono::seconds{1}};
  // How many attempts in a row may bring nothing before it gives up.
  std::size_t attempts{3};
  // How long the messages after the handshake wait for the server to answer
  // the GET that opens the session's stream.
  std::chrono::milliseconds listen_patience{std::chrono::seconds{2}};
};

// A channel to the endpoint at `url` through `http`, which must outlive it.
// Each message is a POST on a thread of the channel's; the URL and the
// headers are not checked here.
[[nodiscard]] std::unique_ptr<Channel> http_channel(std::string url, HttpClient& http,
                                                    HttpConnectOptions options,
                                                    Resumption resumption = {});

} // namespace mcp
