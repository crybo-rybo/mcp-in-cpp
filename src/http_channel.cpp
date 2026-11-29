#include "http_channel.hpp"

#include "event_stream.hpp"
#include "jsonrpc.hpp"
#include "routing.hpp"
#include "verbatim.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <list>
#include <mcp/channel.hpp>
#include <mcp/client.hpp>
#include <mcp/context.hpp>
#include <mcp/http.hpp>
#include <mcp/http_client.hpp>
#include <memory>
#include <mutex>
#include <optional>
#include <scrydantic/scrydantic.hpp>
#include <set>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace mcp {

namespace {

using jsonrpc::join;
using scrydantic::JsonKind;
using scrydantic::JsonView;

// The most a response's body, or one event of a stream, may hold.
constexpr std::size_t most_body = std::size_t{64} << 20U;
// The most requests in flight at once, each with a thread of its own.
constexpr std::size_t most_in_flight = 256;
// How long closing waits for the server to end its session.
constexpr std::chrono::seconds ending_patience{5};
// How much of an error's body a fault's message quotes.
constexpr std::size_t most_quoted = 200;
// The least a server's `retry` makes a reconnection wait, so that a server
// that keeps ending its stream at once is not asked again without a pause.
constexpr std::chrono::milliseconds least_retry{100};

using Clock = std::chrono::steady_clock;

[[nodiscard]] ClientError fault(const Fault kind, std::string message) {
  return {
      .fault = kind, .code = 0, .message = std::move(message), .data = std::nullopt};
}

[[nodiscard]] char lower(const char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool iequals(const std::string_view a,
                           const std::string_view b) noexcept {
  return std::ranges::equal(
      a, b, [](const char x, const char y) { return lower(x) == lower(y); });
}

[[nodiscard]] bool istarts_with(const std::string_view text,
                                const std::string_view prefix) noexcept {
  return text.size() >= prefix.size() && iequals(text.substr(0, prefix.size()), prefix);
}

[[nodiscard]] std::string_view trim(std::string_view text) noexcept {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
    text.remove_prefix(1);
  }
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
    text.remove_suffix(1);
  }
  return text;
}

// Whether a header can carry the value without it ending the header early.
[[nodiscard]] bool header_safe(const std::string_view value) noexcept {
  return value.find_first_of(std::string_view{"\r\n\0", 3}) == std::string_view::npos;
}

[[nodiscard]] bool is_token(const std::string_view name) noexcept {
  constexpr std::string_view marks = "!#$%&'*+-.^_`|~";
  return !name.empty() && std::ranges::all_of(name, [marks](const char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           marks.find(c) != std::string_view::npos;
  });
}

// Whether a session id is one the protocol allows: visible ASCII only.
[[nodiscard]] bool visible(const std::string_view text) noexcept {
  return !text.empty() &&
         std::ranges::all_of(text, [](const char c) { return c >= 0x21 && c <= 0x7E; });
}

[[nodiscard]] std::optional<std::string_view>
find_header(const std::span<const HttpHeader> headers, const std::string_view name) {
  for (const HttpHeader& header : headers) {
    if (iequals(header.name, name)) {
      return trim(header.value);
    }
  }
  return std::nullopt;
}

[[nodiscard]] bool is_legacy(const std::string_view version) noexcept {
  return std::ranges::find(legacy_protocol_versions, version) !=
         std::end(legacy_protocol_versions);
}

// Whether the transport sets this header itself, so that one of the program's
// is left out.
[[nodiscard]] bool reserved(const std::string_view name, const bool bearer) noexcept {
  return iequals(name, "Content-Type") || iequals(name, "Accept") ||
         istarts_with(name, "Mcp-") || (bearer && iequals(name, "Authorization"));
}

// Whether a message is the response to the request with this id.
[[nodiscard]] bool answers(const std::string_view text, const std::string_view id) {
  if (id.empty() || !scrydantic::is_valid_json(text) ||
      verbatim::member(text, "method").has_value()) {
    return false;
  }
  const std::optional<std::string_view> found = verbatim::member(text, "id");
  return found == id;
}

// What a fault's message says of a body: the message of the JSON-RPC error it
// holds, or its text when that is short printable ASCII.
[[nodiscard]] std::string said_in(const std::string_view body) {
  if (const scrydantic::Result<JsonView> document = JsonView::parse(body);
      document && document->kind() == JsonKind::object) {
    const std::optional<JsonView> error = document->find("error");
    const std::optional<JsonView> message =
        error.has_value() ? error->find("message") : std::nullopt;
    if (message.has_value() && message->string().has_value()) {
      return join({": ", *message->string()});
    }
    return {};
  }
  const std::string_view text = trim(body);
  if (text.empty() || text.size() > most_quoted ||
      !std::ranges::all_of(text, [](const char c) { return c >= 0x20 && c <= 0x7E; })) {
    return {};
  }
  return join({": ", text});
}

// Why a request needs authorization, with the server's challenge as the
// error's data when it sent one.
[[nodiscard]] ClientError unauthorized(const std::optional<std::string>& challenge) {
  ClientError why =
      fault(Fault::unauthorized, "the server requires authorization (HTTP 401)");
  if (challenge.has_value()) {
    why.data = scrydantic::Json{.text = scrydantic::escape_json_string(*challenge)};
  }
  return why;
}

// One message in flight: what its POST carries, and what stops it.
struct Exchange {
  // The request's id as JSON text, or empty for a notification or a response.
  std::string id;
  std::string method;
  // Whether it is sent under 2026-07-28.
  bool modern{};
  // Its place among the channel's messages. A notification or a response is
  // read by the server before any message sent after it.
  std::uint64_t order{};
  bool note{};
  // Whether it carried the session's id.
  bool in_session{};
  // Whether it is the GET that listens on the session's own stream.
  bool listen{};
  // The revision it is sent under, or empty.
  std::string version;
  std::vector<HttpHeader> headers;
  std::string body;
  std::stop_source stop;
};

class HttpChannel;

// What the HTTP client hands over of one exchange's response.
class Receiver final : public HttpClientResponse {
public:
  Receiver(HttpChannel& channel, Exchange& exchange, Incoming& incoming)
      : channel_{&channel}, exchange_{&exchange}, incoming_{&incoming} {}

  void start(int status, std::span<const HttpHeader> headers) override;
  bool write(std::string_view data) override;

  // Hands one message to the client.
  void deliver(std::string_view text);

  // Reads the next connection of the same stream: a GET that resumes it.
  void reconnect();

  // Whether the connection since the last reconnect() brought an event.
  [[nodiscard]] bool progressed() const {
    return delivered_ > 0 || events_.last_id() != id_at_start_;
  }
  // The id of the last event, which a GET resumes the stream after.
  [[nodiscard]] const std::string& last_id() const { return events_.last_id(); }
  // How long to wait before reconnecting: the server's `retry`, at least
  // least_retry, or `otherwise`.
  [[nodiscard]] std::chrono::milliseconds
  delay(const std::chrono::milliseconds otherwise) const {
    const std::optional<std::chrono::milliseconds> retry = events_.retry();
    return retry.has_value() ? std::max(*retry, least_retry) : otherwise;
  }

  int status{};
  bool stream{};
  bool answered{};
  bool overflowed{};
  // How many times a GET has resumed the stream.
  std::size_t resumed{};
  // Whether resuming the stream was given up.
  bool exhausted{};
  // Whether a connection of the stream has opened it.
  bool streamed{};
  std::string body;
  std::optional<std::string> challenge;

private:
  HttpChannel* channel_;
  Exchange* exchange_;
  Incoming* incoming_;
  EventStream events_{most_body};
  std::size_t delivered_{};
  std::string id_at_start_;
};

// Ignores what it is given, for a DELETE whose answer does not matter.
class Discard final : public HttpClientResponse {
public:
  void start(int /*status*/, std::span<const HttpHeader> /*headers*/) override {}
  bool write(std::string_view /*data*/) override { return false; }
};

class HttpChannel final : public Channel {
public:
  HttpChannel(std::string url, HttpClient& http, HttpConnectOptions options,
              const Resumption resumption)
      : url_{std::move(url)}, http_{&http}, options_{std::move(options)},
        resumption_{resumption} {}

  HttpChannel(const HttpChannel&) = delete;
  HttpChannel& operator=(const HttpChannel&) = delete;

  ~HttpChannel() override { close(); }

  Reply<void> open(Incoming& incoming) override {
    incoming_ = &incoming;
    return {};
  }

  Reply<void> send(const Outgoing& message) override;
  bool abandon(std::string_view id) override;
  bool listen_again() override;
  void close() override;

  // A status has come for this exchange, so the messages after it may go.
  void heard(const Exchange& exchange) {
    {
      const std::scoped_lock lock{mutex_};
      release(exchange);
    }
    changed_.notify_all();
  }

  // The server's answer to `initialize` named the session.
  void adopt_session(const std::string_view id) {
    const std::scoped_lock lock{mutex_};
    session_ = id;
  }

  // The session is gone: the server answered 404 to a request in it.
  void lost_session();
  // The session's own stream is gone, for `why`. A later listen_again() opens
  // it again when `again` says it may.
  void lose_stream(ClientError why, bool again);

private:
  struct Running {
    std::shared_ptr<Exchange> exchange;
    std::thread thread;
  };

  // Starts the exchange on a thread of its own. The mutex is held.
  Reply<void> launch(std::shared_ptr<Exchange> exchange);
  void run(Exchange& exchange);
  // Waits until the messages before this one have gone. Returns false when
  // the exchange is stopped first.
  bool take_turn(Exchange& exchange);
  // Whether a message before this one still holds it back. The mutex is held.
  [[nodiscard]] bool held(const Exchange& exchange);
  // Lets the messages after this exchange go. The mutex is held.
  void release(const Exchange& exchange);
  // Reads the session's own stream for as long as the channel is open.
  void listen(Exchange& exchange);
  // The headers of the GET that resumes a stream after the event `last_id`,
  // all but the program's own.
  std::vector<HttpHeader> resume_headers(const Exchange& exchange,
                                         const std::string& last_id);
  // Waits `delay`, or less when `stop` comes first. Returns whether it waited
  // all of it.
  bool pause(std::chrono::milliseconds delay, std::stop_token stop);
  void settle(Exchange& exchange, Receiver& receiver, const Reply<void>& sent);
  void finished(std::list<Running>::iterator slot);
  // The headers every request has from the program, and its bearer token.
  // Fails when the token cannot be sent.
  Reply<void> add_own(std::vector<HttpHeader>& headers) const;
  void end_session(const std::string& session, const std::string& version);

  std::string url_;
  HttpClient* http_;
  HttpConnectOptions options_;
  Resumption resumption_;
  Incoming* incoming_{};

  std::mutex mutex_;
  std::condition_variable_any changed_;
  bool closing_{};
  // The session of a handshake, and the revision it agreed, once known.
  std::string session_;
  std::string legacy_version_;
  // Whether the last message that named a revision named 2026-07-28.
  bool modern_{};
  std::uint64_t next_order_{};
  // The notifications and responses whose status has not come.
  std::set<std::uint64_t> notes_;
  // The GET that opens the session's stream, until its status comes, and
  // how long the messages after it wait for that once it is sent.
  std::optional<std::uint64_t> listening_;
  Clock::time_point listen_deadline_{Clock::time_point::max()};
  // Where the session's own stream is: not asked for, listened on, lost so
  // that it may be tried again, or not offered.
  enum class Own : std::uint8_t { none, listening, lost, refused };
  Own own_{Own::none};
  std::list<Running> running_;
  std::vector<std::list<Running>::iterator> ended_;
};

void Receiver::start(const int code, const std::span<const HttpHeader> headers) {
  status = code;
  const bool success = code >= 200 && code < 300;
  const std::optional<std::string_view> type = find_header(headers, "Content-Type");
  stream = success && type.has_value() && istarts_with(*type, "text/event-stream");
  if (const std::optional<std::string_view> said =
          find_header(headers, "WWW-Authenticate")) {
    challenge = std::string{*said};
  }
  if (exchange_->method == "initialize" && success && !exchange_->modern &&
      resumed == 0) {
    // The session must be known before the answer reaches the client, which
    // sends its next message as soon as it has it.
    if (const std::optional<std::string_view> session =
            find_header(headers, "Mcp-Session-Id");
        session.has_value() && visible(*session)) {
      channel_->adopt_session(*session);
    }
  }
  streamed = streamed || stream;
  if (exchange_->listen && !stream && code < 500) {
    // The client knows before the messages held back for this GET go, such
    // as a resources/subscribe.
    if (code == 404 && streamed) {
      // The server had a stream to offer, so it is the session that is gone.
      channel_->lost_session();
    } else if (code == 401) {
      channel_->lose_stream(unauthorized(challenge), true);
    } else {
      // A server that had a stream may have one again.
      channel_->lose_stream(
          fault(Fault::transport, join({"the server offers no stream of its own: it "
                                        "answered the session's GET with HTTP ",
                                        std::to_string(code)})),
          streamed);
    }
  }
  channel_->heard(*exchange_);
}

bool Receiver::write(const std::string_view data) {
  if (answered || exchange_->stop.stop_requested()) {
    return false;
  }
  if (stream) {
    const bool read = events_.feed(data, [this](const EventStream::Event& event) {
      if (event.type == "message") {
        deliver(event.data);
      }
    });
    overflowed = !read;
    // Once the response has come, the rest of the stream is not needed.
    return read && !answered;
  }
  if (body.size() + data.size() > most_body) {
    overflowed = true;
    return false;
  }
  body += data;
  return true;
}

void Receiver::deliver(const std::string_view text) {
  if (trim(text).empty() || answered) {
    return;
  }
  ++delivered_;
  answered = answers(text, exchange_->id);
  incoming_->message(text);
}

void Receiver::reconnect() {
  status = 0;
  stream = false;
  body.clear();
  challenge.reset();
  ++resumed;
  delivered_ = 0;
  id_at_start_ = events_.last_id();
  events_.restart();
}

Reply<void> HttpChannel::send(const Outgoing& message) {
  auto exchange = std::make_shared<Exchange>();
  exchange->id = message.id;
  exchange->method = message.method;
  exchange->note = message.id.empty();
  exchange->modern =
      !message.protocol_version.empty() && !is_legacy(message.protocol_version);
  exchange->version = message.protocol_version;
  exchange->body = message.message;
  std::vector<HttpHeader>& headers = exchange->headers;
  headers.push_back({.name = "Content-Type", .value = "application/json"});
  headers.push_back({.name = "Accept", .value = "application/json, text/event-stream"});
  if (!message.protocol_version.empty()) {
    headers.push_back({.name = "MCP-Protocol-Version",
                       .value = std::string{message.protocol_version}});
  }
  if (exchange->modern && !message.method.empty()) {
    headers.push_back({.name = "Mcp-Method", .value = std::string{message.method}});
    if (!message.name.empty()) {
      headers.push_back(
          {.name = "Mcp-Name", .value = routing::header_value(message.name)});
    }
  }
  headers.insert(headers.end(), message.headers.begin(), message.headers.end());
  // Once the handshake is done, a GET opens the session's own stream, on which
  // the server sends what belongs to no request.
  const bool listens = !exchange->modern && !message.protocol_version.empty() &&
                       message.method == "notifications/initialized";

  if (listens) {
    bool sessionless = false;
    {
      const std::scoped_lock lock{mutex_};
      sessionless = session_.empty() && !closing_ && incoming_ != nullptr;
    }
    if (sessionless) {
      // Without a session there is no GET, so nothing reaches the client but
      // on the streams of its requests.
      incoming_->stream_lost(fault(Fault::transport,
                                   "the server keeps no session, so it has no "
                                   "stream of its own"));
    }
  }

  std::unique_lock lock{mutex_};
  if (closing_ || incoming_ == nullptr) {
    return std::unexpected(fault(Fault::transport, "the HTTP channel is closed"));
  }
  // A thread that has ended is joined before another starts, so that the
  // threads of a long session do not pile up.
  for (const auto ended : ended_) {
    ended->thread.join();
    running_.erase(ended);
  }
  ended_.clear();
  if (running_.size() >= most_in_flight) {
    return std::unexpected(
        fault(Fault::transport, join({"the client has ", std::to_string(most_in_flight),
                                      " HTTP requests in flight already"})));
  }
  if (!message.protocol_version.empty()) {
    modern_ = exchange->modern;
    if (!exchange->modern) {
      legacy_version_ = message.protocol_version;
    }
  }
  std::string version = exchange->version;
  if (Reply<void> launched = launch(std::move(exchange)); !launched) {
    return launched;
  }
  if (listens && !session_.empty()) {
    auto listener = std::make_shared<Exchange>();
    listener->listen = true;
    listener->version = std::move(version);
    // The messages after it wait for its status, so that what the server
    // sends on the stream is not sent before the stream is there.
    if (Reply<void> started = launch(std::move(listener)); !started) {
      lock.unlock();
      lose_stream(std::move(started).error(), true);
    } else {
      own_ = Own::listening;
    }
  }
  return {};
}

Reply<void> HttpChannel::launch(std::shared_ptr<Exchange> exchange) {
  exchange->order = next_order_++;
  if (exchange->note) {
    notes_.insert(exchange->order);
  }
  if (exchange->listen) {
    listening_ = exchange->order;
    listen_deadline_ = Clock::time_point::max();
  }
  const auto slot = running_.emplace(running_.end());
  slot->exchange = std::move(exchange);
  try {
    slot->thread = std::thread{[this, slot] {
      run(*slot->exchange);
      finished(slot);
    }};
  } catch (const std::system_error& error) {
    release(*slot->exchange);
    running_.erase(slot);
    return std::unexpected(fault(
        Fault::transport, join({"no thread can be started to send: ", error.what()})));
  }
  return {};
}

bool HttpChannel::held(const Exchange& exchange) {
  if (listening_.has_value() && Clock::now() >= listen_deadline_) {
    // The server is slow to answer the GET; the messages go on without it.
    listening_.reset();
    listen_deadline_ = Clock::time_point::max();
  }
  return (!notes_.empty() && *notes_.begin() < exchange.order) ||
         (listening_.has_value() && *listening_ < exchange.order);
}

void HttpChannel::release(const Exchange& exchange) {
  notes_.erase(exchange.order);
  if (listening_ == exchange.order) {
    listening_.reset();
    listen_deadline_ = Clock::time_point::max();
  }
}

bool HttpChannel::take_turn(Exchange& exchange) {
  const std::stop_token stop = exchange.stop.get_token();
  std::unique_lock lock{mutex_};
  // The notifications and responses sent before this message reach the
  // server first, so that `notifications/initialized` precedes the requests
  // that follow it.
  while (!stop.stop_requested() && held(exchange)) {
    if (listening_.has_value() && *listening_ < exchange.order) {
      // Looks again now and then, for the deadline set once the GET is sent.
      const Clock::time_point until =
          std::min(listen_deadline_, Clock::now() + std::chrono::milliseconds{50});
      changed_.wait_until(lock, stop, until, [&] { return !held(exchange); });
    } else {
      changed_.wait(lock, stop, [&] { return !held(exchange); });
    }
  }
  if (stop.stop_requested()) {
    return false;
  }
  if (!exchange.modern && !session_.empty()) {
    exchange.headers.push_back({.name = "Mcp-Session-Id", .value = session_});
    exchange.in_session = true;
  }
  return true;
}

void HttpChannel::run(Exchange& exchange) {
  if (!take_turn(exchange)) {
    return;
  }
  if (exchange.listen) {
    listen(exchange);
    return;
  }
  const std::stop_token stop = exchange.stop.get_token();
  if (Reply<void> own = add_own(exchange.headers); !own) {
    if (!exchange.id.empty()) {
      incoming_->failed(exchange.id, std::move(own).error());
    }
    return;
  }
  Receiver receiver{*this, exchange, *incoming_};
  Reply<void> sent = http_->send(HttpClientRequest{.method = "POST",
                                                   .url = url_,
                                                   .headers = exchange.headers,
                                                   .body = exchange.body},
                                 receiver, stop);
  // Under the handshake, a request's stream that ends before its answer,
  // after an event with an id, is resumed from there, however the connection
  // ended. Under 2026-07-28 a stream is not resumed.
  bool resumable = receiver.stream && !exchange.id.empty() && !exchange.modern;
  std::size_t failures = 0;
  while (resumable && !receiver.answered && !receiver.overflowed &&
         !receiver.last_id().empty() && !stop.stop_requested()) {
    if (failures >= resumption_.attempts) {
      receiver.exhausted = true;
      break;
    }
    if (!pause(receiver.delay(resumption_.delay), stop)) {
      return;
    }
    receiver.reconnect();
    std::vector<HttpHeader> headers = resume_headers(exchange, receiver.last_id());
    if (Reply<void> own = add_own(headers); !own) {
      // No GET can be sent, so trying again would bring nothing.
      sent = std::move(own);
      break;
    }
    sent = http_->send(
        HttpClientRequest{.method = "GET", .url = url_, .headers = headers, .body = {}},
        receiver, stop);
    if (receiver.status == 0 || receiver.status >= 500) {
      // The server could not be reached, or failed: it is tried again.
      ++failures;
    } else if (receiver.stream) {
      failures = receiver.progressed() ? 0 : failures + 1;
    } else {
      resumable = false;
    }
  }
  settle(exchange, receiver, sent);
}

void HttpChannel::listen(Exchange& exchange) {
  const std::stop_token stop = exchange.stop.get_token();
  if (!exchange.in_session) {
    heard(exchange);
    return;
  }
  Receiver receiver{*this, exchange, *incoming_};
  std::size_t failures = 0;
  for (bool first = true;; first = false) {
    std::vector<HttpHeader> headers{
        {.name = "Accept", .value = "text/event-stream"},
        {.name = "MCP-Protocol-Version", .value = exchange.version}};
    bool ended = false;
    {
      const std::scoped_lock lock{mutex_};
      ended = session_.empty();
      if (!ended) {
        headers.push_back({.name = "Mcp-Session-Id", .value = session_});
      }
      if (listening_ == exchange.order) {
        listen_deadline_ = Clock::now() + resumption_.listen_patience;
      }
    }
    if (ended) {
      heard(exchange);
      return;
    }
    changed_.notify_all();
    if (!receiver.last_id().empty()) {
      headers.push_back({.name = "Last-Event-ID", .value = receiver.last_id()});
    }
    if (Reply<void> own = add_own(headers); !own) {
      heard(exchange);
      lose_stream(std::move(own).error(), true);
      return;
    }
    if (!first) {
      receiver.reconnect();
    }
    const Reply<void> sent = http_->send(
        HttpClientRequest{.method = "GET", .url = url_, .headers = headers, .body = {}},
        receiver, stop);
    heard(exchange);
    const int status = receiver.status;
    if (stop.stop_requested()) {
      return;
    }
    if (receiver.overflowed) {
      lose_stream(
          fault(Fault::protocol, join({"an event of the session's stream is larger "
                                       "than ",
                                       std::to_string(most_body >> 20U),
                                       " MiB, or the stream does not read as one"})),
          true);
      return;
    }
    if (status == 0 || status >= 500 || (receiver.stream && !sent)) {
      // The server could not be reached, failed, or broke the connection.
      failures = receiver.progressed() ? 0 : failures + 1;
    } else if (receiver.stream) {
      // The server ended the stream, which it may do at any time, and is
      // polled again.
      failures = 0;
    } else {
      // 405, or another answer: the server offers no stream, which the
      // receiver has told the client. A 404 to the first GET says so too,
      // from a server with no GET at the endpoint; were the session gone, the
      // next POST would hear that. A 404 once the stream was open says the
      // session is gone, and a 401 that the client is not authorized.
      return;
    }
    if (failures >= resumption_.attempts) {
      lose_stream(fault(Fault::transport, join({"the session's stream ended, and ",
                                                std::to_string(resumption_.attempts),
                                                " attempts in a row to open it again "
                                                "failed"})),
                  true);
      return;
    }
    if (!pause(receiver.delay(resumption_.delay), stop)) {
      return;
    }
  }
}

std::vector<HttpHeader> HttpChannel::resume_headers(const Exchange& exchange,
                                                    const std::string& last_id) {
  std::vector<HttpHeader> headers{{.name = "Accept", .value = "text/event-stream"}};
  if (!exchange.version.empty()) {
    headers.push_back({.name = "MCP-Protocol-Version", .value = exchange.version});
  }
  {
    const std::scoped_lock lock{mutex_};
    if (exchange.in_session && !session_.empty()) {
      headers.push_back({.name = "Mcp-Session-Id", .value = session_});
    }
  }
  headers.push_back({.name = "Last-Event-ID", .value = last_id});
  return headers;
}

bool HttpChannel::pause(const std::chrono::milliseconds delay,
                        const std::stop_token stop) {
  std::unique_lock lock{mutex_};
  changed_.wait_for(lock, stop, delay, [] { return false; });
  return !stop.stop_requested();
}

void HttpChannel::lost_session() {
  {
    // There is nothing left to DELETE.
    const std::scoped_lock lock{mutex_};
    session_.clear();
  }
  incoming_->closed(
      fault(Fault::transport, "the server no longer knows the session (HTTP 404)"));
}

void HttpChannel::lose_stream(ClientError why, const bool again) {
  {
    // Before the client hears, so that a listen_again() it calls tries.
    const std::scoped_lock lock{mutex_};
    own_ = again ? Own::lost : Own::refused;
  }
  incoming_->stream_lost(std::move(why));
}

bool HttpChannel::listen_again() {
  const std::scoped_lock lock{mutex_};
  if (closing_ || incoming_ == nullptr || session_.empty()) {
    return false;
  }
  if (own_ == Own::listening) {
    return true;
  }
  if (own_ != Own::lost || running_.size() >= most_in_flight) {
    return false;
  }
  auto listener = std::make_shared<Exchange>();
  listener->listen = true;
  listener->version = legacy_version_;
  // The messages after it wait for its status, as after the handshake.
  if (!launch(std::move(listener))) {
    return false;
  }
  own_ = Own::listening;
  return true;
}

Reply<void> HttpChannel::add_own(std::vector<HttpHeader>& headers) const {
  const bool bearer = static_cast<bool>(options_.bearer);
  for (const HttpHeader& header : options_.headers) {
    if (!reserved(header.name, bearer)) {
      headers.push_back(header);
    }
  }
  if (bearer) {
    std::string token;
    try {
      token = options_.bearer();
    } catch (...) {
      return std::unexpected(
          fault(Fault::unauthorized, "the bearer token function threw"));
    }
    if (!header_safe(token)) {
      return std::unexpected(fault(Fault::protocol,
                                   "the bearer token has a line break, so it cannot be "
                                   "sent in a header"));
    }
    if (!token.empty()) {
      headers.push_back({.name = "Authorization", .value = join({"Bearer ", token})});
    }
  }
  return {};
}

void HttpChannel::settle(Exchange& exchange, Receiver& receiver,
                         const Reply<void>& sent) {
  if (exchange.stop.stop_requested()) {
    // The client gave up on it, or is closing.
    return;
  }
  const std::string& id = exchange.id;
  const int status = receiver.status;
  if (receiver.exhausted) {
    incoming_->failed(
        id, fault(Fault::transport,
                  join({"the server ended the stream before it answered, and ",
                        std::to_string(resumption_.attempts),
                        " attempts in a row to resume it brought nothing"})));
    return;
  }
  if (status == 0) {
    if (!id.empty()) {
      incoming_->failed(id, sent ? fault(Fault::transport,
                                         "the HTTP client returned without a response")
                                 : sent.error());
    }
    return;
  }
  if (status == 404 && exchange.in_session && receiver.resumed == 0) {
    lost_session();
    return;
  }
  if (status == 401) {
    if (!id.empty()) {
      incoming_->failed(id, unauthorized(receiver.challenge));
    }
    return;
  }
  const bool success = status >= 200 && status < 300;
  const bool client_error = status >= 400 && status < 500;
  // A JSON body is the response; that of an error status may be the request's
  // JSON-RPC error, such as one that names the versions a server supports.
  if (sent && !receiver.stream && !receiver.overflowed && (success || client_error) &&
      scrydantic::is_valid_json(receiver.body)) {
    receiver.deliver(receiver.body);
  }
  if (id.empty() || receiver.answered) {
    // Nothing waits for a notification or a response.
    return;
  }
  const std::string code = std::to_string(status);
  ClientError why;
  if (receiver.resumed > 0 && (success || status == 404 || status == 405)) {
    why = fault(Fault::transport,
                join({"the server ended the stream before it answered, and answered "
                      "HTTP ",
                      code, " rather than resume it"}));
  } else if (receiver.overflowed) {
    why = fault(Fault::protocol, join({"the server's response is larger than ",
                                       std::to_string(most_body >> 20U),
                                       " MiB, or does not read as an event stream"}));
  } else if (!sent) {
    why = sent.error();
  } else if (success) {
    why =
        receiver.stream
            ? fault(Fault::transport, "the server ended the stream before it answered")
            : fault(Fault::protocol,
                    join({"the server's HTTP ", code,
                          " response does not hold the request's answer"}));
  } else if (client_error) {
    why = fault(Fault::protocol, join({"HTTP ", code, said_in(receiver.body)}));
  } else {
    why = fault(Fault::transport, join({"HTTP ", code, said_in(receiver.body)}));
  }
  incoming_->failed(id, std::move(why));
}

void HttpChannel::finished(const std::list<Running>::iterator slot) {
  {
    const std::scoped_lock lock{mutex_};
    release(*slot->exchange);
    if (!closing_) {
      ended_.push_back(slot);
    }
  }
  changed_.notify_all();
}

bool HttpChannel::abandon(const std::string_view id) {
  std::shared_ptr<Exchange> found;
  bool modern = false;
  {
    const std::scoped_lock lock{mutex_};
    modern = modern_;
    for (const Running& running : running_) {
      if (running.exchange->id == id) {
        found = running.exchange;
        modern = found->modern;
        break;
      }
    }
  }
  if (found != nullptr) {
    // Closes the stream. The HTTP client may wait for the exchange to end, so
    // nothing of the channel's is held meanwhile.
    found->stop.request_stop();
  }
  // Under 2026-07-28 closing the stream is the cancellation. A handshake
  // server takes a dropped connection for one that may come back, so it is
  // told with `notifications/cancelled`.
  return modern;
}

void HttpChannel::close() {
  std::list<Running> running;
  std::string session;
  std::string version;
  {
    std::unique_lock lock{mutex_};
    if (closing_) {
      return;
    }
    closing_ = true;
    // A notification or a response that was handed over still goes, such as
    // `notifications/cancelled` for a call that just gave up; the server
    // takes one at once. Requests are not waited for.
    changed_.wait_for(lock, ending_patience, [this] { return notes_.empty(); });
    running = std::move(running_);
    ended_.clear();
    session = std::exchange(session_, {});
    version = legacy_version_;
  }
  for (Running& each : running) {
    each.exchange->stop.request_stop();
  }
  changed_.notify_all();
  for (Running& each : running) {
    if (each.thread.joinable()) {
      each.thread.join();
    }
  }
  if (!session.empty()) {
    end_session(session, version);
  }
}

void HttpChannel::end_session(const std::string& session, const std::string& version) {
  std::vector<HttpHeader> headers{{.name = "Mcp-Session-Id", .value = session}};
  if (!version.empty()) {
    headers.push_back({.name = "MCP-Protocol-Version", .value = version});
  }
  if (!add_own(headers)) {
    return;
  }
  // The server may not end sessions (405), or may be gone; either way the
  // client is done. Closing waits for it only so long.
  std::stop_source stop;
  std::mutex mutex;
  std::condition_variable ended;
  bool done = false;
  std::thread deleting;
  try {
    deleting = std::thread{[&] {
      Discard ignored;
      static_cast<void>(http_->send(
          HttpClientRequest{
              .method = "DELETE", .url = url_, .headers = headers, .body = {}},
          ignored, stop.get_token()));
      const std::scoped_lock lock{mutex};
      done = true;
      ended.notify_all();
    }};
  } catch (const std::system_error&) {
    return;
  }
  {
    std::unique_lock lock{mutex};
    ended.wait_for(lock, ending_patience, [&done] { return done; });
  }
  stop.request_stop();
  deleting.join();
}

// Whether a URL is absolute, with the scheme `http` or `https` and a host.
[[nodiscard]] bool reachable_url(const std::string_view url) {
  for (const std::string_view scheme : {"http://", "https://"}) {
    if (istarts_with(url, scheme)) {
      const std::string_view rest = url.substr(scheme.size());
      return !rest.empty() && rest.front() != '/' && header_safe(url) &&
             url.find(' ') == std::string_view::npos;
    }
  }
  return false;
}

} // namespace

std::unique_ptr<Channel> http_channel(std::string url, HttpClient& http,
                                      HttpConnectOptions options,
                                      const Resumption resumption) {
  return std::make_unique<HttpChannel>(std::move(url), http, std::move(options),
                                       resumption);
}

Reply<Client> connect(const std::string_view url, HttpClient& http,
                      ClientOptions options, HttpConnectOptions transport) {
  if (!reachable_url(url)) {
    return std::unexpected(
        fault(Fault::transport,
              join({"the URL must be absolute, with http:// or https://: ", url})));
  }
  for (const HttpHeader& header : transport.headers) {
    if (!is_token(header.name) || !header_safe(header.value)) {
      return std::unexpected(
          fault(Fault::protocol,
                join({"the header ", scrydantic::escape_json_string(header.name),
                      " cannot be sent: its name is not an HTTP token, or "
                      "its value has a line break"})));
    }
  }
  return Client::open(http_channel(std::string{url}, http, std::move(transport)),
                      std::move(options));
}

} // namespace mcp
