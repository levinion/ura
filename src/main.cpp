#include "cli/cli.hpp"
#include "core/app.hpp"
#include "core/log.hpp"

#include <cstdint>
#include <iostream>
#include <print>
#include <string>
#include <vector>

#include <hierro/core/app.hpp>

#include "core/wlr_headers.hpp"

int main(int argc, char** argv) {
  auto invocation = ura::cli::parse(argc, argv);
  if (!invocation.error.empty()) {
    std::cerr << "ura: " << invocation.error << '\n';
    std::cerr << invocation.help_output;
    return 1;
  }

  if (invocation.version) {
    std::println("Ura {}", URA_PROJECT_VERSION);
    return 0;
  }

  if (invocation.help || invocation.command == "help") {
    std::cout << invocation.help_output;
    return 0;
  }

  if (!invocation.command.empty())
    return ura::cli::run(invocation.command, invocation.args);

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
