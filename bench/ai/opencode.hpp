#pragma once

// The opencode driver of `azri_ai_bench run --opencode <path>` (Docs/measurements/
// 2026-12-07-p3.md, section "opencode driver"): the per-arm workspace config, the
// argv of a round and of the token export, and the Conversation that drives
// `opencode run`. Corpus, arms, messages, rounds and the run record are those of
// driver.hpp; only how the model is driven differs.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "driver.hpp"
#include "stream.hpp"

namespace azri::ai {

inline constexpr std::chrono::seconds export_limit{60};
inline constexpr std::chrono::seconds git_limit{60};
// <work>/<config_dir_name> is the empty XDG_CONFIG_HOME of every opencode child.
inline constexpr std::string_view config_dir_name = "opencode-config";

// `run` takes exactly one of --claude and --opencode: the usage error reason,
// or nullopt when exactly one is given.
std::optional<std::string> harness_choice_error(bool has_claude, bool has_opencode);

// An opencode model id `provider/model`: two or more parts joined by `/`, each
// part not empty and without `\`, `:` or `..` (each becomes part of a directory name).
bool valid_opencode_model(std::string_view id);

// The workspace opencode.json of an arm (compact JSON): permissions, and for
// azri-mcp the `azri` MCP server started as `<azri> mcp .`.
std::string opencode_json(Arm arm, const std::filesystem::path& azri);

// `git init -q` in the workspace (opencode's project root is the nearest git
// root, so external_directory: deny holds) and opencode.json. The reason on failure.
// `environment` is set for the git child only (the run's call-rule environment).
std::optional<std::string> prepare_opencode_workspace(const std::filesystem::path& workspace,
                                                      Arm arm, const std::filesystem::path& azri,
                                                      const Environment& environment = {});

// Creates an empty <work>/opencode-config and sets XDG_CONFIG_HOME to it in this
// process, so every child opencode sees no global MCP server. The reason on failure.
std::optional<std::string> isolate_opencode_config(const std::filesystem::path& work);

// <opencode> run --standalone --format json --model <m> [--session <id>]; the message goes on stdin.
std::vector<std::string> opencode_run_argv(const std::filesystem::path& opencode,
                                           std::string_view model, std::string_view session);
// <opencode> session export --standalone <id>
std::vector<std::string> opencode_export_argv(const std::filesystem::path& opencode,
                                              std::string_view session);

// `info.tokens` of an export; cumulative over the session.
struct SessionTokens {
    std::int64_t input = 0;
    std::int64_t output = 0;
    std::int64_t reasoning = 0;
    std::int64_t cache_read = 0;
    std::int64_t cache_write = 0;
};
// nullopt when `text` is not a JSON object with info.tokens; a missing count is 0.
std::optional<SessionTokens> read_export_tokens(std::string_view text);

// The usage of the round between two cumulative exports: input -> input,
// cache.write -> cache_creation, cache.read -> cache_read, output + reasoning -> output.
Usage usage_between(const SessionTokens& before, const SessionTokens& after);

// The conversation of one run; each round is one `opencode run` process in `workspace`.
// `environment` is set in each of those processes (and the token export), for this run only.
std::unique_ptr<Conversation> opencode_conversation(const std::filesystem::path& opencode,
                                                    std::string_view model,
                                                    const std::filesystem::path& workspace,
                                                    std::ostream& transcript,
                                                    DiagnosticCounts& diagnostics,
                                                    const Environment& environment = {});

}  // namespace azri::ai
