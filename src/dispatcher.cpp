#include "dispatcher.hpp"

#include <cstddef>
#include <mcp/server.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <scrydantic/scrydantic.hpp>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mcp::detail {

using scrydantic::JsonKind;
using scrydantic::JsonView;

Dispatcher::Dispatcher(Connection& connection, Notify out, const std::size_t workers)
    : connection_{&connection}, out_{std::move(out)} {
  workers_.reserve(workers);
  for (std::size_t worker = 0; worker < workers; ++worker) {
    workers_.emplace_back([this] { work(); });
  }
}

void Dispatcher::submit(std::string message) {
  const scrydantic::Result<JsonView> document = JsonView::parse(message);
  const std::optional<JsonView> method =
      document && document->kind() == JsonKind::object ? document->find("method")
                                                       : std::nullopt;
  if (!method.has_value()) {
    // Not a request or a notification: a response, which needs no answer, or
    // a message the connection rejects at once.
    reply(connection_->handle(message));
    return;
  }
  const std::optional<JsonView> id = document->find("id");
  if (!id.has_value()) {
    if (method->string() == "notifications/cancelled") {
      cancel(document->find("params"));
    }
    reply(connection_->handle(message));
    return;
  }

  auto job = std::make_shared<Job>();
  // The protocol forbids cancelling `initialize`.
  if (method->string() != "initialize") {
    job->key = id->to_json().text;
  }
  job->message = std::move(message);
  // A request that reuses the id of one still open, which a client must not
  // send, takes its place, so the one it displaces could no longer be
  // cancelled: it is stopped.
  std::shared_ptr<Job> displaced;
  {
    const std::scoped_lock lock{mutex_};
    if (!job->key.empty()) {
      displaced = std::exchange(running_[job->key], job);
    }
    queue_.push_back(std::move(job));
  }
  ready_.notify_one();
  // Stopped with the lock released, as cancel() does.
  if (displaced != nullptr) {
    displaced->stop.request_stop();
  }
}

void Dispatcher::cancel_all() {
  std::vector<std::shared_ptr<Job>> jobs;
  {
    const std::scoped_lock lock{mutex_};
    jobs.reserve(running_.size() + queue_.size());
    for (const auto& [key, job] : running_) {
      jobs.push_back(job);
    }
    jobs.insert(jobs.end(), queue_.begin(), queue_.end());
  }
  // Stopped with the lock released, as cancel() does.
  for (const std::shared_ptr<Job>& job : jobs) {
    job->stop.request_stop();
  }
}

void Dispatcher::finish() {
  {
    const std::scoped_lock lock{mutex_};
    closed_ = true;
  }
  ready_.notify_all();
  workers_.clear();
  // The subscriptions still open end with the workers, so that nothing is
  // written once this returns.
  cancel_all();
}

void Dispatcher::reply(const std::optional<std::string>& response) const {
  if (response.has_value() && out_) {
    out_(*response);
  }
}

void Dispatcher::cancel(const std::optional<JsonView>& params) {
  if (!params.has_value() || params->kind() != JsonKind::object) {
    return;
  }
  const std::optional<JsonView> id = params->find("requestId");
  if (!id.has_value()) {
    return;
  }
  // A request that is not known has been answered already, or never came.
  std::shared_ptr<Job> job;
  {
    const std::scoped_lock lock{mutex_};
    if (const auto found = running_.find(id->to_json().text); found != running_.end()) {
      job = std::move(found->second);
      running_.erase(found);
    }
  }
  // Stopped with the lock released, since stopping a subscription waits for
  // an update that is being written to it.
  if (job != nullptr) {
    job->stop.request_stop();
  }
}

void Dispatcher::work() {
  for (;;) {
    std::shared_ptr<Job> job;
    {
      std::unique_lock lock{mutex_};
      ready_.wait(lock, [this] { return closed_ || !queue_.empty(); });
      if (queue_.empty()) {
        return;
      }
      job = std::move(queue_.front());
      queue_.pop_front();
    }
    const std::stop_token stop = job->stop.get_token();
    bool open = false;
    if (!stop.stop_requested()) {
      // Nothing of a cancelled call is written, its progress included.
      const Notify notify = [this, stop](const std::string_view message) {
        if (!stop.stop_requested() && out_) {
          out_(message);
        }
      };
      const std::optional<std::string> response =
          connection_->handle(job->message, notify, stop);
      if (!stop.stop_requested()) {
        reply(response);
      }
      // A request answered with nothing is a subscription, which stays open
      // until the client cancels it.
      open = !response.has_value() && !stop.stop_requested();
    }
    if (!open) {
      forget(*job);
    }
  }
}

void Dispatcher::forget(const Job& job) {
  if (job.key.empty()) {
    return;
  }
  const std::scoped_lock lock{mutex_};
  // A later request may have reused the id.
  if (const auto found = running_.find(job.key);
      found != running_.end() && found->second.get() == &job) {
    running_.erase(found);
  }
}

} // namespace mcp::detail
