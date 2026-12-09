// The opencode driver of the AI benchmark (opencode.hpp).

#include "opencode.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <system_error>
#include <utility>

#include "azri/json.hpp"
#include "files.hpp"
#include "process.hpp"

namespace azri::ai {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

constexpr std::size_t error_text_limit = 300;

// Denied in every arm: opencode's own search, task, web and browser tools, and
// every path outside the workspace.
constexpr std::array<std::string_view, 10> denied_keys{
    "glob",      "grep",      "list",     "task",     "todowrite",
    "websearch", "codesearch", "webfetch", "browser", "external_directory"};

std::int64_t count_field(const Json* object, std::string_view key) {
    const Json* value = object == nullptr ? nullptr : object->find(key);
    return value == nullptr ? 0 : value->as_int64().value_or(0);
}

// What the stdout of one `opencode run` shows.
struct Scan {
    std::int64_t turns = 0;
    RoundCounts counts;
    std::optional<std::string> error;  // the first line of type `error`
};

class OpencodeConversation final : public Conversation {
public:
    OpencodeConversation(fs::path opencode, std::string model, fs::path workspace,
                         std::ostream& transcript, DiagnosticCounts& diagnostics,
                         Environment environment)
        : opencode_(std::move(opencode)),
          model_(std::move(model)),
          workspace_(std::move(workspace)),
          transcript_(transcript),
          diagnostics_(diagnostics),
          environment_(std::move(environment)) {}

    RoundRead round(std::size_t number, std::string_view message,
                    Clock::time_point deadline) override {
        RoundRead read;
        const std::chrono::milliseconds left =
            std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
        // The message is on stdin and stdin is then closed; never a positional message.
        const ProcessResult run =
            run_process(opencode_run_argv(opencode_, model_, session_), workspace_, message,
                        std::max(left, std::chrono::milliseconds(1)), environment_);
        read.seconds = run.seconds;  // the process only, not the export below
        stderr_ = run.err;
        const Scan scan = take_output(run.out, number == 1);
        read.counts = scan.counts;
        if (run.timed_out) {
            read.end = RoundEnd::timed_out;  // run_process has killed the tree
            return read;
        }
        if (run.exit_code == -1) {
            read.failure = "opencode did not start";
        } else if (run.exit_code != 0) {
            read.failure = "opencode exited with code " + std::to_string(run.exit_code);
        } else if (scan.error) {
            read.failure = "opencode reported an error: " + *scan.error;
        } else if (session_.empty()) {
            read.failure = "opencode printed no sessionID in its first JSON line";
        } else {
            export_tokens(scan.turns, read);
        }
        return read;
    }

    void finish() override {}  // every round's process has ended

    std::string stderr_tail(std::size_t max_bytes) const override {
        return stderr_.substr(stderr_.size() - std::min(max_bytes, stderr_.size()));
    }

private:
    // Writes every stdout line to the transcript and counts what it shows. The
    // session id is the sessionID of the first JSON line of round 1.
    Scan take_output(std::string_view out, bool first_round) {
        Scan scan;
        bool seen_json = false;
        std::size_t begin = 0;
        while (begin < out.size()) {
            std::size_t end = out.find('\n', begin);
            if (end == std::string_view::npos) {
                end = out.size();
            }
            std::string_view line = out.substr(begin, end - begin);
            begin = end + 1;
            if (!line.empty() && line.back() == '\r') {
                line.remove_suffix(1);
            }
            transcript_ << line << '\n';
            const OpencodeLine parsed = read_opencode_line(line);
            if (first_round && !seen_json && parsed.json) {
                seen_json = true;
                session_ = parsed.session_id.value_or("");
            }
            scan.turns += parsed.step_start ? 1 : 0;
            scan.counts.self_tests += parsed.self_tests;
            scan.counts.denials += parsed.denials;
            if (parsed.is_error && !scan.error) {
                scan.error = cut(line, error_text_limit);
            }
            for (const std::string& text : parsed.tool_texts) {
                count_diagnostics(text, diagnostics_);
            }
        }
        transcript_.flush();
        return scan;
    }

    // The round's usage is the difference of two cumulative exports.
    void export_tokens(std::int64_t turns, RoundRead& read) {
        const ProcessResult exported = run_process(opencode_export_argv(opencode_, session_),
                                                   workspace_, {}, export_limit, environment_);
        stderr_ = exported.err;
        std::optional<SessionTokens> now;
        if (exported.timed_out) {
            read.failure = "opencode session export timed out";
        } else if (exported.exit_code != 0) {
            read.failure = "opencode session export exited with code " +
                           std::to_string(exported.exit_code);
        } else if (!(now = read_export_tokens(exported.out))) {
            read.failure = "opencode session export printed no info.tokens";
        }
        if (!now) {
            return;
        }
        read.usage = usage_between(tokens_, *now);
        read.usage.turns = turns;
        tokens_ = *now;
        read.end = RoundEnd::result;
    }

    fs::path opencode_;
    std::string model_;
    fs::path workspace_;
    std::ostream& transcript_;
    DiagnosticCounts& diagnostics_;
    Environment environment_;  // set in every process of the run (call-rule arms)
    std::string session_;
    SessionTokens tokens_;  // the last export: cumulative over the session
    std::string stderr_;    // of the last process that ran
};

}  // namespace

std::optional<std::string> harness_choice_error(bool has_claude, bool has_opencode) {
    if (has_claude && has_opencode) {
        return "run takes exactly one of --claude and --opencode, not both";
    }
    if (!has_claude && !has_opencode) {
        return "missing --claude or --opencode (run takes exactly one of them)";
    }
    return std::nullopt;
}

bool valid_opencode_model(std::string_view id) {
    std::size_t parts = 0;
    std::size_t begin = 0;
    while (true) {
        const std::size_t end = id.find('/', begin);
        const std::string_view part =
            id.substr(begin, end == std::string_view::npos ? std::string_view::npos : end - begin);
        if (part.empty() || part.find_first_of("\\:") != std::string_view::npos ||
            part.find("..") != std::string_view::npos) {
            return false;
        }
        ++parts;
        if (end == std::string_view::npos) {
            return parts >= 2;
        }
        begin = end + 1;
    }
}

std::string opencode_json(Arm arm, const fs::path& azri) {
    const bool mcp = is_mcp_arm(arm);
    const std::string files = mcp ? "deny" : "allow";  // azri-mcp and azri-skel have no file tools
    Json permission = Json::make_object();
    permission.set("edit", Json::make_string(files));
    permission.set("read", Json::make_string(files));
    for (const std::string_view key : denied_keys) {
        permission.set(std::string(key), Json::make_string("deny"));
    }
    Json bash = Json::make_object();
    bash.set("*", Json::make_string("deny"));
    bash.set("bash test.sh", Json::make_string("allow"));
    permission.set("bash", std::move(bash));
    Json root = Json::make_object();
    root.set("permission", std::move(permission));
    if (mcp) {
        Json command = Json::make_array();
        command.push_back(Json::make_string(path_utf8(azri)));
        command.push_back(Json::make_string("mcp"));
        command.push_back(Json::make_string("."));
        Json server = Json::make_object();
        server.set("type", Json::make_string("local"));
        server.set("command", std::move(command));
        server.set("enabled", Json::make_bool(true));
        Json servers = Json::make_object();
        servers.set("azri", std::move(server));
        root.set("mcp", std::move(servers));
    }
    return to_json(root);
}

std::optional<std::string> prepare_opencode_workspace(const fs::path& workspace, Arm arm,
                                                      const fs::path& azri,
                                                      const Environment& environment) {
    const ProcessResult git =
        run_process({"git", "init", "-q"}, workspace, {}, git_limit, environment);
    if (git.timed_out || git.exit_code != 0) {
        return "git init failed in the workspace (exit code " + std::to_string(git.exit_code) +
               "): " + cut(git.err, error_text_limit);
    }
    if (!write_file(workspace / "opencode.json", opencode_json(arm, azri))) {
        return "cannot write opencode.json into the workspace";
    }
    return std::nullopt;
}

std::optional<std::string> isolate_opencode_config(const fs::path& work) {
    const fs::path dir = work / utf8_path(config_dir_name);
    std::error_code error;
    fs::remove_all(dir, error);
    if (error) {
        return "cannot remove " + path_utf8(dir) + ": " + error.message();
    }
    fs::create_directories(dir, error);
    if (error) {
        return "cannot create " + path_utf8(dir) + ": " + error.message();
    }
    const std::string text = path_utf8(dir);
#ifdef _WIN32
    const bool set = _putenv_s("XDG_CONFIG_HOME", text.c_str()) == 0;
#else
    const bool set = setenv("XDG_CONFIG_HOME", text.c_str(), 1) == 0;
#endif
    if (!set) {
        return "cannot set XDG_CONFIG_HOME to " + text;
    }
    return std::nullopt;
}

std::vector<std::string> opencode_run_argv(const fs::path& opencode, std::string_view model,
                                           std::string_view session) {
    std::vector<std::string> argv{path_utf8(opencode), "run",     "--standalone",
                                  "--format",          "json",    "--model",
                                  std::string(model)};
    if (!session.empty()) {
        argv.emplace_back("--session");
        argv.emplace_back(session);
    }
    return argv;
}

std::vector<std::string> opencode_export_argv(const fs::path& opencode, std::string_view session) {
    return {path_utf8(opencode), "session", "export", "--standalone", std::string(session)};
}

std::optional<SessionTokens> read_export_tokens(std::string_view text) {
    const std::optional<Json> root = parse_json(text);
    const Json* info = root ? root->find("info") : nullptr;
    const Json* tokens = info == nullptr ? nullptr : info->find("tokens");
    if (tokens == nullptr || !tokens->is_object()) {
        return std::nullopt;
    }
    const Json* cache = tokens->find("cache");
    SessionTokens out;
    out.input = count_field(tokens, "input");
    out.output = count_field(tokens, "output");
    out.reasoning = count_field(tokens, "reasoning");
    out.cache_read = count_field(cache, "read");
    out.cache_write = count_field(cache, "write");
    return out;
}

Usage usage_between(const SessionTokens& before, const SessionTokens& after) {
    Usage usage;
    usage.input = after.input - before.input;
    usage.cache_creation = after.cache_write - before.cache_write;
    usage.cache_read = after.cache_read - before.cache_read;
    usage.output = (after.output + after.reasoning) - (before.output + before.reasoning);
    return usage;
}

std::unique_ptr<Conversation> opencode_conversation(const fs::path& opencode,
                                                    std::string_view model, const fs::path& workspace,
                                                    std::ostream& transcript,
                                                    DiagnosticCounts& diagnostics,
                                                    const Environment& environment) {
    return std::make_unique<OpencodeConversation>(opencode, std::string(model), workspace,
                                                  transcript, diagnostics, environment);
}

}  // namespace azri::ai
