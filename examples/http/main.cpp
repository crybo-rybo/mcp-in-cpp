// End-to-end Streamable HTTP example using an installed mcp-in-cpp package and
// a consumer-supplied cpp-httplib.
//
// Starts a local HTTP server, connects with mcp::HttplibClient, subscribes to a
// resource while retaining the subscription handle, updates the resource via a
// tool call, waits for the change notification, and explicitly reads the
// updated value.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <httplib.h>
#include <iostream>
#include <mcp/httplib.hpp>
#include <mcp/httplib_client.hpp>
#include <mcp/mcp.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {

constexpr std::string_view status_uri = "status://message";

class StatusBoard {
public:
  StatusBoard(const mcp::Server& server, std::string initial)
      : server_{&server}, message_{std::move(initial)} {}

  [[= mcp::resource{.uri = "status://message",
                    .description = "Current status message"}]] std::string
      message() const {
    const std::scoped_lock lock{mutex_};
    return message_;
  }

  [[= mcp::tool{"Update the status message and notify subscribers"}]] std::string
      set_status(std::string message) {
    {
      const std::scoped_lock lock{mutex_};
      message_ = message;
    }
    // Notify outside the lock; subscribed clients receive the URI and read the
    // resource again explicitly.
    server_->resource_updated(status_uri);
    return message;
  }

private:
  const mcp::Server* server_{};
  mutable std::mutex mutex_;
  std::string message_;
};

// Ensures the HTTP server stops and its thread joins before endpoint and server
// are destroyed, even on early return.
struct ServerGuard {
  httplib::Server& http;
  std::thread& thread;

  ~ServerGuard() {
    http.stop();
    if (thread.joinable()) {
      thread.join();
    }
  }
};

} // namespace

int main() {
  // Server-side lifetime order:
  //   server -> endpoint -> http -> server_thread (stopped before endpoint)
  mcp::Server server{"status-board", "1.0.0"};
  server.add(std::make_shared<StatusBoard>(server, "ready"));
  if (const mcp::Status status = server.status(); !status) {
    std::cerr << "server setup failed: " << status.error().message << '\n';
    return 1;
  }

  // HttpOptions::allowed_hosts defaults to localhost, 127.0.0.1, and [::1].
  // Pass custom HttpOptions to allow other Host or Origin values.
  mcp::HttpEndpoint endpoint{server};
  httplib::Server http;
  mcp::mount(http, "/mcp", endpoint);

  // Bind to loopback only, as the protocol advises for local servers.
  const int port = http.bind_to_any_port("127.0.0.1");
  if (port <= 0) {
    std::cerr << "failed to bind 127.0.0.1\n";
    return 1;
  }

  std::atomic<bool> listen_ok{true};
  std::thread server_thread{[&] { listen_ok = http.listen_after_bind(); }};
  const ServerGuard stop_server{http, server_thread};

  http.wait_until_ready();
  if (!http.is_running()) {
    std::cerr << "HTTP server failed to start listening\n";
    return 1;
  }

  {
    // Client-side lifetime order:
    //   adapter -> client -> subscription (destroyed in reverse order)
    mcp::HttplibClient adapter;
    const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/mcp";
    mcp::Reply<mcp::Client> client =
        mcp::connect(url, adapter, {.name = "status-client", .version = "1.0.0"});
    if (!client) {
      std::cerr << "connect failed: " << client.error().message << '\n';
      return 1;
    }

    // Synchronization state outlives the subscription handle whose callback
    // writes to it.
    std::mutex notify_mutex;
    std::condition_variable notify_cv;
    std::optional<std::string> updated_uri;

    // Retain the subscription handle; destroying it cancels the subscription.
    mcp::Reply<mcp::Subscription> watching =
        client->subscribe(status_uri, [&](const std::string_view uri) {
          {
            const std::scoped_lock lock{notify_mutex};
            updated_uri = std::string{uri};
          }
          notify_cv.notify_all();
        });
    if (!watching) {
      std::cerr << "subscribe failed: " << watching.error().message << '\n';
      return 1;
    }

    // Read after subscribing so we observe the state from this point on.
    const mcp::Reply<std::string> before = client->read<std::string>(status_uri);
    if (!before) {
      std::cerr << "initial read failed: " << before.error().message << '\n';
      return 1;
    }
    std::cout << "before: " << *before << '\n';

    const mcp::Reply<std::string> updated =
        client->call<^^StatusBoard::set_status>({.message = "online"});
    if (!updated) {
      std::cerr << "set_status failed: " << updated.error().message << '\n';
      return 1;
    }

    std::string changed_uri;
    {
      std::unique_lock lock{notify_mutex};
      const bool arrived = notify_cv.wait_for(lock, std::chrono::seconds{5},
                                              [&] { return updated_uri.has_value(); });
      if (!arrived) {
        std::cerr << "timed out waiting for resource update notification\n";
        return 1;
      }
      changed_uri = *updated_uri;
    }
    std::cout << "notified: " << changed_uri << '\n';

    // Notifications carry only the URI; read explicitly to fetch the new value.
    const mcp::Reply<std::string> after = client->read<std::string>(changed_uri);
    if (!after) {
      std::cerr << "reread failed: " << after.error().message << '\n';
      return 1;
    }
    std::cout << "after: " << *after << '\n';

    if (*before != "ready" || changed_uri != status_uri || *after != "online") {
      std::cerr << "unexpected resource values\n";
      return 1;
    }
  }

  http.stop();
  server_thread.join();
  if (!listen_ok) {
    std::cerr << "HTTP server exited with a listen error\n";
    return 1;
  }
  return 0;
}
