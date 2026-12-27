// The protocol's own messages, as the plain structs schemacpp encodes. Each is
// named as the MCP schema names it. They are written, never read: a message is
// read through a JsonView, because its envelope decides what the rest must be.
#pragma once

#include <cstdint>
#include <map>
#include <mcp/ask.hpp>
#include <mcp/binding.hpp>
#include <mcp/content.hpp>
#include <mcp/context.hpp>
#include <optional>
#include <schemacpp/schemacpp.hpp>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mcp::wire {

using schemacpp::camel_case;
using schemacpp::flatten;
using schemacpp::Json;
using schemacpp::literal;
using schemacpp::name;
using schemacpp::rename_all;
using schemacpp::skip_null;

// JSON-RPC's own error codes, and the ones MCP 2026-07-28 allocates.
inline constexpr int parse_error = -32700;
inline constexpr int invalid_request = -32600;
inline constexpr int method_not_found = -32601;
inline constexpr int invalid_params = -32602;
inline constexpr int internal_error = -32603;
inline constexpr int unsupported_protocol_version = -32022;
inline constexpr int missing_capability = -32021;
// The code of a resource that is not there, before 2026-07-28.
inline constexpr int resource_not_found = -32002;

struct Implementation {
  std::string_view name;
  std::string_view version;
};

struct ResultMeta {
  [[= name{"io.modelcontextprotocol/serverInfo"}]] Implementation server_info;
};

// Adds the 2026-07-28 envelope (`_meta` and `resultType`) to any result body.
template <typename Body> struct[[= rename_all{camel_case}]] Complete {
  [[= flatten]] Body body;
  literal<"complete"> result_type{};
  [[= name{"_meta"}]] ResultMeta meta;
};

// Adds the 2026-07-28 caching hints (`ttlMs` and `cacheScope`) to a result body.
template <typename Body> struct[[= rename_all{camel_case}]] Cacheable {
  [[= flatten]] Body body;
  std::int64_t ttl_ms{};
  literal<"public"> cache_scope{};
};

// The hints of a tool; one not given is left out, and a client assumes the
// protocol's default.
struct[[ = rename_all{camel_case}, = skip_null ]] ToolAnnotations {
  std::optional<bool> read_only_hint;
  std::optional<bool> destructive_hint;
  std::optional<bool> idempotent_hint;
  std::optional<bool> open_world_hint;
};

struct[[ = rename_all{camel_case}, = skip_null ]] Tool {
  std::string_view name;
  std::optional<std::string_view> title;
  std::string_view description;
  const Json& input_schema;
  std::optional<Json> output_schema;
  std::optional<ToolAnnotations> annotations;
};

struct ToolsCapability {};
struct[[= skip_null]] ResourcesCapability {
  std::optional<bool> subscribe;
};
struct PromptsCapability {};
struct CompletionsCapability {};
struct LoggingCapability {};

struct[[= skip_null]] ServerCapabilities {
  std::optional<CompletionsCapability> completions;
  std::optional<LoggingCapability> logging;
  std::optional<PromptsCapability> prompts;
  std::optional<ResourcesCapability> resources;
  std::optional<ToolsCapability> tools;
};

// One entry of resources/list, or of resources/templates/list, where `uri` is
// written `uriTemplate`.
struct[[ = rename_all{camel_case}, = skip_null ]] Resource {
  std::optional<std::string_view> uri;
  std::optional<std::string_view> uri_template;
  std::string_view name;
  std::optional<std::string_view> title;
  std::optional<std::string_view> description;
  std::optional<std::string_view> mime_type;
};

struct[[= skip_null]] PromptArgument {
  std::string_view name;
  std::optional<std::string_view> description;
  bool required{};
};

struct[[= skip_null]] Prompt {
  std::string_view name;
  std::optional<std::string_view> title;
  std::optional<std::string_view> description;
  std::vector<PromptArgument> arguments;
};

// The result bodies of lists, resources/read, prompts/get, completion/complete,
// server/discover, and tools/call. Under 2026-07-28 they are wrapped in
// Complete<> (and Cacheable<> where cached); in a handshake session they are
// written directly.
struct ToolList {
  const Json& tools;
};

struct ResourceList {
  const Json& resources;
};

struct[[= rename_all{camel_case}]] ResourceTemplateList {
  const Json& resource_templates;
};

struct PromptList {
  const Json& prompts;
};

struct ReadResourceResult {
  std::span<const mcp::ResourceContents> contents;
};

struct[[= skip_null]] GetPromptResult {
  std::optional<std::string_view> description;
  std::span<const mcp::PromptMessage> messages;
};

struct[[ = rename_all{camel_case}, = skip_null ]] Completion {
  std::vector<std::string> values;
  std::optional<std::int64_t> total;
  bool has_more{};
};

struct CompleteResult {
  Completion completion;
};

struct ResourceNotFoundData {
  std::string_view uri;
};

// The result body of `server/discover`.
struct[[ = rename_all{camel_case}, = skip_null ]] DiscoverResult {
  std::span<const std::string_view> supported_versions;
  ServerCapabilities capabilities;
  std::optional<std::string_view> instructions;
};

// The result of `initialize`, for the revisions that have a handshake.
struct[[ = rename_all{camel_case}, = skip_null ]] InitializeResult {
  std::string_view protocol_version;
  ServerCapabilities capabilities;
  Implementation server_info;
  std::optional<std::string_view> instructions;
};

// The result body of `tools/call`.
struct[[ = rename_all{camel_case}, = skip_null ]] CallToolResult {
  // The content blocks, as JSON text: the server's own text block, or what a
  // tool that returns mcp::Content wrote.
  Json content{.text = "[]"};
  std::optional<Json> structured_content;
  bool is_error{};
};

struct[[ = rename_all{camel_case}, = skip_null ]] ProgressParams {
  Json progress_token;
  double progress{};
  std::optional<double> total;
  std::optional<std::string_view> message;
};

// The parameters of `notifications/message`.
struct LogParams {
  const Json& data;
  mcp::LogLevel level{};
};

struct UnsupportedVersionData {
  std::span<const std::string_view> supported;
  std::string_view requested;
};

struct SubscriptionMeta {
  [[= name{"io.modelcontextprotocol/subscriptionId"}]] Json subscription_id;
};

// The notification types of a subscriptions/listen stream: those the client
// asks for, and those the server agrees to. This library's server lists do not
// change while it is served, so it agrees to no `listChanged` type, only to
// the updates of its resources, and its client asks for no other.
struct[[ = rename_all{camel_case}, = skip_null ]] SubscriptionFilter {
  std::optional<std::vector<std::string>> resource_subscriptions;
};

// The parameters of `notifications/subscriptions/acknowledged`.
struct SubscriptionAcknowledged {
  [[= name{"_meta"}]] SubscriptionMeta meta;
  SubscriptionFilter notifications;
};

// The parameters of `notifications/resources/updated` on a
// subscriptions/listen stream.
struct ResourceUpdated {
  [[= name{"_meta"}]] SubscriptionMeta meta;
  std::string_view uri;
};

// What a client sends.

// The capabilities a client declares: one for each handler it has, in the
// same shape in every revision.
struct FormCapability {};
struct[[= skip_null]] ElicitationCapability {
  std::optional<FormCapability> form;
};
struct RootsCapability {};
struct SamplingCapability {};

struct[[= skip_null]] ClientCapabilities {
  std::optional<ElicitationCapability> elicitation;
  std::optional<RootsCapability> roots;
  std::optional<SamplingCapability> sampling;
};

// The `_meta` of a client's request. Under 2026-07-28 it carries the protocol
// fields on every request; under a handshake revision, only a progress token.
struct[[= skip_null]] RequestMeta {
  [[= name{
      "io.modelcontextprotocol/clientCapabilities"}]] std::optional<ClientCapabilities>
      client_capabilities;
  [[= name{"io.modelcontextprotocol/clientInfo"}]] std::optional<Implementation>
      client_info;
  [[= name{"io.modelcontextprotocol/logLevel"}]] std::optional<mcp::LogLevel> log_level;
  [[= name{"io.modelcontextprotocol/protocolVersion"}]] std::optional<std::string>
      protocol_version;
  [[= name{"progressToken"}]] std::optional<std::uint64_t> progress_token;
};

// The params of a request that has nothing but its `_meta`, such as
// `server/discover` and `ping`.
struct[[= skip_null]] RequestParams {
  [[= name{"_meta"}]] std::optional<RequestMeta> meta;
};

// The params of a list, such as `tools/list`.
struct[[= skip_null]] ListParams {
  [[= name{"_meta"}]] std::optional<RequestMeta> meta;
  std::optional<std::string> cursor;
};

// The params of tools/call. Under 2026-07-28 a call sent again after
// `input_required` carries the answers, and the server's `requestState` as the
// JSON text the server wrote.
struct[[ = rename_all{camel_case}, = skip_null ]] CallToolParams {
  [[= name{"_meta"}]] std::optional<RequestMeta> meta;
  Json arguments;
  std::optional<Json> input_responses;
  std::string name;
  std::optional<Json> request_state;
};

// The params of resources/read, which under 2026-07-28 may be sent again after
// `input_required`, as tools/call is.
struct[[ = rename_all{camel_case}, = skip_null ]] ReadResourceParams {
  [[= name{"_meta"}]] std::optional<RequestMeta> meta;
  std::optional<Json> input_responses;
  std::optional<Json> request_state;
  std::string uri;
};

// The params of prompts/get: the arguments are strings by name, and left out
// when there are none.
struct[[ = rename_all{camel_case}, = skip_null ]] GetPromptParams {
  [[= name{"_meta"}]] std::optional<RequestMeta> meta;
  std::optional<std::map<std::string, std::string>> arguments;
  std::optional<Json> input_responses;
  std::string name;
  std::optional<Json> request_state;
};

// What completion/complete completes: a prompt's argument by the prompt's
// name, or a variable of a resource template by the template.
struct[[= skip_null]] CompletionReference {
  std::optional<std::string> name;
  std::string type;
  std::optional<std::string> uri;
};

struct CompletionArgument {
  std::string name;
  std::string value;
};

struct CompletionContext {
  std::map<std::string, std::string> arguments;
};

struct[[= skip_null]] CompleteParams {
  [[= name{"_meta"}]] std::optional<RequestMeta> meta;
  CompletionArgument argument;
  std::optional<CompletionContext> context;
  CompletionReference ref;
};

// The params of subscriptions/listen: the notification types the client asks
// for on the stream.
struct[[= skip_null]] ListenParams {
  [[= name{"_meta"}]] std::optional<RequestMeta> meta;
  SubscriptionFilter notifications;
};

// The params of resources/subscribe and resources/unsubscribe, before
// 2026-07-28.
struct[[= skip_null]] SubscribeParams {
  [[= name{"_meta"}]] std::optional<RequestMeta> meta;
  std::string uri;
};

// The params of logging/setLevel, before 2026-07-28.
struct[[= skip_null]] SetLevelParams {
  [[= name{"_meta"}]] std::optional<RequestMeta> meta;
  mcp::LogLevel level{};
};

struct[[ = rename_all{camel_case}, = skip_null ]] InitializeParams {
  [[= name{"_meta"}]] std::optional<RequestMeta> meta;
  ClientCapabilities capabilities;
  Implementation client_info;
  std::string protocol_version;
};

// What a client answers to elicitation/create.
struct[[= skip_null]] ElicitResult {
  mcp::Action action{};
  std::optional<Json> content;
};

// What a client answers to sampling/createMessage. `content` is one block, or
// since 2025-11-25 a list of them.
struct[[ = rename_all{camel_case}, = skip_null ]] CreateMessageResult {
  Json content;
  std::string model;
  mcp::Role role{};
  std::optional<std::string> stop_reason;
};

// What a client answers to roots/list.
struct ListRootsResult {
  std::vector<mcp::Root> roots;
};

struct[[= rename_all{camel_case}]] CancelledParams {
  std::string reason;
  std::uint64_t request_id{};
};

} // namespace mcp::wire
