#include "cli/cli.hpp"
#include "core/app.hpp"
#include "core/log.hpp"

#include <cstdint>
#include <print>
#include <string>
#include <vector>

#include <cxxopts.hpp>
#include <hierro/core/app.hpp>

#include "core/wlr_headers.hpp"

int main(int argc, char** argv) {
  if (argc > 1 && !std::string(argv[1]).starts_with('-')) {
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc - 2));
    for (int i = 2; i < argc; ++i) args.emplace_back(argv[i]);
    return ura::cli::run(argv[1], args);
  }

  auto options = cxxopts::Options(
    "ura",
    "A highly customizable Wayland compositor driven by JavaScript"
  );

  options.add_options()(
    "v,version",
    "Show version information",
    cxxopts::value<bool>()->default_value("false")
  )("h,help", "Print help message");

  auto result = options.parse(argc, argv);

  if (result["version"].as<bool>()) {
    std::println("Ura {}", URA_PROJECT_VERSION);
    return 0;
  }

  if (result.contains("help")) {
    std::println("{}", ura::cli::help_text());
    std::println("{}", options.help());
    return 0;
  }

  hierro::App app;
  app.add_plugins(ura::DefaultPlugins {});
  auto status = app.run();
  if (!status) {
    ura::log::error(
      "ura failed: {}: {}",
      hierro::to_string(status.error().code),
      status.error().message
    );
    return 1;
  }

  return 0;
}
