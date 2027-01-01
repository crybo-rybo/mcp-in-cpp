/// @file
/// An MCP server whose tools, resources and prompts are annotated C++
/// functions.
///
/// Server holds what a server offers. Connection speaks the protocol for one
/// client: it takes one JSON-RPC message and returns the response, with no
/// transport of its own. serve_stdio() in <mcp/stdio.hpp> runs one over the
/// standard streams, and HttpEndpoint in <mcp/http.hpp> over HTTP.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <expected>
#include <initializer_list>
#include <mcp/ask.hpp>
#include <mcp/binding.hpp>
#include <mcp/content.hpp>
#include <mcp/context.hpp>
#include <memory>
#include <meta>
#include <mutex>
#include <optional>
#include <schemacpp/schemacpp.hpp>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mcp {

namespace wire {
struct ResultMeta;
struct ServerCapabilities;
} // namespace wire

class Connection;

namespace detail {
// The connections that serve a server, which it tells of updated resources.
struct Registry;
} // namespace detail

namespace detail {

// Whether a function's return type is mcp::Content, or a Result of it.
consteval bool returns_content(const std::meta::info function) {
  const std::meta::info type =
      std::meta::dealias(std::meta::remove_cvref(std::meta::return_type_of(function)));
  const std::meta::info content = std::meta::dealias(^^Content);
  if (type == content) {
    return true;
  }
  if (std::meta::has_template_arguments(type) &&
      std::meta::template_of(type) == ^^std::expected) {
    return std::meta::dealias(std::meta::template_arguments_of(type)[0]) == content;
  }
  return false;
}

// Whether a function carries mcp::tool, by its annotations alone.
consteval bool is_tool(const std::meta::info function) {
  return std::ranges::any_of(std::meta::annotations_of(function),
                             [](const std::meta::info note) {
                               const std::meta::info type = std::meta::type_of(note);
                               return std::meta::has_template_arguments(type) &&
                                      std::meta::template_of(type) == ^^schemacpp::tool;
                             });
}

// The functions of `entity` that carry `annotation`: those of a namespace or a
// toolbox class, in declaration order, or the one function, if it carries it.
// `annotation` may be the mcp::tool template.
consteval std::vector<std::meta::info> carrying(const std::meta::info entity,
                                                const std::meta::info annotation) {
  const std::meta::info scope =
      std::meta::is_namespace(entity) ? entity : toolbox_class(entity);
  if (scope != std::meta::info{}) {
    return schemacpp::annotated_functions_of(scope, annotation);
  }
  if (!std::meta::is_function(entity)) {
    return {};
  }
  const bool carries =
      annotation == ^^schemacpp::tool
          ? is_tool(entity)
          : !std::meta::annotations_of_with_type(entity, annotation).empty();
  return carries ? std::vector<std::meta::info>{entity}
                 : std::vector<std::meta::info>{};
}

// Whether binding `entity` has tools to bind: a namespace or a toolbox class
// that declares any, or a tool function.
consteval bool has_tools(const std::meta::info entity) {
  return !carrying(entity, ^^schemacpp::tool).empty();
}

// Whether binding `entity` finds at least one tool, resource, or prompt.
consteval bool has_endpoints(const std::meta::info entity) {
  return !carrying(entity, ^^schemacpp::tool).empty() ||
         !carrying(entity, ^^resource).empty() || !carrying(entity, ^^prompt).empty();
}

// Why `entity` cannot be registered by add<Entity>(), or empty when it can.
// `visible_endpoints` is captured at the add<Entity>() call site so later
// declarations in the same translation unit cannot mask an empty registration.
// Types are rejected by add<Entity>() itself with a toolbox hint.
consteval std::string_view entity_diagnostic(const std::meta::info entity,
                                             const bool visible_endpoints) {
  if (std::meta::is_type(entity)) {
    return {};
  }
  if (std::meta::is_namespace(entity)) {
    if (visible_endpoints) {
      return {};
    }
    return static_text_of(
        "mcp::Server::add(): namespace " +
        std::string{std::meta::display_string_of(entity)} +
        " has no visible function carrying mcp::tool, mcp::resource or mcp::prompt; "
        "check that its annotated declarations are visible in this translation unit");
  }
  if (std::meta::is_function(entity)) {
    if (visible_endpoints) {
      return {};
    }
    return static_text_of(
        "mcp::Server::add(): " + std::string{std::meta::display_string_of(entity)} +
        " carries none of mcp::tool, mcp::resource or mcp::prompt; add one of those "
        "annotations to register it");
  }
  return static_text_of(
      "mcp::Server::add(): " + std::string{std::meta::display_string_of(entity)} +
      " is neither a namespace nor a function");
}

consteval std::string_view entity_diagnostic(const std::meta::info entity) {
  return entity_diagnostic(entity, has_endpoints(entity));
}

// Whether any function that add<Entity>() binds takes an mcp::Logger.
consteval bool takes_logger(const std::meta::info entity) {
  std::vector<std::meta::info> functions;
  const std::meta::info scope =
      std::meta::is_namespace(entity) ? entity : toolbox_class(entity);
  if (scope != std::meta::info{}) {
    for (const std::meta::info annotation : {^^schemacpp::tool, ^^resource, ^^prompt}) {
      for (const std::meta::info function :
           schemacpp::annotated_functions_of(scope, annotation)) {
        functions.push_back(function);
      }
    }
  } else if (std::meta::is_function(entity)) {
    functions.push_back(entity);
  }
  return std::ranges::any_of(functions, [](const std::meta::info function) {
    return std::ranges::any_of(
        std::meta::parameters_of(function), [](const std::meta::info p) {
          return std::meta::dealias(std::meta::remove_cvref(std::meta::type_of(p))) ==
                 ^^Logger;
        });
  });
}

// What the server needs to know of one tool beyond its binding, which travels
// by the tool's position from where it is bound into Server::add_bound().
struct tool_facts {
  // Whether it returns mcp::Content.
  bool content{};
  // Its mcp::tool_info, or one with nothing given.
  tool_info info{};
};

// The facts of each tool that binding `entity` binds, in order. `entity` is a
// namespace, a toolbox class, or one function.
consteval std::vector<tool_facts> facts_of(const std::meta::info entity) {
  std::vector<tool_facts> facts;
  for (const std::meta::info function : carrying(entity, ^^schemacpp::tool)) {
    const std::vector<std::meta::info> infos =
        std::meta::annotations_of_with_type(function, ^^tool_info);
    facts.push_back({.content = returns_content(function),
                     .info = infos.empty() ? tool_info{}
                                           : std::meta::extract<tool_info>(infos[0])});
  }
  return facts;
}

// Why the mcp::tool_info that binding `entity` finds cannot be used, as a
// message that names the function, or empty when it can.
consteval std::string_view tool_info_diagnostic(const std::meta::info entity) {
  for (const std::meta::info function : carrying(entity, ^^tool_info)) {
    std::string reason;
    if (!is_tool(function)) {
      reason = "carries mcp::tool_info but not mcp::tool";
    } else if (std::meta::annotations_of_with_type(function, ^^tool_info).size() > 1) {
      reason = "carries mcp::tool_info more than once";
    }
    if (!reason.empty()) {
      const std::string text =
          "mcp::Server::add(): " + std::string{std::meta::display_string_of(function)} +
          " " + reason;
      return {std::define_static_string(text), text.size()};
    }
  }
  return {};
}

// Why binding `entity` finds mcp::completes where it does nothing, on a
// parameter of a tool, as a message that names the tool; empty when it does
// not.
consteval std::string_view tool_completes_diagnostic(const std::meta::info entity) {
  for (const std::meta::info function : carrying(entity, ^^schemacpp::tool)) {
    const bool completes = std::ranges::any_of(
        std::meta::parameters_of(function), [](const std::meta::info parameter) {
          return !completes_of(parameter).empty();
        });
    if (completes &&
        std::meta::annotations_of_with_type(function, ^^resource).empty() &&
        std::meta::annotations_of_with_type(function, ^^prompt).empty()) {
      return static_text_of(
          "mcp::Server::add(): " + std::string{std::meta::display_string_of(function)} +
          " is a tool, and mcp::completes completes only the parameters of a "
          "prompt or a resource template");
    }
  }
  return {};
}

// Why a toolbox of type `Toolbox` cannot be added, or empty when it can. What
// each member needs is checked where it is bound.
template <typename Toolbox> consteval std::string_view toolbox_diagnostic() {
  const std::meta::info toolbox = toolbox_class(^^Toolbox);
  std::string reason;
  if (toolbox == std::meta::info{}) {
    reason = "is not a complete class";
  } else if (std::ranges::all_of(
                 std::initializer_list<std::meta::info>{^^schemacpp::tool, ^^resource,
                                                        ^^prompt},
                 [toolbox](const std::meta::info annotation) {
                   return schemacpp::annotated_functions_of(toolbox, annotation)
                       .empty();
                 })) {
    reason = "declares no member function that carries mcp::tool, mcp::resource or "
             "mcp::prompt";
  }
  if (reason.empty()) {
    return {};
  }
  const std::string text = "mcp::Server::add(): toolbox " +
                           std::string{std::meta::display_string_of(^^Toolbox)} + " " +
                           reason;
  return {std::define_static_string(text), text.size()};
}

} // namespace detail

/// What an MCP server offers: its identity and its tools.
///
/// Set a server up, then serve it. A Connection reads a server and never
/// changes it, so one server can serve several connections at once, from
/// several threads, when its tools allow concurrent calls.
class Server {
public:
  /// @param name The server's name, as clients show and log it.
  /// @param version The server's own version.
  Server(std::string name, std::string version);

  /// Sets the guidance a client may show its model about how to use the server.
  Server& instructions(std::string text) &;
  Server&& instructions(std::string text) && {
    instructions(std::move(text));
    return std::move(*this);
  }

  /// Sets how long a client may treat the tool list as fresh (`ttlMs`). The
  /// default is zero: a client asks again whenever it needs the list.
  Server& list_ttl(std::chrono::milliseconds ttl) &;
  Server&& list_ttl(const std::chrono::milliseconds ttl) && {
    list_ttl(ttl);
    return std::move(*this);
  }

  /// Sets the key that signs the `requestState` a call hands its client under
  /// 2026-07-28, which carries the answers of earlier rounds. The default is a
  /// random key of the process's own, so a state comes back only to the process
  /// that signed it; servers behind one address that share their clients set
  /// one shared secret of 32 random bytes or more. A shorter key makes the
  /// server's status() fail.
  Server& request_state_key(std::string key) &;
  Server&& request_state_key(std::string key) && {
    request_state_key(std::move(key));
    return std::move(*this);
  }

  /// Sets where failures on the server's side are written. The default writes
  /// each line to standard error. An empty function discards them.
  Server& log(Log sink) &;
  Server&& log(Log sink) && {
    log(std::move(sink));
    return std::move(*this);
  }

  /// Adds the tools, resources and prompts of a namespace, each in declaration
  /// order, or one function that is any of them.
  ///
  /// A tool carries mcp::tool and follows the rules of schemacpp::bind(), with
  /// mcp::Context as the call context; mcp::title or mcp::tool_info beside it
  /// gives it a title and hints. A resource carries mcp::resource and a
  /// prompt mcp::prompt; their parameters follow the same rules, and
  /// mcp::completes on one names what suggests its values.
  /// @tparam Entity Reflection of a namespace or of a function.
  /// @tparam Mode Schema form for bound tools (standard, compact, or strict).
  /// @tparam Tools, Resources, Prompts, HasEndpoints Leave defaulted: the
  /// functions as the calling translation unit sees them at the call site.
  /// @param options What tool argument decoding accepts beyond strict rules;
  /// strict by default.
  template <std::meta::info Entity, SchemaMode Mode = SchemaMode::standard,
            typename Tools = typename
            [:schemacpp::tools_of(Entity, ^^Context):], typename Resources = typename
            [:detail::entries_of(Entity, ^^resource):], typename Prompts = typename
            [:detail::entries_of(Entity, ^^prompt):], bool HasEndpoints =
                                                          detail::has_endpoints(Entity)>
  Server& add(const DecodeOptions& options = {}) & {
    static_assert(!std::meta::is_type(Entity),
                  "mcp::Server::add<^^T>() takes a namespace or a function; add a "
                  "std::shared_ptr of a class to bind its members as a toolbox");
    if constexpr (!std::meta::is_type(Entity)) {
      constexpr std::string_view problem = detail::tool_info_diagnostic(Entity);
      static_assert(problem.empty(), problem);
      constexpr std::string_view completes = detail::tool_completes_diagnostic(Entity);
      static_assert(completes.empty(), completes);
      if constexpr (problem.empty() && completes.empty()) {
        constexpr std::string_view entity_problem =
            detail::entity_diagnostic(Entity, HasEndpoints);
        static_assert(entity_problem.empty(), entity_problem);
        if constexpr (entity_problem.empty()) {
          logs_ = logs_ || detail::takes_logger(Entity);
          if constexpr (detail::has_tools(Entity)) {
            static constexpr std::span<const detail::tool_facts> facts =
                std::define_static_array(detail::facts_of(Entity));
            add_bound(schemacpp::bind<Entity, Mode, Context, Tools>(options), facts);
          }
          add(detail::bind_resources(Resources{}));
          add(detail::bind_prompts(Prompts{}));
        }
      }
    }
    return *this;
  }

  template <std::meta::info Entity, SchemaMode Mode = SchemaMode::standard,
            typename Tools = typename
            [:schemacpp::tools_of(Entity, ^^Context):], typename Resources = typename
            [:detail::entries_of(Entity, ^^resource):], typename Prompts = typename
            [:detail::entries_of(Entity, ^^prompt):], bool HasEndpoints =
                                                          detail::has_endpoints(Entity)>
  Server&& add(const DecodeOptions& options = {}) && {
    add<Entity, Mode, Tools, Resources, Prompts, HasEndpoints>(options);
    return std::move(*this);
  }

  /// Adds the tools, resources and prompts that are member functions of a
  /// shared object, each in declaration order. The object lives as long as the
  /// server does, and every call reaches it, so its members share its state.
  ///
  /// The members follow the rules of add<Entity>(), and the rules schema-cpp's
  /// bind() has for a toolbox: each is public and not `&&`-qualified, a member
  /// with an explicit object parameter is called on the object, a static one
  /// without it, and a `const` toolbox admits only const members. A class may
  /// have any of the three, but must have one.
  /// @tparam Mode Schema form for bound tools (standard, compact, or strict).
  /// @tparam Toolbox Class, `const` for a const toolbox.
  /// @tparam Tools, Resources, Prompts Leave defaulted, as for add<Entity>().
  /// @param toolbox Toolbox to share. A null pointer adds nothing and makes
  /// the server's status() fail.
  /// @param options What tool argument decoding accepts beyond strict rules;
  /// strict by default.
  template <SchemaMode Mode, typename Toolbox, typename Tools = typename
            [:schemacpp::toolbox_tools_of(^^Toolbox, ^^Context):], typename Resources =
                                                                       typename
            [:detail::entries_of(^^Toolbox, ^^resource):], typename Prompts = typename
            [:detail::entries_of(^^Toolbox, ^^prompt):]>
  Server& add(std::shared_ptr<Toolbox> toolbox, const DecodeOptions& options = {}) & {
    constexpr std::string_view problem = detail::toolbox_diagnostic<Toolbox>();
    static_assert(problem.empty(), problem);
    constexpr std::string_view info_problem = detail::tool_info_diagnostic(^^Toolbox);
    static_assert(info_problem.empty(), info_problem);
    constexpr std::string_view completes = detail::tool_completes_diagnostic(^^Toolbox);
    static_assert(completes.empty(), completes);
    if constexpr (problem.empty() && info_problem.empty() && completes.empty()) {
      if (toolbox == nullptr) {
        fail("a toolbox is null");
        return *this;
      }
      logs_ = logs_ || detail::takes_logger(^^Toolbox);
      if constexpr (detail::has_tools(^^Toolbox)) {
        static constexpr std::span<const detail::tool_facts> facts =
            std::define_static_array(detail::facts_of(^^Toolbox));
        add_bound(schemacpp::bind<Mode, Context, Toolbox, Tools>(toolbox, options),
                  facts);
      }
      add(detail::bind_resources<Toolbox>(Resources{}, toolbox));
      add(detail::bind_prompts<Toolbox>(Prompts{}, toolbox));
    }
    return *this;
  }

  template <SchemaMode Mode, typename Toolbox, typename Tools = typename
            [:schemacpp::toolbox_tools_of(^^Toolbox, ^^Context):], typename Resources =
                                                                       typename
            [:detail::entries_of(^^Toolbox, ^^resource):], typename Prompts = typename
            [:detail::entries_of(^^Toolbox, ^^prompt):]>
  Server&& add(std::shared_ptr<Toolbox> toolbox, const DecodeOptions& options = {}) && {
    add<Mode, Toolbox, Tools, Resources, Prompts>(std::move(toolbox), options);
    return std::move(*this);
  }

  /// Adds a toolbox using SchemaMode::standard for its tools.
  template <typename Toolbox, typename Tools = typename
            [:schemacpp::toolbox_tools_of(^^Toolbox, ^^Context):], typename Resources =
                                                                       typename
            [:detail::entries_of(^^Toolbox, ^^resource):], typename Prompts = typename
            [:detail::entries_of(^^Toolbox, ^^prompt):]>
  Server& add(std::shared_ptr<Toolbox> toolbox, const DecodeOptions& options = {}) & {
    return add<SchemaMode::standard, Toolbox, Tools, Resources, Prompts>(
        std::move(toolbox), options);
  }

  template <typename Toolbox, typename Tools = typename
            [:schemacpp::toolbox_tools_of(^^Toolbox, ^^Context):], typename Resources =
                                                                       typename
            [:detail::entries_of(^^Toolbox, ^^resource):], typename Prompts = typename
            [:detail::entries_of(^^Toolbox, ^^prompt):]>
  Server&& add(std::shared_ptr<Toolbox> toolbox, const DecodeOptions& options = {}) && {
    add<SchemaMode::standard, Toolbox, Tools, Resources, Prompts>(std::move(toolbox),
                                                                  options);
    return std::move(*this);
  }

  /// Adds a tool that is already bound, such as one built by
  /// schemacpp::make_tool(). Its result is a value, never mcp::Content, and
  /// annotate() gives it a title and hints.
  Server& add(schemacpp::BoundTool<Context> tool) &;
  Server&& add(schemacpp::BoundTool<Context> tool) && {
    add(std::move(tool));
    return std::move(*this);
  }

  /// Adds tools that are already bound, such as ones built by hand around
  /// schemacpp::make_tool() or schemacpp::bind_handler(). Their results are
  /// values, never mcp::Content, and annotate() gives them a title and hints.
  Server& add(std::vector<schemacpp::BoundTool<Context>> tools) &;
  Server&& add(std::vector<schemacpp::BoundTool<Context>> tools) && {
    add(std::move(tools));
    return std::move(*this);
  }

  /// Sets the title and hints of a tool added already, in place of what it had,
  /// whether from mcp::tool_info or an earlier call. A name that is no tool's
  /// makes status() fail.
  ///
  ///     server.annotate("lookup", {.title = "Look up", .read_only = true});
  /// @param tool The tool's name.
  /// @param info Its title and hints; what is empty or not given is not sent.
  Server& annotate(std::string_view tool, ToolInfo info) &;
  Server&& annotate(const std::string_view tool, ToolInfo info) && {
    annotate(tool, std::move(info));
    return std::move(*this);
  }

  /// Sets what suggests values for an argument of a prompt added already, in
  /// place of what it had, from mcp::completes or an enum. A prompt or an
  /// argument that the server does not have makes status() fail.
  ///
  ///     server.completes(mcp::PromptReference{"plan_trip"}, "city",
  ///                      [atlas](std::string_view typed) {
  ///                        return atlas->cities_starting(typed);
  ///                      });
  ///
  /// An empty mcp::CompletionProvider, or a null function pointer, suggests
  /// nothing, which turns off the enumerators of a scoped enum. A generic
  /// lambda, `[](const auto& request) {...}`, is given what has been typed, as
  /// it can be called with a `std::string_view`; name the type of its
  /// parameter.
  /// @param prompt The prompt.
  /// @param argument The argument's name.
  /// @param provider A function or a function object that takes and returns
  /// what a provider of mcp::completes does, or an mcp::CompletionProvider.
  template <typename Provider>
  Server& completes(const PromptReference& prompt, const std::string_view argument,
                    Provider provider) & {
    return complete_with(prompt, argument,
                         detail::completion_provider(std::move(provider)));
  }

  template <typename Provider>
  Server&& completes(const PromptReference& prompt, const std::string_view argument,
                     Provider provider) && {
    completes(prompt, argument, std::move(provider));
    return std::move(*this);
  }

  /// Sets what suggests values for a variable of a resource template added
  /// already, as for a prompt's argument.
  /// @param resource The template, as it was added.
  /// @param variable The variable's name.
  /// @param provider As for a prompt's argument.
  template <typename Provider>
  Server& completes(const ResourceTemplateReference& resource,
                    const std::string_view variable, Provider provider) & {
    return complete_with(resource, variable,
                         detail::completion_provider(std::move(provider)));
  }

  template <typename Provider>
  Server&& completes(const ResourceTemplateReference& resource,
                     const std::string_view variable, Provider provider) && {
    completes(resource, variable, std::move(provider));
    return std::move(*this);
  }

  /// Adds resources that are already bound.
  Server& add(std::vector<BoundResource> resources) &;
  Server&& add(std::vector<BoundResource> resources) && {
    add(std::move(resources));
    return std::move(*this);
  }

  /// Adds prompts that are already bound.
  Server& add(std::vector<BoundPrompt> prompts) &;
  Server&& add(std::vector<BoundPrompt> prompts) && {
    add(std::move(prompts));
    return std::move(*this);
  }

  /// Whether the server can be served. It cannot when two of its tools share a
  /// name or one has no handler, when two resources share a URI or two prompts
  /// a name, when a completion provider is for an argument that is not there,
  /// when annotate() named no tool, or when a toolbox added is null; the error
  /// says which. A Connection to such a server answers every request with an
  /// internal error.
  [[nodiscard]] Status status() const;

  /// Writes one line to the server's log, as the server does for a failure of
  /// its own.
  void log_line(std::string_view line) const;

  /// Tells the clients that subscribed to a resource that it has changed.
  ///
  /// Each is sent `notifications/resources/updated`. A client of 2026-07-28
  /// subscribes by naming the URI in `resourceSubscriptions` of a
  /// `subscriptions/listen` request, and is told on that request's stream. A
  /// client of a handshake session subscribes with `resources/subscribe`, and
  /// is told on the stream its transport keeps for messages of no request:
  /// stdio's output, or the event stream of a GET to the HTTP endpoint. It may
  /// be called from any thread.
  /// @param uri The resource's URI, as a client reads it.
  void resource_updated(std::string_view uri) const;

  /// The tools added so far, in the order they are listed to a client.
  [[nodiscard]] std::span<const schemacpp::BoundTool<Context>> tools() const noexcept {
    return tools_.tools();
  }

  /// The resources and resource templates added so far, in order.
  [[nodiscard]] std::span<const BoundResource> resources() const noexcept {
    return resources_;
  }

  /// The prompts added so far, in order.
  [[nodiscard]] std::span<const BoundPrompt> prompts() const noexcept {
    return prompts_;
  }

private:
  friend class Connection;

  // Adds bound tools. `facts` holds what reflection found of each, by position,
  // or is empty for tools bound by hand.
  Server& add_bound(std::vector<schemacpp::BoundTool<Context>> tools,
                    std::span<const detail::tool_facts> facts);

  // Makes status() fail with `message`, unless it fails already.
  void fail(std::string message);

  // Writes the tool lists again after the tools changed.
  void write_tool_lists();

  // Writes the resource and prompt lists again after they changed.
  void write_resource_lists();
  void write_prompt_list();

  // Sets the provider of an argument of a prompt, or a variable of a template.
  Server& complete_with(const PromptReference& prompt, std::string_view argument,
                        CompletionProvider provider);
  Server& complete_with(const ResourceTemplateReference& resource,
                        std::string_view variable, CompletionProvider provider);

  // Whether the server answers completion/complete: it has a prompt or a
  // resource template.
  [[nodiscard]] bool offers_completion() const noexcept;
  // The capabilities a client is told of in discovery, or in a handshake.
  [[nodiscard]] wire::ServerCapabilities capabilities() const;
  // The `_meta` of every modern result.
  [[nodiscard]] wire::ResultMeta result_meta() const;

  std::string name_;
  std::string version_;
  std::optional<std::string> instructions_{};
  std::chrono::milliseconds list_ttl_{0};
  Log log_;
  schemacpp::ToolSet<Context> tools_{};
  std::shared_ptr<detail::Registry> registry_;
  std::optional<schemacpp::Error> problem_{};
  // The `tools` array of a tools/list result, as JSON text, for each era. The
  // legacy list leaves out an output schema that is not an object's.
  Json modern_tool_list_{.text = "[]"};
  Json legacy_tool_list_{.text = "[]"};
  // For each tool, by its position: whether a legacy client is sent its
  // result as structured content.
  std::vector<bool> legacy_structured_{};
  // For each tool, by its position: whether it returns mcp::Content.
  std::vector<bool> content_{};
  // For each tool, by its position: its title and hints.
  std::vector<ToolInfo> info_{};
  std::vector<BoundResource> resources_{};
  std::vector<BoundPrompt> prompts_{};
  // Whether a function of the server takes an mcp::Logger.
  bool logs_{};
  // Signs a call's requestState.
  std::string state_key_{};
  // The arrays of resources/list, resources/templates/list and prompts/list.
  Json resource_list_{.text = "[]"};
  Json template_list_{.text = "[]"};
  Json prompt_list_{.text = "[]"};
};

/// The protocol, for one client.
///
/// A request that carries its protocol version in `_meta` is served under the
/// modern revision, and nothing is remembered between two of them but the
/// `subscriptions/listen` streams that are open. An `initialize` request starts
/// a legacy session instead, which lasts as long as the connection object. One
/// connection serves both kinds.
///
/// handle() may be called from several threads at once, so a transport can
/// serve calls side by side. The server's tools then run side by side too.
class Connection {
public:
  /// @param server The server to speak for. Keep it in a named variable
  /// declared before the connection so it outlives the connection, and do not
  /// change it while the connection is in use:
  ///
  ///     mcp::Server server{"demo", "1.0.0"};
  ///     server.add<^^tools>();
  ///     mcp::Connection connection{server};
  /// @param max_listen_streams How many `subscriptions/listen` streams it keeps
  /// open at once, over all the clients it serves. One more is refused with an
  /// error until one ends. Zero counts as one.
  explicit Connection(const Server& server, std::size_t max_listen_streams = 1024);
  Connection(const Server&&, std::size_t = 1024) = delete (
      "mcp::Connection borrows the server; keep a named mcp::Server alive "
      "longer than the connection");
  ~Connection();
  Connection(const Connection&) = delete;
  Connection& operator=(const Connection&) = delete;

  /// Says that the client can no longer answer: its input ended, or its session
  /// did. A call that waits for the client's answer to a question gives up at
  /// once, with an error the function returns, and no call asks again. Every
  /// `subscriptions/listen` stream ends, and none opens after.
  void client_gone();

  /// Sets where the messages that belong to no request go: the updates of the
  /// resources a handshake session subscribed to. A transport with a stream for
  /// them sets it, and an empty function clears it; until then they are
  /// dropped. Once this returns, the sink that it replaced is not called again.
  void push_to(Notify sink);

  /// Sends `notifications/resources/updated` for `uri` to each open
  /// `subscriptions/listen` stream that watches it, and to the client of a
  /// handshake session that subscribed to it. Server::resource_updated calls
  /// this.
  void resource_updated(std::string_view uri) const;

  /// Handles one JSON-RPC message.
  ///
  /// It does not throw for anything a client sends or a tool does. A tool's
  /// exception ends that call as a failed call.
  /// @param message The message's text: one JSON value.
  /// @param notify Receives the notifications that belong to this request
  /// while it is handled. An empty function discards them. With several calls
  /// in flight it is called from several threads. For `subscriptions/listen`
  /// it receives the acknowledgment before handle() returns, then the stream's
  /// updates, from whichever thread announces them, until `stop` stops or the
  /// client is gone. Once the request_stop() that stops `stop` returns, it is
  /// not called again.
  /// @param stop Stops when the client cancels this request or goes away. The
  /// transport owns it, and a tool receives it as Context::stop. It is what
  /// ends a subscription.
  /// @return The response to send, or nothing where the protocol sends none: for
  /// a notification, for a response, and for a subscription, which stays open.
  /// A response to a request that was cancelled meanwhile is the transport's
  /// to drop.
  [[nodiscard]] std::optional<std::string> handle(std::string_view message,
                                                  const Notify& notify = {},
                                                  std::stop_token stop = {});

private:
  friend class Server;
  struct Request;

  [[nodiscard]] std::optional<std::string> dispatch(Request& request,
                                                    const Notify& notify);
  [[nodiscard]] std::string_view legacy_version() const noexcept;
  [[nodiscard]] std::string initialize(const Request& request);
  [[nodiscard]] std::string discover(const Request& request) const;
  [[nodiscard]] std::string list_tools(const Request& request) const;
  [[nodiscard]] std::string call_tool(const Request& request,
                                      const Notify& notify) const;
  // Opens a subscriptions/listen stream.
  [[nodiscard]] std::optional<std::string> listen(const Request& request,
                                                  const Notify& notify);
  // An open subscriptions/listen stream.
  struct Listener;
  // Ends a stream, when the stop of its request is requested.
  void unlisten(Listener& listener) const;
  // Ends every stream.
  void end_listeners() const;
  // Takes the streams that ended out of listeners_, with listen_mutex_ held,
  // to be destroyed once no lock is held: destroying one waits for a stop that
  // is ending it on another thread, and runs its sink's destructor.
  [[nodiscard]] std::vector<std::unique_ptr<Listener>> take_ended() const;
  // resource_updated(), which hands the streams that ended to `ended`.
  void resource_updated(std::string_view uri,
                        std::vector<std::unique_ptr<Listener>>& ended) const;
  // Serves a method of resources, prompts, or completion, or returns nothing
  // for another method.
  [[nodiscard]] std::optional<std::string> serve_feature(const Request& request,
                                                         const Notify& notify) const;
  [[nodiscard]] std::string list_resources(const Request& request,
                                           bool templates) const;
  [[nodiscard]] std::string read_resource(const Request& request,
                                          const Notify& notify) const;
  [[nodiscard]] std::string list_prompts(const Request& request) const;
  [[nodiscard]] std::string get_prompt(const Request& request,
                                       const Notify& notify) const;
  [[nodiscard]] std::string complete(const Request& request,
                                     const Notify& notify) const;
  // The context of a call of this request, which reports progress to `notify`.
  // What a call keeps while it runs: the state of its progress and its log.
  struct Call;
  [[nodiscard]] Context context_of(const Request& request, Call& call,
                                   const Notify& notify) const;
  [[nodiscard]] std::string set_log_level(const Request& request);
  [[nodiscard]] std::string subscribe(const Request& request, bool subscribing);
  // Sets up what a call may ask the client. Under 2026-07-28 it reads the
  // answers the request brings, and returns the error for a requestState that
  // is not the server's. `target` and `arguments` are what the state is bound
  // to: the name or URI the request names, and its arguments.
  [[nodiscard]] std::optional<std::string>
  prepare_inquiry(const Request& request, Call& call, const Notify& notify,
                  std::string_view target, std::string_view arguments) const;
  // The response for a call that asked what it could not, or that still has
  // questions for the client, or nothing for one that is done.
  [[nodiscard]] std::optional<std::string>
  inquiry_outcome(const Request& request, Call& call, std::string_view target,
                  std::string_view arguments) const;
  // Sends a request to the client on the call's stream and waits for the
  // response, as a handshake session asks.
  [[nodiscard]] Result<std::string> ask_client(std::string_view method,
                                               std::string_view params,
                                               const Notify& notify,
                                               const std::stop_token& stop) const;
  // Hands the client's response to the call that waits for it.
  void answered(const std::string& id, const schemacpp::JsonView& response) const;

  const Server* server_;
  // The position in legacy_protocol_versions of the revision an `initialize`
  // request settled on, or none before one.
  static constexpr int no_legacy_version = -1;
  std::atomic<int> legacy_version_{no_legacy_version};
  // The least severe LogLevel a handshake session takes, or -1 before
  // logging/setLevel.
  std::atomic<int> log_level_{-1};
  // What a handshake session's client can be asked: 1 elicitation, 2
  // sampling, 4 roots.
  std::atomic<unsigned> legacy_abilities_{0};
  // The requests of the server's that calls wait on, by id.
  struct Waiting;
  mutable std::mutex waiting_mutex_;
  mutable std::unordered_map<std::string, std::shared_ptr<Waiting>> waiting_;
  mutable std::atomic<std::int64_t> next_request_id_{0};
  // Where messages of no request go, and the resources the client subscribed
  // to.
  std::stop_source gone_;
  mutable std::mutex push_mutex_;
  Notify push_;
  std::unordered_set<std::string> subscriptions_;
  // The open subscriptions/listen streams, and the thread that is sending to
  // them while it holds the lock.
  mutable std::mutex listen_mutex_;
  mutable std::vector<std::unique_ptr<Listener>> listeners_;
  const std::size_t max_listeners_;
  mutable std::atomic<std::thread::id> sender_{};
};

} // namespace mcp
