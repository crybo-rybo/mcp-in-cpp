/// @file
/// The annotations that make a function a resource or a prompt, and the one
/// that gives a tool a title and hints, each on a free function or on a member
/// function of a class whose shared object a server adds as a toolbox; and
/// mcp::completes, on a parameter of a resource or a prompt. A tool is marked
/// with mcp::tool, which is Scrydantic's own.
#pragma once

#include <concepts>
#include <cstdint>
#include <meta>
#include <optional>
#include <string>
#include <string_view>

namespace mcp {

/// Text that an annotation holds: a string literal, kept in static storage so
/// that the annotation is a constant.
struct static_text {
  consteval static_text(const char* text) // NOLINT(google-explicit-constructor)
      : value{std::define_static_string(std::string_view{text})} {}

  [[nodiscard]] constexpr std::string_view view() const noexcept { return value; }

  const char* value;
};

/// Marks a function as a resource, which a client reads by its URI. It may be
/// a member function of a toolbox, called on the object the server shares.
///
///     [[= mcp::resource{.uri = "weather://{city}/alerts",
///                       .description = "Storm alerts for a city",
///                       .mime_type = "application/json"}]]
///     std::vector<Alert> alerts(std::string city);
///
/// A URI with variables in braces is a template, and each variable is a
/// parameter of the same name: `{city}` matches one path segment, and
/// `{+path}` any text, slashes included. The values arrive as text and are
/// read as the parameter's type, so `{id}` may be an integer. A URI without
/// variables is one resource, listed by `resources/list`; a template is listed
/// by `resources/templates/list`.
///
/// What the function returns is what the resource holds: a `std::string` is
/// its text, a `std::vector<std::byte>` its bytes, an mcp::ResourceContents or
/// a vector of them is given as it is, and any other value is its JSON, as
/// `application/json`. A Result that fails says the resource cannot be read,
/// and its model text is the error's message. Parameters that the server
/// supplies, such as `const mcp::Context&`, mcp::Progress and
/// `std::stop_token`, may be taken as a tool takes them.
struct resource {
  /// The resource's URI, or a URI template.
  static_text uri;
  /// What the resource is, for a client and its model.
  static_text description{""};
  /// The media type of its contents. Empty means `text/plain` for text,
  /// `application/octet-stream` for bytes, and `application/json` for a value.
  static_text mime_type{""};
  /// The name a client shows. Empty means the function's own name.
  static_text name{""};
  /// A title for people. Empty means none.
  static_text title{""};
};

/// Marks a function as a prompt, a message template that a person picks. It
/// may be a member function of a toolbox, as a resource may.
///
///     [[= mcp::prompt{"Plan a trip around the weather"}]]
///     std::string plan_trip(std::string city, std::int32_t days = 3);
///
/// Its parameters are the prompt's arguments, which arrive as text and are
/// read as the parameter's type; one with a default argument is optional, and
/// a parameter's mcp::description describes it. A `std::string` result is one
/// message from the user; an mcp::ContentBlock is too, mcp::Content is one user
/// message per block, and an mcp::PromptMessage or a vector of them is given as
/// it is. A Result that fails is an invalid request, with the error's model
/// text as its message.
struct prompt {
  /// What the prompt does.
  static_text description;
  /// The prompt's name. Empty means the function's own name.
  static_text name{""};
  /// A title for people. Empty means none.
  static_text title{""};
};

/// Names what suggests values for a prompt's argument or a resource template's
/// variable as a person types it, for `completion/complete`. It goes on the
/// parameter: any of a prompt's, but of a resource's only one that its URI
/// template names.
///
///     std::vector<std::string> city_names(std::string_view typed);
///
///     [[= mcp::prompt{"Plan a trip around the weather"}]]
///     std::string plan_trip([[= mcp::completes{city_names}]] std::string city);
///
/// The provider is a function, or a member function of the toolbox, which is
/// called on the object the server shares: `mcp::completes{&Library::genres}`.
/// It takes what has been typed as a `std::string_view`, or an
/// mcp::CompletionRequest that holds the arguments chosen already too, either
/// after an optional `const mcp::Context&`. It returns a
/// `std::vector<std::string>` of suggestions, the most fitting first, or an
/// mcp::Completion for one that pages its own, or a Result of either, whose
/// failure fails the request. The server filters nothing, but sends 100 values
/// at most and says when there are more. Calls may run side by side. A generic
/// lambda, `[](const auto& request) {...}`, can be called with a
/// `std::string_view`, so it is given what has been typed; name the type of
/// its parameter.
///
/// Without a provider, a parameter of a scoped enum is suggested the
/// enumerators that begin with what has been typed, ignoring case, and any
/// other parameter nothing. Server::completes() sets a provider at run time.
template <typename Provider> struct completes {
  /// The function, or a pointer to a member function of the toolbox.
  Provider provider;
};

/// A hint of mcp::tool_info: true, false, or, by default, not given. It is set
/// from a `bool`.
struct hint {
  constexpr hint() noexcept = default;
  // NOLINTNEXTLINE(google-explicit-constructor)
  consteval hint(const std::same_as<bool> auto given) noexcept
      : state{given ? yes : no} {}

  /// The hint, or nothing when it was not given.
  [[nodiscard]] constexpr std::optional<bool> value() const noexcept {
    return state == unset ? std::nullopt : std::optional<bool>{state == yes};
  }

  static constexpr std::uint8_t unset = 0;
  static constexpr std::uint8_t no = 1;
  static constexpr std::uint8_t yes = 2;
  /// unset, no or yes. It is public because an annotation's members must be.
  std::uint8_t state{unset};
};

/// Gives a tool a title for people, and hints about what a call does that a
/// host reads to decide whether to ask the user first. It goes beside
/// mcp::tool, on a free function or on a member function of a toolbox.
///
///     [[= mcp::tool{"Delete a file"},
///       = mcp::tool_info{.title = "Delete file", .destructive = true}]]
///     mcp::Status remove(std::string path);
///
/// A hint that is not given is not sent, and a host assumes what the protocol
/// says: that the tool may change things, destructively and not idempotently,
/// and that it reaches beyond the server. Hints guide a host; they promise
/// nothing it can check. Server::annotate() sets the same for a tool bound by
/// hand.
struct tool_info {
  /// A title for people. Empty means none.
  static_text title{""};
  /// The tool changes nothing.
  hint read_only{};
  /// What the tool changes, it may destroy, rather than only add to. It
  /// matters only for a tool that is not read-only.
  hint destructive{};
  /// A second call with the same arguments changes nothing more. It matters
  /// only for a tool that is not read-only.
  hint idempotent{};
  /// The tool reaches things outside the server, as a web search does.
  hint open_world{};
};

/// A tool's title and hints at run time: what mcp::tool_info gives, what
/// Server::annotate() takes, and what a client reads from a server's list.
struct ToolInfo {
  /// A title for people, or empty for none.
  std::string title{};
  /// Each hint of mcp::tool_info, or nothing when it is not given.
  std::optional<bool> read_only{};
  std::optional<bool> destructive{};
  std::optional<bool> idempotent{};
  std::optional<bool> open_world{};

  friend bool operator==(const ToolInfo&, const ToolInfo&) = default;
};

} // namespace mcp
