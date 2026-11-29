/// @file
/// Resources and prompts bound from annotated functions: what a server lists
/// for each, and the handler that reads or renders it.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <mcp/annotations.hpp>
#include <mcp/content.hpp>
#include <mcp/context.hpp>
#include <memory>
#include <meta>
#include <optional>
#include <scrydantic/scrydantic.hpp>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace mcp {

/// Who a prompt's message is from.
enum class Role : std::uint8_t { user, assistant };

/// One message of a prompt.
struct PromptMessage {
  Role role{Role::user};
  ContentBlock content;
};

/// Names a prompt, whose argument a completion completes.
struct PromptReference {
  std::string name{};
};

/// Names a resource template, whose variable a completion completes, by its URI
/// template as the server lists it.
struct ResourceTemplateReference {
  std::string uri{};
};

/// What a server suggests for an argument: what `completion/complete` answers,
/// and what a completion provider may return.
struct Completion {
  /// The suggestions, the most fitting first. A server sends 100 at most.
  std::vector<std::string> values{};
  /// How many suggestions there are in all, if known.
  std::optional<std::int64_t> total{};
  /// Whether there are more suggestions than `values` holds.
  bool has_more{};
};

/// What a completion provider is asked.
struct CompletionRequest {
  /// What has been typed so far.
  std::string_view value{};
  /// The other arguments of the prompt, or variables of the template, that are
  /// chosen already, by name, as the client sends them.
  std::map<std::string, std::string> arguments{};
};

/// Suggests values for one argument of a prompt or one variable of a resource
/// template. mcp::completes makes one, and Server::completes() sets one.
using CompletionProvider = std::function<Result<Completion>(
    const Context& context, const CompletionRequest& request)>;

/// The completion providers of a prompt's arguments or a template's variables,
/// by name.
using CompletionProviders = std::map<std::string, CompletionProvider, std::less<>>;

/// A resource or a resource template, ready to list and read.
struct BoundResource {
  /// The resource's URI, or the template when `is_template`.
  std::string uri{};
  /// Whether `uri` is a template with variables.
  bool is_template{};
  std::string name{};
  /// Empty for none.
  std::string title{};
  /// Empty for none.
  std::string description{};
  /// Empty for none.
  std::string mime_type{};
  /// Reads the resource at `uri`, which matched. `variables` is an object that
  /// holds the text of each of the template's variables, or is empty.
  std::function<Result<std::vector<ResourceContents>>(
      const Context& context, std::string_view uri,
      const scrydantic::JsonView& variables)>
      read{};
  /// Suggests values for the template's variables, by name. A variable without
  /// a provider is suggested nothing.
  CompletionProviders completions{};
};

/// One argument of a prompt.
struct PromptArgument {
  std::string name{};
  /// Empty for none.
  std::string description{};
  bool required{};
};

/// A prompt, ready to list and render.
struct BoundPrompt {
  std::string name{};
  /// Empty for none.
  std::string title{};
  std::string description{};
  std::vector<PromptArgument> arguments{};
  /// Renders the prompt from `arguments`, an object of strings.
  std::function<Result<std::vector<PromptMessage>>(
      const Context& context, const scrydantic::JsonView& arguments)>
      get{};
  /// Suggests values for the arguments, by name. An argument without a
  /// provider is suggested nothing.
  CompletionProviders completions{};
};

/// Matches a URI against a template of mcp::resource. On a match, returns the
/// variables as a JSON object of their decoded text.
[[nodiscard]] std::optional<std::string>
match_uri_template(std::string_view uri_template, std::string_view uri);

namespace detail {

// The variables of a URI template, or the reason it is not one this library
// matches.
struct template_variables {
  std::vector<std::string_view> names;
  std::string_view problem;
};

// It reads the text a character at a time: under -fsanitize=undefined, GCC
// cannot evaluate string_view's searches of an annotation's static text at
// compile time. A server reads a template bound by hand with it at run time.
constexpr template_variables variables_of(const std::string_view uri) {
  template_variables found;
  std::size_t at = 0;
  while (at < uri.size()) {
    if (uri[at] != '{') {
      ++at;
      continue;
    }
    std::size_t end = at + 1;
    while (end < uri.size() && uri[end] != '}') {
      ++end;
    }
    if (end == uri.size()) {
      found.problem = "a '{' in the URI template has no '}'";
      return found;
    }
    std::size_t first = at + 1;
    if (first < end && uri[first] == '+') {
      ++first;
    }
    bool plain = first < end;
    for (std::size_t c = first; c < end; ++c) {
      const char letter = uri[c];
      plain = plain &&
              ((letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') ||
               (letter >= '0' && letter <= '9') || letter == '_');
    }
    if (!plain) {
      found.problem = "a URI template variable must be {name} or {+name}";
      return found;
    }
    if (end + 1 < uri.size() && uri[end + 1] == '{') {
      found.problem = "two URI template variables must have text between them";
      return found;
    }
    found.names.push_back(uri.substr(first, end - first));
    at = end + 1;
  }
  return found;
}

consteval bool is_uri_template(const std::string_view uri) {
  return !variables_of(uri).names.empty();
}

// Why a resource function's parameters do not fit its URI template, or empty.
template <typename Arguments>
consteval std::string_view resource_problem(std::string_view uri) {
  const template_variables variables = variables_of(uri);
  if (!variables.problem.empty()) {
    return variables.problem;
  }
  for (const std::string_view name : variables.names) {
    if (std::ranges::find(scrydantic::keys_v<Arguments>, name) ==
        std::ranges::end(scrydantic::keys_v<Arguments>)) {
      return "a URI template variable names no parameter of the function";
    }
  }
  for (const scrydantic::FieldDescriptor& field : scrydantic::fields_v<Arguments>) {
    if (field.required &&
        std::ranges::find(variables.names, field.key) == variables.names.end()) {
      return "a parameter of the function is not a variable of its URI template";
    }
  }
  return {};
}

template <typename Type> struct is_result : std::false_type {};
template <typename Type>
struct is_result<std::expected<Type, scrydantic::Error>> : std::true_type {};

[[nodiscard]] std::vector<ResourceContents>
contents_from(std::string_view uri, std::string_view mime_type, std::string text);
[[nodiscard]] std::vector<ResourceContents>
contents_from(std::string_view uri, std::string_view mime_type,
              const std::vector<std::byte>& bytes);
[[nodiscard]] std::vector<ResourceContents>
contents_from(std::string_view uri, std::vector<ResourceContents> contents);

// What a resource holds, from what its function returned.
template <typename Value>
Result<std::vector<ResourceContents>>
resource_contents(const std::string_view uri, const std::string_view mime_type,
                  Value&& value) {
  using Type = std::remove_cvref_t<Value>;
  if constexpr (is_result<Type>::value) {
    if (!value) {
      return std::unexpected(std::move(value).error());
    }
    return resource_contents(uri, mime_type, std::move(*value));
  } else if constexpr (std::is_same_v<Type, std::string>) {
    return contents_from(uri, mime_type, std::string{std::forward<Value>(value)});
  } else if constexpr (std::is_same_v<Type, std::vector<std::byte>>) {
    return contents_from(uri, mime_type, value);
  } else if constexpr (std::is_same_v<Type, ResourceContents>) {
    return contents_from(uri,
                         std::vector<ResourceContents>{std::forward<Value>(value)});
  } else if constexpr (std::is_same_v<Type, std::vector<ResourceContents>>) {
    return contents_from(uri, std::forward<Value>(value));
  } else {
    Result<scrydantic::Json> json = scrydantic::encode(value);
    if (!json) {
      return std::unexpected(std::move(json).error());
    }
    return contents_from(uri, mime_type.empty() ? "application/json" : mime_type,
                         std::move(json->text));
  }
}

// A prompt's messages, from what its function returned.
template <typename Value>
Result<std::vector<PromptMessage>> prompt_messages(Value&& value) {
  using Type = std::remove_cvref_t<Value>;
  if constexpr (is_result<Type>::value) {
    if (!value) {
      return std::unexpected(std::move(value).error());
    }
    return prompt_messages(std::move(*value));
  } else if constexpr (std::is_same_v<Type, std::string>) {
    return std::vector<PromptMessage>{
        {.role = Role::user, .content = TextContent{std::forward<Value>(value)}}};
  } else if constexpr (std::is_same_v<Type, PromptMessage>) {
    return std::vector<PromptMessage>{std::forward<Value>(value)};
  } else if constexpr (std::is_same_v<Type, std::vector<PromptMessage>>) {
    return std::forward<Value>(value);
  } else if constexpr (std::is_same_v<Type, Content>) {
    std::vector<PromptMessage> messages;
    for (ContentBlock& block : value) {
      messages.push_back({.role = Role::user, .content = std::move(block)});
    }
    return messages;
  } else {
    static_assert(
        std::is_constructible_v<ContentBlock, Type>,
        "a prompt returns a std::string, an mcp::ContentBlock, mcp::Content, an "
        "mcp::PromptMessage, a vector of them, or a Result of one of these");
    return std::vector<PromptMessage>{
        {.role = Role::user, .content = ContentBlock{std::forward<Value>(value)}}};
  }
}

consteval std::string_view name_or(const std::string_view given,
                                   const std::meta::info function) {
  return given.empty() ? std::meta::identifier_of(function) : given;
}

template <typename Annotation>
consteval Annotation annotation_of(const std::meta::info function) {
  return std::meta::extract<Annotation>(
      std::meta::annotations_of_with_type(function, ^^Annotation)[0]);
}

// The decode options for text that arrives where a value is wanted: a URI's
// variables and a prompt's arguments are all strings.
inline constexpr scrydantic::DecodeOptions from_text{.coerce_scalars = true,
                                                     .coerce_structures = false};

// Why `function` cannot be bound as a resource or a prompt of a toolbox of
// class `toolbox`, `const` when `const_toolbox`, or empty when it can. These
// are the rules Scrydantic's toolbox binding has for a tool, so that the
// members of one toolbox obey one set. `toolbox` is the null reflection for a
// function bound without an object, which must not need one.
//
// A copy of scrydantic::detail::binding_problem, to be replaced by its public
// form: https://github.com/crybo-rybo/scrydantic/issues/107
consteval std::string member_problem(const std::meta::info function,
                                     const std::meta::info toolbox,
                                     const bool const_toolbox) {
  if (!std::meta::is_function(function) || !std::meta::is_class_member(function)) {
    return {};
  }
  const bool bound = !std::meta::is_static_member(function);
  if (toolbox == std::meta::info{}) {
    return bound ? "is a non-static member function; add a std::shared_ptr of its "
                   "class to the server as a toolbox"
                 : "";
  }
  if (!std::meta::is_public(function)) {
    return "is not a public member function";
  }
  const std::vector<std::meta::info> parameters = std::meta::parameters_of(function);
  if (!parameters.empty() && std::meta::is_explicit_object_parameter(parameters[0])) {
    const std::meta::info type = std::meta::dealias(std::meta::type_of(parameters[0]));
    if (std::meta::is_rvalue_reference_type(type)) {
      return "takes its explicit object parameter by rvalue reference, so the "
             "toolbox cannot call it";
    }
    if (std::meta::is_lvalue_reference_type(type) && const_toolbox &&
        !std::meta::is_const_type(std::meta::remove_reference(type))) {
      return "takes its explicit object parameter by non-const reference, and the "
             "toolbox is const";
    }
    const std::meta::info object =
        const_toolbox ? std::meta::add_const(toolbox) : toolbox;
    if (!std::meta::is_convertible_type(std::meta::add_lvalue_reference(object),
                                        type)) {
      return "takes an explicit object parameter that the toolbox does not "
             "initialize";
    }
    return {};
  }
  if (bound && std::meta::is_rvalue_reference_qualified(function)) {
    return "is &&-qualified, so the toolbox cannot call it";
  }
  if (bound && const_toolbox && !std::meta::is_const(function)) {
    return "is not a const member function, and the toolbox is const";
  }
  return {};
}

// Why `Function` cannot be bound on an `Object`, or without one when `Object`
// is void, as a message that names it; empty when it can.
template <std::meta::info Function, typename Object>
consteval std::string_view member_diagnostic() {
  const std::meta::info toolbox =
      std::is_void_v<Object> ? std::meta::info{}
                             : std::meta::dealias(std::meta::remove_cv(^^Object));
  const std::string reason = member_problem(Function, toolbox, std::is_const_v<Object>);
  if (reason.empty()) {
    return {};
  }
  const std::string text =
      "mcp::Server::add(): " + std::string{std::meta::display_string_of(Function)} +
      " " + reason;
  return {std::define_static_string(text), text.size()};
}

// Calls `Function` with the arguments of one read or rendering: on `object`, or
// without one when `Object` is void.
template <std::meta::info Function, typename Binding, typename Object>
auto call_bound(Object* const object, const Context& context,
                scrydantic::arguments_t<Function, Context, Binding>&& arguments) {
  if constexpr (std::is_void_v<Object>) {
    return scrydantic::try_apply<Function, Context, Binding>(context,
                                                             std::move(arguments));
  } else {
    return scrydantic::try_apply<Function, Context, Binding>(*object, context,
                                                             std::move(arguments));
  }
}

// ---- Completion -------------------------------------------------------------

// Whether a completion provider may return `Type`, when it is not a Result.
template <typename Type>
inline constexpr bool is_suggestion_v =
    std::is_same_v<Type, std::vector<std::string>> || std::is_same_v<Type, Completion>;

// Whether a completion provider may return `Type`.
template <typename Type>
inline constexpr bool is_completion_value_v = is_suggestion_v<Type>;
template <typename Type>
inline constexpr bool is_completion_value_v<std::expected<Type, scrydantic::Error>> =
    is_suggestion_v<Type>;

// How a completion provider takes its request: what has been typed, or the
// whole request, either after the call's context; or neither.
enum class provider_form : std::uint8_t {
  none,
  typed,
  context_typed,
  request,
  context_request
};

// How `Provider` takes its request, called after `Object`: the toolbox, for a
// member function, or nothing.
template <typename Provider, typename... Object> consteval provider_form form_of() {
  if constexpr (std::is_invocable_v<Provider, Object..., std::string_view>) {
    return provider_form::typed;
  } else if constexpr (std::is_invocable_v<Provider, Object..., const Context&,
                                           std::string_view>) {
    return provider_form::context_typed;
  } else if constexpr (std::is_invocable_v<Provider, Object...,
                                           const CompletionRequest&>) {
    return provider_form::request;
  } else if constexpr (std::is_invocable_v<Provider, Object..., const Context&,
                                           const CompletionRequest&>) {
    return provider_form::context_request;
  } else {
    return provider_form::none;
  }
}

// Calls a provider in its form, on `object` for a member function.
template <provider_form Form, typename Provider, typename... Object>
decltype(auto) invoke_provider(const Provider& provider, const Context& context,
                               const CompletionRequest& request, Object&... object) {
  if constexpr (Form == provider_form::typed) {
    return std::invoke(provider, object..., request.value);
  } else if constexpr (Form == provider_form::context_typed) {
    return std::invoke(provider, object..., context, request.value);
  } else if constexpr (Form == provider_form::request) {
    return std::invoke(provider, object..., request);
  } else {
    return std::invoke(provider, object..., context, request);
  }
}

// Why `Provider` cannot complete an argument, called after `Object`, or empty
// when it can.
template <typename Provider, typename... Object>
consteval std::string_view signature_problem() {
  constexpr provider_form form = form_of<const Provider&, Object...>();
  if constexpr (form == provider_form::none) {
    return "takes neither a std::string_view nor a const mcp::CompletionRequest&, "
           "after an optional const mcp::Context&";
  } else {
    using Returned = std::remove_cvref_t<decltype(invoke_provider<form>(
        std::declval<const Provider&>(), std::declval<const Context&>(),
        std::declval<const CompletionRequest&>(), std::declval<Object>()...))>;
    if constexpr (!is_completion_value_v<Returned>) {
      return "returns neither a std::vector<std::string> nor an mcp::Completion, "
             "nor a Result of either";
    } else {
      return {};
    }
  }
}

// The class of a pointer to member.
template <typename Pointer> struct member_class {};
template <typename Member, typename Class> struct member_class<Member Class::*> {
  using type = Class;
};

// Why the provider of mcp::completes cannot complete an argument of a function
// bound on an `Object`, or without one when `Object` is void; empty when it can.
template <typename Provider, typename Object>
consteval std::string_view provider_problem() {
  if constexpr (!std::is_member_pointer_v<Provider>) {
    return signature_problem<Provider>();
  } else if constexpr (std::is_void_v<Object>) {
    return "is a member function; add a std::shared_ptr of its class to the server "
           "as a toolbox";
  } else if constexpr (!std::is_base_of_v<typename member_class<Provider>::type,
                                          std::remove_cv_t<Object>>) {
    return "is a member of a class that the toolbox is not";
  } else if constexpr (form_of<const Provider&, Object&>() == provider_form::none &&
                       form_of<const Provider&, std::remove_cv_t<Object>&>() !=
                           provider_form::none) {
    return "is not a const member function, and the toolbox is const";
  } else {
    return signature_problem<Provider, Object&>();
  }
}

// A completion, from what a provider returned. A list of values is all there
// are.
template <typename Value> Result<Completion> completion_of(Value&& value) {
  using Type = std::remove_cvref_t<Value>;
  if constexpr (is_result<Type>::value) {
    if (!value) {
      return std::unexpected(std::forward<Value>(value).error());
    }
    return completion_of(*std::forward<Value>(value));
  } else if constexpr (std::is_same_v<Type, std::vector<std::string>>) {
    Completion completion{.values = std::forward<Value>(value)};
    completion.total = static_cast<std::int64_t>(completion.values.size());
    return completion;
  } else {
    return Completion{std::forward<Value>(value)};
  }
}

// Calls a provider that signature_problem() admits, on `object` for a member
// function.
template <typename Provider, typename... Object>
Result<Completion> call_provider(const Provider& provider, const Context& context,
                                 const CompletionRequest& request, Object&... object) {
  return completion_of(invoke_provider<form_of<const Provider&, Object&...>()>(
      provider, context, request, object...));
}

// Text kept where a static_assert can show it.
consteval std::string_view static_text_of(const std::string& text) {
  return {std::define_static_string(text), text.size()};
}

// A copy of text, made a character at a time for the reason variables_of()
// gives.
consteval std::string owned_text(const std::string_view text) {
  std::string owned;
  for (const char letter : text) {
    owned.push_back(letter);
  }
  return owned;
}

// Why a function or a function object cannot be given to Server::completes(),
// as a message, or empty when it can.
template <typename Provider> consteval std::string_view runtime_provider_diagnostic() {
  std::string_view reason = signature_problem<Provider>();
  if (std::is_member_pointer_v<Provider>) {
    reason = "is a pointer to member; give a function object that calls it on its "
             "object";
  }
  return reason.empty() ? std::string_view{}
                        : static_text_of("mcp::Server::completes(): the provider " +
                                         owned_text(reason));
}

// A CompletionProvider of what Server::completes() is given; an empty one, which
// suggests nothing, for a null function pointer.
template <typename Provider> CompletionProvider completion_provider(Provider provider) {
  constexpr std::string_view problem = runtime_provider_diagnostic<Provider>();
  static_assert(problem.empty(), problem);
  if constexpr (std::is_same_v<Provider, CompletionProvider>) {
    return provider;
  } else if constexpr (!problem.empty()) {
    return {};
  } else {
    if constexpr (std::is_pointer_v<Provider>) {
      if (provider == nullptr) {
        return {};
      }
    }
    return [provider = std::move(provider)](const Context& context,
                                            const CompletionRequest& request) {
      return call_provider(provider, context, request);
    };
  }
}

// The mcp::completes annotations that a member of an argument object carries,
// as its parameter did.
consteval std::vector<std::meta::info> completes_of(const std::meta::info member) {
  std::vector<std::meta::info> found;
  for (const std::meta::info note : std::meta::annotations_of(member)) {
    const std::meta::info type = std::meta::type_of(note);
    if (std::meta::has_template_arguments(type) &&
        std::meta::template_of(type) == ^^completes) {
      found.push_back(note);
    }
  }
  return found;
}

// The type of a member of an argument object, without the std::optional of a
// parameter with a default argument.
template <typename Type> struct unwrapped {
  using type = Type;
};
template <typename Type> struct unwrapped<std::optional<Type>> {
  using type = Type;
};

// What a request completes of a function: every argument of a prompt, or the
// variables of a resource's URI template.
enum class completing : std::uint8_t { prompt, resource };

// Whether a request can complete the field at `Index` of `Arguments`, the
// argument object of `Function`: a prompt's argument, or a variable of a
// resource's URI template, which a defaulted parameter need not be.
template <std::meta::info Function, completing Kind, typename Arguments,
          std::size_t Index>
consteval bool is_completed() {
  if constexpr (Kind == completing::prompt) {
    return true;
  } else {
    const resource annotation = annotation_of<resource>(Function);
    const template_variables variables = variables_of(annotation.uri.view());
    return std::ranges::find(variables.names,
                             scrydantic::fields_v<Arguments>[Index].key) !=
           variables.names.end();
  }
}

// Whether the server fills a parameter, so that a client never names it: the
// object of an explicit object parameter, the call's context, or what the
// context supplies, such as a std::stop_token.
consteval bool is_supplied(const std::meta::info parameter) {
  const std::meta::info type =
      std::meta::dealias(std::meta::remove_cvref(std::meta::type_of(parameter)));
  const std::meta::info context = ^^Context;
  // Parenthesized so clang-format, which does not know `^^`, lays it out.
  return std::meta::is_explicit_object_parameter(parameter) || type == context ||
         std::meta::is_complete_type(
             std::meta::substitute((^^scrydantic::supplier), {type, context}));
}

// Whether the provider of an mcp::completes is a null pointer or pointer to
// member. It compares reflections of whole annotations: GCC can neither
// compare a function's address with nullptr at compile time under -fsanitize
// nor reflect a null pointer to member alone.
template <typename Provider> consteval bool is_null(const completes<Provider>& note) {
  return std::meta::reflect_constant(note) ==
         std::meta::reflect_constant(completes<Provider>{nullptr});
}

// Why the mcp::completes of the field at `Index` of `Arguments`, the argument
// object of `Function`, cannot be used on an `Object`, or empty when it can.
template <std::meta::info Function, completing Kind, typename Arguments,
          std::size_t Index, typename Object>
consteval std::string field_completion_problem() {
  constexpr std::meta::info member = scrydantic::field_members_v<Arguments>[Index];
  constexpr std::size_t count = completes_of(member).size();
  if constexpr (count == 0) {
    return {};
  } else if constexpr (count > 1) {
    return "carries mcp::completes more than once";
  } else if constexpr (!is_completed<Function, Kind, Arguments, Index>()) {
    return "is not a variable of the URI template, and mcp::completes completes "
           "only a resource template's variables";
  } else {
    using Note = typename[:std::meta::type_of(completes_of(member)[0]):];
    using Provider = decltype(Note::provider);
    constexpr std::string_view reason = provider_problem<Provider, Object>();
    if constexpr (!reason.empty()) {
      return "has a provider that " + owned_text(reason);
    } else if constexpr (std::is_pointer_v<Provider> ||
                         std::is_member_pointer_v<Provider>) {
      constexpr Note annotation = std::meta::extract<Note>(completes_of(member)[0]);
      return is_null(annotation) ? "has a provider that is a null pointer"
                                 : std::string{};
    } else {
      return {};
    }
  }
}

// Why the mcp::completes on the parameters of `Function`, whose argument object
// is `Arguments`, cannot be used on an `Object`, as a message that names the
// function and the parameter; empty when they can.
template <std::meta::info Function, completing Kind, typename Arguments,
          typename Object>
consteval std::string_view completion_diagnostic() {
  const std::string function{std::meta::display_string_of(Function)};
  for (const std::meta::info parameter : std::meta::parameters_of(Function)) {
    if (is_supplied(parameter) && !completes_of(parameter).empty()) {
      const std::string named =
          std::meta::has_identifier(parameter)
              ? "the parameter " + owned_text(std::meta::identifier_of(parameter))
              : std::string{"a parameter"};
      return static_text_of("mcp::Server::add(): " + named + " of " + function +
                            " is supplied by the server, and mcp::completes "
                            "completes only what a client gives");
    }
  }
  std::string text;
  [&]<std::size_t... Index>(std::index_sequence<Index...> /*unused*/) {
    (
        [&] {
          const std::string reason =
              field_completion_problem<Function, Kind, Arguments, Index, Object>();
          if (text.empty() && !reason.empty()) {
            text = "mcp::Server::add(): the parameter " +
                   owned_text(scrydantic::fields_v<Arguments>[Index].key) + " of " +
                   function + " " + reason;
          }
        }(),
        ...);
  }(std::make_index_sequence<scrydantic::fields_v<Arguments>.size()>{});
  return text.empty() ? std::string_view{} : static_text_of(text);
}

// Suggests the names of an enum's enumerators that begin with what has been
// typed, ignoring case.
[[nodiscard]] Completion enumerators_from(std::span<const std::string_view> names,
                                          std::string_view typed);

// Adds the provider of the field at `Index` of `Arguments`, the argument object
// of `Function`, if a request can complete it and it has one: its
// mcp::completes, called on `object` for a member function, or else the
// enumerators of a scoped enum.
template <std::meta::info Function, completing Kind, typename Arguments,
          std::size_t Index, typename Object>
void add_completion(CompletionProviders& providers,
                    const std::shared_ptr<Object>& object) {
  constexpr std::meta::info member = scrydantic::field_members_v<Arguments>[Index];
  using Value = typename unwrapped<typename[:std::meta::type_of(member):]>::type;
  std::string key{scrydantic::fields_v<Arguments>[Index].key};
  if constexpr (!is_completed<Function, Kind, Arguments, Index>()) {
    return;
  } else if constexpr (completes_of(member).size() == 1) {
    constexpr std::meta::info note = completes_of(member)[0];
    using Note = typename[:std::meta::type_of(note):];
    static constexpr Note annotation = std::meta::extract<Note>(note);
    if constexpr (std::is_member_pointer_v<decltype(Note::provider)>) {
      providers.emplace(std::move(key), [object](const Context& context,
                                                 const CompletionRequest& request) {
        return call_provider(annotation.provider, context, request, *object);
      });
    } else {
      providers.emplace(std::move(key),
                        [](const Context& context, const CompletionRequest& request) {
                          return call_provider(annotation.provider, context, request);
                        });
    }
  } else if constexpr (std::is_scoped_enum_v<Value>) {
    providers.emplace(std::move(key),
                      [](const Context& /*unused*/,
                         const CompletionRequest& request) -> Result<Completion> {
                        return enumerators_from(scrydantic::enumerators_v<Value>,
                                                request.value);
                      });
  }
}

// The providers of the fields of `Arguments`, the argument object of
// `Function`, by key, once completion_diagnostic() has admitted them.
template <std::meta::info Function, completing Kind, typename Arguments,
          typename Object>
CompletionProviders completions_of(const std::shared_ptr<Object>& object) {
  CompletionProviders providers;
  [&]<std::size_t... Index>(std::index_sequence<Index...> /*unused*/) {
    (add_completion<Function, Kind, Arguments, Index, Object>(providers, object), ...);
  }(std::make_index_sequence<scrydantic::fields_v<Arguments>.size()>{});
  return providers;
}

// Binds a resource function, called on `object` for a member of a toolbox, or
// without one when `Object` is void.
template <std::meta::info Function, typename Binding, typename Object = void>
BoundResource bind_resource(std::shared_ptr<Object> object = {}) {
  static constexpr resource annotation = annotation_of<resource>(Function);
  constexpr std::string_view member = member_diagnostic<Function, Object>();
  static_assert(member.empty(), member);
  using Arguments = scrydantic::arguments_t<Function, Context, Binding>;
  static_assert(resource_problem<Arguments>(annotation.uri.view()).empty(),
                std::string_view{resource_problem<Arguments>(annotation.uri.view())});
  constexpr std::string_view completion =
      completion_diagnostic<Function, completing::resource, Arguments, Object>();
  static_assert(completion.empty(), completion);
  if constexpr (!member.empty() || !completion.empty()) {
    return {};
  } else {
    CompletionProviders completions =
        completions_of<Function, completing::resource, Arguments>(object);
    return {
        .uri = std::string{annotation.uri.view()},
        .is_template = is_uri_template(annotation.uri.view()),
        .name = std::string{name_or(annotation.name.view(), Function)},
        .title = std::string{annotation.title.view()},
        .description = std::string{annotation.description.view()},
        .mime_type = std::string{annotation.mime_type.view()},
        .read = [object = std::move(object)](const Context& context,
                                             const std::string_view uri,
                                             const scrydantic::JsonView& variables)
            -> Result<std::vector<ResourceContents>> {
          Result<Arguments> arguments =
              scrydantic::decode<Arguments>(variables, from_text);
          if (!arguments) {
            return std::unexpected(std::move(arguments).error());
          }
          auto called = call_bound<Function, Binding>(object.get(), context,
                                                      std::move(*arguments));
          if (!called) {
            return std::unexpected(std::move(called).error());
          }
          return resource_contents(uri, annotation.mime_type.view(),
                                   std::move(*called));
        },
        .completions = std::move(completions),
    };
  }
}

// The positions in fields_v<Arguments> of the fields, in the order their
// members are declared: a function's parameters, in their order.
template <typename Arguments> consteval std::vector<std::size_t> declaration_order() {
  std::vector<std::size_t> order;
  for (const std::meta::info member : std::meta::nonstatic_data_members_of(
           ^^Arguments, std::meta::access_context::unchecked())) {
    std::size_t field = 0;
    for (const std::meta::info candidate : scrydantic::field_members_v<Arguments>) {
      if (candidate == member) {
        order.push_back(field);
      }
      ++field;
    }
  }
  return order;
}

// Binds a prompt function, called on `object` for a member of a toolbox, or
// without one when `Object` is void.
template <std::meta::info Function, typename Binding, typename Object = void>
BoundPrompt bind_prompt(std::shared_ptr<Object> object = {}) {
  static constexpr prompt annotation = annotation_of<prompt>(Function);
  constexpr std::string_view member = member_diagnostic<Function, Object>();
  static_assert(member.empty(), member);
  using Arguments = scrydantic::arguments_t<Function, Context, Binding>;
  constexpr std::string_view completion =
      completion_diagnostic<Function, completing::prompt, Arguments, Object>();
  static_assert(completion.empty(), completion);
  if constexpr (!member.empty() || !completion.empty()) {
    return {};
  } else {
    CompletionProviders completions =
        completions_of<Function, completing::prompt, Arguments>(object);
    BoundPrompt bound{
        .name = std::string{name_or(annotation.name.view(), Function)},
        .title = std::string{annotation.title.view()},
        .description = std::string{annotation.description.view()},
        .arguments = {},
        .get = [object = std::move(object)](const Context& context,
                                            const scrydantic::JsonView& arguments)
            -> Result<std::vector<PromptMessage>> {
          Result<Arguments> decoded =
              scrydantic::decode<Arguments>(arguments, from_text);
          if (!decoded) {
            return std::unexpected(std::move(decoded).error());
          }
          auto called =
              call_bound<Function, Binding>(object.get(), context, std::move(*decoded));
          if (!called) {
            return std::unexpected(std::move(called).error());
          }
          return prompt_messages(std::move(*called));
        },
        .completions = std::move(completions),
    };
    static constexpr std::span<const std::size_t> order =
        std::define_static_array(declaration_order<Arguments>());
    for (const std::size_t position : order) {
      const scrydantic::FieldDescriptor& field =
          scrydantic::fields_v<Arguments>[position];
      bound.arguments.push_back({.name = std::string{field.key},
                                 .description = std::string{field.description},
                                 .required = field.required});
    }
    return bound;
  }
}

// One annotated function and how its parameters read where it was bound.
template <std::meta::info Function, typename Binding> struct entry {};
template <typename... Entries> struct entries {};

// The class of a toolbox of type `type`, without cv-qualifiers, or the null
// reflection when `type` is not a complete class.
consteval std::meta::info toolbox_class(const std::meta::info type) {
  if (!std::meta::is_type(type)) {
    return {};
  }
  const std::meta::info plain = std::meta::dealias(std::meta::remove_cv(type));
  return std::meta::is_class_type(plain) && std::meta::is_complete_type(plain)
             ? plain
             : std::meta::info{};
}

// The functions of `entity` that carry `annotation`: those of a namespace or a
// toolbox class, in declaration order, or the one function, if it carries it.
consteval std::vector<std::meta::info> marked(const std::meta::info entity,
                                              const std::meta::info annotation) {
  if (std::meta::is_namespace(entity)) {
    return scrydantic::annotated_functions_of(entity, annotation);
  }
  if (const std::meta::info toolbox = toolbox_class(entity);
      toolbox != std::meta::info{}) {
    return scrydantic::annotated_functions_of(toolbox, annotation);
  }
  if (std::meta::is_function(entity) &&
      !std::meta::annotations_of_with_type(entity, annotation).empty()) {
    return {entity};
  }
  return {};
}

// Reflects the entries for the functions of `entity` that carry `annotation`,
// with their parameters as the declarations before this point give them.
consteval std::meta::info entries_of(const std::meta::info entity,
                                     const std::meta::info annotation) {
  std::vector<std::meta::info> found;
  for (const std::meta::info function : marked(entity, annotation)) {
    found.push_back(std::meta::substitute(
        ^^entry, {
                     std::meta::reflect_constant(function),
                     scrydantic::binding_of(function, ^^Context)}));
  }
  return std::meta::substitute(^^entries, found);
}

// Binds the resources of `entries`, called on `object` for the members of a
// toolbox, or without one when `Object` is void.
template <typename Object = void, std::meta::info... Functions, typename... Bindings>
std::vector<BoundResource>
bind_resources(entries<entry<Functions, Bindings>...> /*unused*/,
               const std::shared_ptr<Object>& object = {}) {
  return {bind_resource<Functions, Bindings, Object>(object)...};
}

// Binds the prompts of `entries`, as bind_resources() binds resources.
template <typename Object = void, std::meta::info... Functions, typename... Bindings>
std::vector<BoundPrompt> bind_prompts(entries<entry<Functions, Bindings>...> /*unused*/,
                                      const std::shared_ptr<Object>& object = {}) {
  return {bind_prompt<Functions, Bindings, Object>(object)...};
}

} // namespace detail

} // namespace mcp
