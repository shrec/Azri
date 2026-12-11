#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "azri/cli.hpp"
#include "azri/mcp.hpp"
#include "azri/mcp_tools.hpp"
#include "azri/version.hpp"
#include "azri/workspace.hpp"

namespace {

constexpr int exit_usage = 2;  // reference §8.2

int mcp_error(const std::string& reason) {
    std::cerr << "azri: " << reason << "\nusage: azri mcp [<dir>]\n";
    return exit_usage;
}

// The workspace root: <dir> made absolute, or the current directory.
std::filesystem::path workspace_root(std::span<const std::string_view> args,
                                     std::error_code& error) {
    if (args.empty()) {
        return std::filesystem::current_path(error);
    }
    std::filesystem::path root =
        std::filesystem::absolute(std::filesystem::path(std::string(args.front())), error)
            .lexically_normal();
    if (!root.has_filename() && root.has_relative_path()) {
        root = root.parent_path();  // `dir/` names `dir`
    }
    return root;
}

// On Windows the C runtime turns LF into CRLF on output and drops CR on input;
// the stdio transport is LF-delimited, so both streams carry bytes unchanged.
bool binary_stdio() {
#ifdef _WIN32
    return _setmode(_fileno(stdin), _O_BINARY) != -1 && _setmode(_fileno(stdout), _O_BINARY) != -1;
#else
    return true;
#endif
}

// `azri mcp [<dir>]` (Docs/reference/azri-mcp.md): serves the workspace at <dir>
// on stdin and stdout until EOF. Only protocol messages reach stdout; an error
// before serving starts goes to stderr with exit code 2.
int serve(std::span<const std::string_view> args) {
    if (args.size() > 1) {
        return mcp_error("unexpected argument '" + std::string(args[1]) + "'");
    }
    std::error_code error;
    const std::filesystem::path root = workspace_root(args, error);
    if (error || !std::filesystem::is_directory(root, error)) {
        const std::string_view dir = args.empty() ? std::string_view(".") : args.front();
        return mcp_error("'" + std::string(dir) + "' is not a directory");
    }
    std::string infer_reason;
    const std::optional<azri::CheckOptions> options = azri::infer_options_from_environment(infer_reason);
    if (!options) {
        return mcp_error(infer_reason);  // AZRI_INFER (experiment C2) is not `off` or `on`
    }
    if (!binary_stdio()) {
        return mcp_error("cannot put stdin and stdout in binary mode");
    }
    azri::Workspace workspace(root);
    workspace.set_check_options(*options);
    return azri::serve_mcp(std::cin, std::cout, azri::mcp_tools(workspace),
                           azri::ServerInfo{"azri", std::string(azri::version)},
                           azri::mcp_on_initialize(workspace));
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string_view> args;
    for (int i = 1; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }
    if (!args.empty() && args.front() == "mcp") {
        return serve(std::span<const std::string_view>(args).subspan(1));
    }
    // The command line keeps the module graph cache (toolchain reference §8.6) and reads
    // AZRI_INFER (experiment C2); the cache is used only when that is unset or `off`.
    azri::CacheConfig cache;
    cache.enabled = true;
    return azri::run_cli(args, std::cout, std::cerr, std::getenv("AZRI_INFER"), cache);
}
