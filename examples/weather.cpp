// A weather server. Every tool is a plain function or a member function of a
// shared object: its parameters are the tool's input schema, its return type
// is the output schema, and the annotations are the descriptions a model reads.
//
// Run it under any MCP client that starts a server as a subprocess, or by hand:
//
//   echo '{"jsonrpc":"2.0","id":1,"method":"tools/list","params":{"_meta":{
//     "io.modelcontextprotocol/protocolVersion":"2026-07-28",
//     "io.modelcontextprotocol/clientCapabilities":{}}}}' | tr -d '\n' |
//     ./mcp_weather_example
//
// Or serve it over Streamable HTTP at http://127.0.0.1:8000/mcp:
//
//   ./mcp_weather_example --http 8000

#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <expected>
#include <httplib.h>
#include <iostream>
#include <mcp/httplib.hpp>
#include <mcp/mcp.hpp>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace weather {

enum class Sky : std::uint8_t { clear, cloudy, rain };

struct Forecast {
  [[= mcp::description{"Degrees Celsius"}]] double temperature{};
  Sky sky{Sky::clear};
};

// A title and hints tell a host what a call does: this one changes nothing,
// and reaches beyond the server, as a real forecast would.
[[
  = mcp::tool{"Get the forecast for a city"},
  = mcp::tool_info{.title = "Forecast", .read_only = true, .open_world = true}
]] mcp::Result<Forecast>
    forecast([[= mcp::description{"City name"}]] std::string city,
             [[= mcp::range{.min = 1, .max = 7}]] std::int32_t days = 1) {
  if (city.empty()) {
    return mcp::fail("city must not be empty");
  }
  return Forecast{.temperature = 21.5 - days, .sky = days > 3 ? Sky::rain : Sky::clear};
}

[[
  = mcp::tool{"List the cities that have a forecast"},
  = mcp::tool_info{.title = "Cities", .read_only = true, .open_world = false}
]] std::vector<std::string>
    cities() {
  return {"Lima", "Oslo"};
}

[[
  = mcp::tool{"Download the archive for a city, reporting progress"},
  = mcp::tool_info{.title = "Download archive", .idempotent = true}
]] std::string download_archive(std::string city, mcp::Progress progress) {
  for (int step = 1; step <= 3; ++step) {
    progress.report(step, 3.0, "downloading");
  }
  return "archive of " + city + " is ready";
}

// Suggests the cities that have a forecast as a person types one: the
// completion of each parameter that names it with mcp::completes.
std::vector<std::string> city_names(const std::string_view typed) {
  std::vector<std::string> found;
  for (std::string& city : cities()) {
    if (city.starts_with(typed)) {
      found.push_back(std::move(city));
    }
  }
  return found;
}

struct Alert {
  std::string kind;
  [[= mcp::description{"Hours from now"}]] std::int32_t in_hours{};
};

// A resource template: `{city}` is the parameter of the same name.
[[= mcp::resource{.uri = "weather://{city}/alerts",
                  .description = "Storm alerts for a city",
                  .mime_type = "application/json"}]] mcp::Result<std::vector<Alert>>
    alerts([[= mcp::completes{city_names}]] std::string city) {
  if (city != "Lima" && city != "Oslo") {
    return mcp::fail("no alerts are kept for " + city);
  }
  return std::vector<Alert>{{.kind = city == "Oslo" ? "snow" : "fog", .in_hours = 6}};
}

[[= mcp::resource{.uri = "weather://about",
                  .description = "Where the forecasts come from"}]] std::string
    about() {
  return "Forecasts are made up for the example.";
}

[[= mcp::prompt{"Plan a trip around the weather"}]] std::string plan_trip(
    [[ = mcp::description{"Where to go"},
       = mcp::completes{city_names} ]] std::string city,
    [[= mcp::range{.min = 1, .max = 7}]] std::int32_t days = 3) {
  return "Plan " + std::to_string(days) + " days in " + city +
         ". Read the forecast first, and its alerts.";
}

[[
  = mcp::tool{"Watch a city for storm warnings for a number of seconds"},
  = mcp::tool_info{.title = "Watch for storms", .read_only = true}
]] std::string watch(std::string city,
                     [[= mcp::range{.min = 0, .max = 60}]] std::int32_t seconds,
                     std::stop_token stop) {
  // A call that the client cancels ends at once, and its result is not sent.
  std::mutex mutex;
  std::condition_variable_any changed;
  std::unique_lock lock{mutex};
  changed.wait_for(lock, stop, std::chrono::seconds{seconds}, [] { return false; });
  return "no storm warnings for " + city;
}

struct Confirm {
  [[= mcp::description{"Whether to make it the home city"}]] bool confirm{};
};

// A toolbox: its member functions share one object, so the home city that the
// tool sets is the one the resource reads.
class Home {
public:
  // Asks the person before it acts. Under 2026-07-28 the call runs again with
  // the answer; in a handshake session it waits for it.
  [[
    = mcp::tool{"Make a city the home city, once the person confirms"},
    = mcp::tool_info{.title = "Set home city", .idempotent = true, .open_world = false}
  ]] mcp::Result<std::string>
      set_home(std::string city, mcp::Elicitation ask) {
    mcp::Result<mcp::Answer<Confirm>> answer =
        ask.form<Confirm>("Make " + city + " the home city?");
    if (!answer) {
      return std::unexpected(answer.error());
    }
    if (answer->action != mcp::Action::accept || !answer->content->confirm) {
      return std::string{"the home city is unchanged"};
    }
    const std::scoped_lock lock{mutex_};
    city_ = city;
    return "the home city is now " + city;
  }

  [[= mcp::resource{
      .uri = "weather://home",
      .description = "The home city, empty until one is set"}]] std::string home() {
    const std::scoped_lock lock{mutex_};
    return city_;
  }

private:
  // Calls run side by side, so the state they share is guarded.
  std::mutex mutex_;
  std::string city_;
};

// A toolbox: its tools are member functions, and it keeps what they share,
// here the server, whose clients it tells of a change.
struct Alerts {
  const mcp::Server* server{};

  [[
    = mcp::tool{"Fetch the storm alerts for a city again"},
    = mcp::tool_info{.title = "Refresh alerts", .idempotent = true}
  ]] std::string refresh_alerts(std::string city) const {
    // The clients that subscribed to the alerts read them again.
    server->resource_updated("weather://" + city + "/alerts");
    return "the alerts for " + city + " are up to date";
  }
};

} // namespace weather

int main(const int argc, const char* const argv[]) {
  mcp::Server server{"weather", "1.0.0"};
  server.instructions("Forecasts for a few cities. Call cities first.");
  server.add<^^weather>();
  server.add(std::make_shared<weather::Home>());
  server.add(
      std::make_shared<const weather::Alerts>(weather::Alerts{.server = &server}));
  if (argc < 3 || std::string_view{argv[1]} != "--http") {
    return mcp::serve_stdio(server);
  }

  const std::string_view text{argv[2]};
  int port = 0;
  if (std::from_chars(text.data(), text.data() + text.size(), port).ec != std::errc{}) {
    std::cerr << "usage: mcp_weather_example [--http PORT]\n";
    return 2;
  }
  if (const mcp::Status status = server.status(); !status) {
    std::cerr << status.error().message << '\n';
    return 1;
  }
  mcp::HttpEndpoint endpoint{server};
  httplib::Server http;
  mcp::mount(http, "/mcp", endpoint);
  // Only this machine can reach the server, as the protocol advises.
  return http.listen("127.0.0.1", port) ? 0 : 1;
}
