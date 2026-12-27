/// @file
/// What a call is served with: its context, the progress it reports, and how
/// it learns that it was cancelled.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <schemacpp/schemacpp.hpp>
#include <stop_token>
#include <string_view>

// A build that finds an older schema-cpp first, such as one a parent project
// fetched, fails here with the reason rather than on a missing name.
static_assert(
    SCHEMACPP_VERSION_MAJOR > 0 || SCHEMACPP_VERSION_MINOR >= 12,
    "mcp-in-cpp needs schema-cpp 0.12 or newer, but an older one was found "
    "first. Make the schema-cpp your build fetches or installs 0.12 or newer.");

namespace mcp {

// A server's source can spell everything it needs under mcp::. These are
// schema-cpp's own annotations and types, so the schema-cpp guide describes
// them.
using schemacpp::alias;
using schemacpp::camel_case;
using schemacpp::check;
using schemacpp::DecodeOptions;
using schemacpp::default_on_error;
using schemacpp::default_tag;
using schemacpp::deprecated;
using schemacpp::description;
using schemacpp::description_of;
using schemacpp::emit_null;
using schemacpp::EncodeOptions;
using schemacpp::Error;
using schemacpp::extra;
using schemacpp::fail;
using schemacpp::flatten;
using schemacpp::format;
using schemacpp::ignore_unknown;
using schemacpp::items;
using schemacpp::Json;
using schemacpp::JsonArray;
using schemacpp::JsonKind;
using schemacpp::JsonObject;
using schemacpp::JsonSpelling;
using schemacpp::kebab_case;
using schemacpp::keyword;
using schemacpp::keyword_string;
using schemacpp::length;
using schemacpp::literal;
using schemacpp::multiple_of;
using schemacpp::name;
using schemacpp::naming_rule;
using schemacpp::normalize;
using schemacpp::pascal_case;
using schemacpp::pattern;
using schemacpp::properties;
using schemacpp::range;
using schemacpp::rename_all;
using schemacpp::Result;
using schemacpp::SchemaMode;
using schemacpp::screaming_snake_case;
using schemacpp::skip;
using schemacpp::skip_null;
using schemacpp::Status;
using schemacpp::tag;
using schemacpp::tag_key;
using schemacpp::title;
using schemacpp::tool;
using schemacpp::tool_error;
using schemacpp::transparent;
using schemacpp::validator;

/// The protocol revision a Connection serves statelessly, from the metadata
/// that each request carries.
inline constexpr std::string_view modern_protocol_version = "2026-07-28";

/// The revisions a Connection serves after an `initialize` handshake, newest
/// first. A client that asks for any other is offered the first.
inline constexpr std::string_view legacy_protocol_versions[] = {
    "2025-11-25",
    "2025-06-18",
};

/// Receives one JSON-RPC notification that belongs to the request being
/// handled, as text without a line break.
using Notify = std::function<void(std::string_view message)>;

/// Receives one line about a failure on the server's side: a tool that threw,
/// or a result that its own type rejects. The text is for a developer, and is
/// never sent to the client.
using Log = std::function<void(std::string_view line)>;

/// Reports how far a tool call has come. It is valid only while that call
/// runs, and may report from several threads of it.
///
/// A tool takes one as a parameter in any position, and the server fills it in.
/// It is not an argument, so it is not in the tool's input schema. Reports
/// reach the client only when its request asked for them with a progress
/// token; otherwise report() does nothing.
class Progress {
public:
  /// A Progress that reports to no one.
  Progress() = default;

  /// Whether the client asked for progress on this call.
  [[nodiscard]] explicit operator bool() const noexcept { return state_ != nullptr; }

  /// Sends a `notifications/progress` for this call.
  ///
  /// The protocol requires each report of one call to be greater than the last,
  /// so a report that is not, or that is not a finite number, is dropped.
  /// @param progress How far the call has come.
  /// @param total What `progress` reaches when the call is done, if known.
  /// @param message A short note for a person watching, or empty for none.
  void report(double progress, std::optional<double> total = std::nullopt,
              std::string_view message = {}) const;

private:
  friend class Connection;
  struct State;
  explicit Progress(State* state) noexcept : state_{state} {}
  State* state_{};
};

namespace detail {
struct Inquiry;
} // namespace detail

/// How severe a log message is, from least to most, as syslog has it.
enum class LogLevel : std::uint8_t {
  debug,
  info,
  notice,
  warning,
  error,
  critical,
  alert,
  emergency,
};

/// Sends log messages about a call to the client.
///
/// A tool, a resource, or a prompt takes one as a parameter in any position,
/// and the server fills it in, outside the input schema. Messages reach the
/// client as `notifications/message` while the call runs, and only those as
/// severe as the client asked for: under 2026-07-28 a request asks with
/// `_meta["io.modelcontextprotocol/logLevel"]`, and without it nothing is
/// sent; in a handshake session the client sets a level with
/// `logging/setLevel`, and until it does every message is sent.
///
/// A server whose functions take a Logger declares the `logging` capability.
/// A Logger is valid only while the call it was given to runs.
class Logger {
public:
  /// A Logger that sends to no one.
  Logger() = default;

  /// Whether the client takes any message about this call.
  [[nodiscard]] explicit operator bool() const noexcept { return state_ != nullptr; }

  /// Whether the client takes messages of this level.
  [[nodiscard]] bool wants(LogLevel level) const noexcept;

  /// Sends a message of text, if the client takes its level.
  void log(LogLevel level, std::string_view message) const;

  /// Sends a message of any JSON, if the client takes its level.
  void log(LogLevel level, const schemacpp::Json& data) const;

  void debug(const std::string_view message) const { log(LogLevel::debug, message); }
  void info(const std::string_view message) const { log(LogLevel::info, message); }
  void notice(const std::string_view message) const { log(LogLevel::notice, message); }
  void warning(const std::string_view message) const {
    log(LogLevel::warning, message);
  }
  void error(const std::string_view message) const { log(LogLevel::error, message); }

private:
  friend class Connection;
  struct State;
  explicit Logger(State* state) noexcept : state_{state} {}
  State* state_{};
};

/// What the server knows about the call it is serving. It is the schemacpp
/// call context of every tool: a tool may take it as a leading
/// `const mcp::Context&` parameter, which is not part of its input schema.
struct Context {
  /// The protocol revision this call is served under.
  std::string_view protocol_version{};
  /// Reports progress on this call.
  Progress progress{};
  /// Sends log messages about this call.
  Logger logger{};
  /// Stops when the client cancels the call or goes away. A tool that runs for
  /// a while checks it, or waits on it, and returns early. What it returns
  /// then is not sent: a cancelled call gets no response.
  ///
  /// A tool may also take a `std::stop_token` parameter in any position, which
  /// the server fills in with this one, outside the input schema.
  std::stop_token stop{};
  /// What the call has asked the client, for mcp::Elicitation, mcp::Sampling,
  /// and mcp::Roots. The server's own.
  detail::Inquiry* inquiry{};
};

} // namespace mcp

/// Lets a tool take a std::stop_token parameter in any position: Context::stop.
template <> struct schemacpp::supplier<std::stop_token, mcp::Context> {
  static std::stop_token supply(const mcp::Context& context) noexcept {
    return context.stop;
  }
};

/// Lets a function take an mcp::Logger parameter in any position.
template <> struct schemacpp::supplier<mcp::Logger, mcp::Context> {
  static mcp::Logger supply(const mcp::Context& context) noexcept {
    return context.logger;
  }
};

/// Lets a tool take an mcp::Progress parameter in any position.
template <> struct schemacpp::supplier<mcp::Progress, mcp::Context> {
  static mcp::Progress supply(const mcp::Context& context) noexcept {
    return context.progress;
  }
};
