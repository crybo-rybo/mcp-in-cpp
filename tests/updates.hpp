// What the handlers of a client's subscription receive, kept for a test to
// wait on.
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mcp/client.hpp>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace updates {

using namespace std::chrono_literals;

// How long a test waits for anything that should happen at once.
inline constexpr auto patience = 10s;

class Inbox {
public:
  Inbox() = default;
  Inbox(const Inbox&) = delete;
  Inbox& operator=(const Inbox&) = delete;

  // A handler of updates that keeps each URI.
  [[nodiscard]] mcp::ResourceUpdated updated() {
    return [this](const std::string_view uri) {
      {
        const std::scoped_lock lock{mutex_};
        uris_.emplace_back(uri);
      }
      changed_.notify_all();
    };
  }

  // A handler of the end that keeps why.
  [[nodiscard]] mcp::SubscriptionEnded ended() {
    return [this](const mcp::ClientError& why) {
      {
        const std::scoped_lock lock{mutex_};
        ends_.push_back(why);
      }
      changed_.notify_all();
    };
  }

  // Waits until `count` updates have come, and returns those that have.
  [[nodiscard]] std::vector<std::string> await(const std::size_t count) const {
    std::unique_lock lock{mutex_};
    changed_.wait_for(lock, patience, [&] { return uris_.size() >= count; });
    return uris_;
  }

  // Waits until the end has come, and returns why, or nothing.
  [[nodiscard]] std::optional<mcp::ClientError> await_end() const {
    std::unique_lock lock{mutex_};
    changed_.wait_for(lock, patience, [&] { return !ends_.empty(); });
    if (ends_.empty()) {
      return std::nullopt;
    }
    return ends_.front();
  }

  [[nodiscard]] std::vector<std::string> uris() const {
    const std::scoped_lock lock{mutex_};
    return uris_;
  }

  [[nodiscard]] std::size_t ends() const {
    const std::scoped_lock lock{mutex_};
    return ends_.size();
  }

private:
  mutable std::mutex mutex_;
  mutable std::condition_variable changed_;
  std::vector<std::string> uris_;
  std::vector<mcp::ClientError> ends_;
};

} // namespace updates
