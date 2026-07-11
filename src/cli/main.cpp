#include <cstdio>
#include <exception>
#include <print>

#include <CLI/CLI.hpp>

namespace {

int NotImplemented(const char* subcommand) {
  std::println(stderr, "onyx {}: not implemented", subcommand);
  return 1;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    CLI::App app{"Onyx trading analysis platform"};
    app.require_subcommand(1);

    auto* fetch = app.add_subcommand("fetch", "Fetch market data into the local store");
    auto* scan = app.add_subcommand("scan", "Run the Stage 1-3 screening pipeline");
    auto* analyze = app.add_subcommand("analyze", "On-demand analysis for a single symbol");
    auto* report = app.add_subcommand("report", "Emit the markdown shortlist report");
    auto* serve = app.add_subcommand("serve", "Run the gRPC server over a Unix domain socket");

    fetch->callback([] { std::exit(NotImplemented("fetch")); });
    scan->callback([] { std::exit(NotImplemented("scan")); });
    analyze->callback([] { std::exit(NotImplemented("analyze")); });
    report->callback([] { std::exit(NotImplemented("report")); });
    serve->callback([] { std::exit(NotImplemented("serve")); });

    CLI11_PARSE(app, argc, argv);
    return 0;
  } catch (const std::exception& e) {
    std::fputs("onyx: ", stderr);
    std::fputs(e.what(), stderr);
    std::fputs("\n", stderr);
    return 1;
  }
}
