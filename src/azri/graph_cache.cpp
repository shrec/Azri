#include "azri/graph_cache.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "azri/build_id.hpp"
#include "azri/hash.hpp"
#include "azri/image_codec.hpp"
#include "azri/lower.hpp"
#include "azri/module_interface.hpp"

namespace azri {

namespace {

namespace fs = std::filesystem;

constexpr std::string_view graph_magic = "azri-graph 1";

// A cache file larger than this is ignored (bounded work); a program of more
// modules than this gets no cache.
constexpr std::uintmax_t max_cache_bytes = std::uintmax_t{1} << 28;
constexpr std::size_t max_graph_modules = 4096;

// One module of the graph file.
struct ModuleRecord {
    std::string name;
    std::string file;       // the file name in the root's directory
    std::string text_hash;  // hash16 of the file's bytes
    std::string pub_hash;   // hash16 of its `pub` interface text
    std::string key;        // hash16 of the text hash and the pub hashes of what it reaches
    std::vector<std::size_t> uses;
};

struct Graph {
    std::string build_id;
    std::string root_file;
    std::string image_hash;
    bool has_entry = false;
    std::vector<std::size_t> order;  // Program::order
    std::vector<ModuleRecord> modules;  // Program::modules order, the root first
};

// ---------------------------------------------------------------- graph text

std::vector<std::string_view> split(std::string_view text, char separator) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t at = text.find(separator, start);
        if (at == std::string_view::npos) {
            parts.push_back(text.substr(start));
            return parts;
        }
        parts.push_back(text.substr(start, at - start));
        start = at + 1;
    }
}

std::optional<std::size_t> parse_index(std::string_view text) {
    std::size_t value = 0;
    const char* end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, value);
    if (text.empty() || error != std::errc() || stop != end) {
        return std::nullopt;
    }
    return value;
}

// `-` is the empty list; every index is below `limit`.
std::optional<std::vector<std::size_t>> parse_indexes(std::string_view text, std::size_t limit) {
    std::vector<std::size_t> out;
    if (text == "-") {
        return out;
    }
    for (const std::string_view part : split(text, ',')) {
        const std::optional<std::size_t> index = parse_index(part);
        if (!index || *index >= limit) {
            return std::nullopt;
        }
        out.push_back(*index);
    }
    return out;
}

std::string join_indexes(const std::vector<std::size_t>& indexes) {
    if (indexes.empty()) {
        return "-";
    }
    std::string out;
    for (const std::size_t index : indexes) {
        out += (out.empty() ? "" : ",") + std::to_string(index);
    }
    return out;
}

std::string render_graph(const Graph& graph) {
    std::string out(graph_magic);
    out += '\n';
    out += "build\t" + graph.build_id + '\n';
    out += "root\t" + graph.root_file + '\n';
    out += "image\t" + graph.image_hash + '\n';
    out += std::string("entry\t") + (graph.has_entry ? "1" : "0") + '\n';
    out += "order\t" + join_indexes(graph.order) + '\n';
    for (const ModuleRecord& module : graph.modules) {
        out += "module\t" + module.name + '\t' + module.file + '\t' + module.text_hash + '\t' +
               module.pub_hash + '\t' + module.key + '\t' + join_indexes(module.uses) + '\n';
    }
    const std::string sum = hash16(out);
    out += "end\t" + sum + '\n';
    return out;
}

// The value of a `<key>\t<value>` line.
std::optional<std::string> header_value(std::string_view line, std::string_view key) {
    if (!line.starts_with(key) || line.size() <= key.size() || line[key.size()] != '\t') {
        return std::nullopt;
    }
    return std::string(line.substr(key.size() + 1));
}

bool is_hash(std::string_view text) {
    return text.size() == 16 && std::all_of(text.begin(), text.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

std::optional<ModuleRecord> parse_module_line(std::string_view line, std::size_t count) {
    const std::vector<std::string_view> fields = split(line, '\t');
    if (fields.size() != 7 || fields[0] != "module" || fields[1].empty() || fields[2].empty() ||
        !is_hash(fields[3]) || !is_hash(fields[4]) || !is_hash(fields[5])) {
        return std::nullopt;
    }
    std::optional<std::vector<std::size_t>> uses = parse_indexes(fields[6], count);
    if (!uses) {
        return std::nullopt;
    }
    return ModuleRecord{std::string(fields[1]), std::string(fields[2]), std::string(fields[3]),
                        std::string(fields[4]), std::string(fields[5]), std::move(*uses)};
}

// The whole graph file or nothing: the trailing hash, the header lines in order,
// and a consistent module table.
std::optional<Graph> parse_graph(std::string_view bytes) {
    const std::size_t cut = bytes.rfind("\nend\t");
    if (cut == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view body = bytes.substr(0, cut + 1);
    if (bytes.substr(cut + 1) != "end\t" + hash16(body) + "\n") {
        return std::nullopt;
    }
    std::vector<std::string_view> lines = split(body, '\n');
    lines.pop_back();  // the empty piece after the last LF
    if (lines.size() < 7 || lines[0] != graph_magic) {
        return std::nullopt;
    }
    Graph graph;
    const std::optional<std::string> build = header_value(lines[1], "build");
    const std::optional<std::string> root = header_value(lines[2], "root");
    const std::optional<std::string> image = header_value(lines[3], "image");
    const std::optional<std::string> entry = header_value(lines[4], "entry");
    const std::optional<std::string> order = header_value(lines[5], "order");
    if (!build || !root || !image || !entry || !order || !is_hash(*image) ||
        (*entry != "0" && *entry != "1")) {
        return std::nullopt;
    }
    const std::size_t count = lines.size() - 6;
    if (count > max_graph_modules) {
        return std::nullopt;
    }
    for (std::size_t i = 6; i < lines.size(); ++i) {
        std::optional<ModuleRecord> module = parse_module_line(lines[i], count);
        if (!module) {
            return std::nullopt;
        }
        graph.modules.push_back(std::move(*module));
    }
    std::optional<std::vector<std::size_t>> sequence = parse_indexes(*order, count);
    if (!sequence || sequence->size() != count || graph.modules[0].file != *root) {
        return std::nullopt;
    }
    std::vector<std::size_t> sorted = *sequence;
    std::sort(sorted.begin(), sorted.end());
    for (std::size_t i = 0; i < count; ++i) {
        if (sorted[i] != i) {
            return std::nullopt;  // not a permutation of the modules
        }
    }
    graph.build_id = *build;
    graph.root_file = *root;
    graph.image_hash = *image;
    graph.has_entry = *entry == "1";
    graph.order = std::move(*sequence);
    return graph;
}

// ---------------------------------------------------------------- files

fs::path cache_directory(const std::string& prefix) {
    return fs::path(prefix.empty() ? std::string(".") : prefix) / ".azri" / "cache";
}

std::optional<std::string> read_cache_file(const fs::path& path) {
    std::error_code error;
    const std::uintmax_t size = fs::file_size(path, error);
    if (error || size > max_cache_bytes) {
        return std::nullopt;
    }
    std::string text;
    if (read_source_file(path.string(), text)) {
        return std::nullopt;
    }
    return text;
}

std::string unique_suffix() {
    return std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
           std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()));
}

// The file is written beside its name and renamed into place, so a concurrent run
// reads the old file or the new one, never half of one.
bool write_atomic(const fs::path& target, const std::string& bytes) {
    fs::path temp = target;
    temp += ".tmp-" + unique_suffix();
    std::error_code ignored;
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out) {
            fs::remove(temp, ignored);
            return false;
        }
    }
    std::error_code error;
    fs::rename(temp, target, error);
    if (error) {
        fs::remove(temp, ignored);
        return false;
    }
    return true;
}

std::optional<Graph> read_graph(const std::string& prefix, const std::string& build_id) {
    const std::optional<std::string> bytes = read_cache_file(cache_directory(prefix) / "graph");
    if (!bytes) {
        return std::nullopt;
    }
    std::optional<Graph> graph = parse_graph(*bytes);
    if (!graph || graph->build_id != build_id) {
        return std::nullopt;
    }
    return graph;
}

// ---------------------------------------------------------------- warm run

// The image of the graph, whole: the file is there, its hash is the one the graph
// names, it decodes to a well formed module, and the module agrees with the graph
// (one source file per module but the root, an entry exactly when the graph says).
// Anything else is a damaged cache and the graph is not used either.
std::optional<ir::Module> read_image(const std::string& prefix, const Graph& graph) {
    const std::optional<std::string> bytes = read_cache_file(cache_directory(prefix) / "image");
    if (!bytes || hash16(*bytes) != graph.image_hash) {
        return std::nullopt;
    }
    std::optional<ir::Module> module = decode_image(*bytes);
    if (!module || module->files.size() != graph.modules.size() - 1 ||
        module->entry.has_value() != graph.has_entry) {
        return std::nullopt;
    }
    return module;
}

// The linked code of a program that nothing has changed in since the cache was
// written, or nothing. Reads every module file once (to hash it and to fill the
// texts the code reports locations in) and repeats the loader's file-name check;
// it lexes and parses nothing.
std::optional<ir::Module> load_warm(const SourceFile& root, const std::string& prefix,
                                    const Graph& graph, ir::Module module, CheckMode mode) {
    const std::size_t count = graph.modules.size();
    if (graph.root_file != root.path().substr(prefix.size()) ||
        graph.modules[0].text_hash != hash16(root.text()) ||
        (mode == CheckMode::run && !graph.has_entry)) {
        return std::nullopt;
    }
    if (count > 1) {
        const std::optional<std::vector<std::string>> listing = list_module_directory(prefix);
        if (!listing) {
            return std::nullopt;
        }
        for (std::size_t i = 1; i < count; ++i) {
            if (std::find(listing->begin(), listing->end(), graph.modules[i].file) ==
                listing->end()) {
                return std::nullopt;
            }
        }
    }
    std::vector<std::string> texts(count);
    for (std::size_t i = 1; i < count; ++i) {
        if (read_source_file(prefix + graph.modules[i].file, texts[i]) ||
            hash16(texts[i]) != graph.modules[i].text_hash) {
            return std::nullopt;
        }
    }
    module.path = root.path();
    module.text = std::string(root.text());
    std::size_t slot = 0;
    for (const std::size_t index : graph.order) {
        if (index != 0) {
            module.files[slot++] = ir::SourceText{prefix + graph.modules[index].file,
                                                  std::move(texts[index])};
        }
    }
    return module;
}

// ---------------------------------------------------------------- keys

// The key of module `index`: its text hash and the pub interface hash of every
// module it reaches through `use`, so a check of it is reused exactly while its
// text and what it can see of other modules (their `pub` items, also those a
// `pub` signature of a used module names) are unchanged.
std::string key_of(const Program& program, const std::vector<ModuleRecord>& records,
                   std::size_t index) {
    std::vector<bool> seen(records.size(), false);
    std::vector<std::size_t> stack{index};
    std::vector<std::string> reached;
    seen[index] = true;
    while (!stack.empty()) {
        const std::size_t current = stack.back();
        stack.pop_back();
        for (const std::size_t used : program.modules[current].uses) {
            if (used == no_module || seen[used]) {
                continue;
            }
            seen[used] = true;
            stack.push_back(used);
            reached.push_back(records[used].file + ":" + records[used].pub_hash);
        }
    }
    std::sort(reached.begin(), reached.end());
    std::string joined = records[index].text_hash;
    for (const std::string& entry : reached) {
        joined += '|' + entry;
    }
    return hash16(joined);
}

// The graph records of a loaded program without a load or syntax error.
std::vector<ModuleRecord> describe(const Program& program, const std::string& root_file) {
    std::vector<ModuleRecord> records(program.modules.size());
    for (std::size_t i = 0; i < records.size(); ++i) {
        const ProgramModule& module = program.modules[i];
        ModuleRecord& record = records[i];
        record.name = module.name;
        record.file = i == 0 ? root_file : module_file_name(module.name);
        record.text_hash = hash16(module.source->text());
        record.pub_hash = hash16(pub_interface_text(*module.source, *module.file));
        record.uses = module.uses;
    }
    for (std::size_t i = 0; i < records.size(); ++i) {
        records[i].key = key_of(program, records, i);
    }
    return records;
}

// Per module of `now`: its check is cached (a module of `prior` with the same file,
// text and key was found without a diagnostic).
std::vector<bool> verdicts(const std::vector<ModuleRecord>& now, const Graph& prior) {
    std::vector<bool> cached(now.size(), false);
    for (std::size_t i = 0; i < now.size(); ++i) {
        for (const ModuleRecord& old : prior.modules) {
            if (old.file == now[i].file) {
                cached[i] = old.text_hash == now[i].text_hash && old.key == now[i].key;
                break;
            }
        }
    }
    return cached;
}

// ---------------------------------------------------------------- cold run

bool no_diagnostics(const Program& program) {
    return std::all_of(program.modules.begin(), program.modules.end(),
                       [](const ProgramModule& module) { return module.diagnostics.empty(); });
}

bool plain_field(std::string_view text) {
    return !text.empty() && text.find_first_of("\t\r\n") == std::string_view::npos;
}

bool graph_fields_ok(const Graph& graph) {
    return graph.modules.size() <= max_graph_modules && plain_field(graph.root_file) &&
           std::all_of(graph.modules.begin(), graph.modules.end(), [](const ModuleRecord& module) {
               return plain_field(module.name) && plain_field(module.file);
           });
}

// Writes the image, then the graph that names it. False when the directory cannot
// be made or a file cannot be written: the run goes on without a cache.
bool write_cache(const std::string& prefix, const std::string& build_id, const Program& program,
                 const std::vector<ModuleRecord>& records, const std::string& root_file,
                 const ir::Module& module) {
    Graph graph;
    graph.build_id = build_id;
    graph.root_file = root_file;
    graph.has_entry = module.entry.has_value();
    graph.order = program.order;
    graph.modules = records;
    const std::string image = encode_image(module);
    graph.image_hash = hash16(image);
    if (!graph_fields_ok(graph) || !plain_field(build_id)) {
        return false;
    }
    const fs::path directory = cache_directory(prefix);
    std::error_code error;
    fs::create_directories(directory, error);
    std::error_code status;
    if (error || !fs::is_directory(directory, status)) {
        return false;
    }
    const fs::path ignore_file = directory.parent_path() / ".gitignore";
    if (!fs::exists(ignore_file, status)) {
        write_atomic(ignore_file, "*\n");  // a failure here costs nothing
    }
    return write_atomic(directory / "image", image) &&
           write_atomic(directory / "graph", render_graph(graph));
}

Build build_plain(const SourceFile& root, CheckMode mode, const CheckOptions& options,
                  bool want_module, CacheStats& stats) {
    Build build;
    build.program.emplace(check_program(root, mode, options));
    stats.parsed = build.program->modules.size();
    stats.checked = stats.parsed;
    if (want_module && !build.program->has_errors()) {
        build.module = lower_program(*build.program);
        stats.lowered = stats.parsed;
    }
    return build;
}

// The code of a program that checked clean; `check` asks for no code, so a lowering
// failure there only means no cache (the check itself already passed).
std::optional<ir::Module> lower_for_cache(const Program& program, bool required) {
    if (required) {
        return lower_program(program);
    }
    try {
        return lower_program(program);
    } catch (const std::logic_error&) {
        return std::nullopt;
    }
}

Build build_cold(const SourceFile& root, const std::string& prefix, const std::string& build_id,
                 CheckMode mode, const CheckOptions& options, const std::optional<Graph>& prior,
                 bool want_module, CacheStats& stats) {
    Build build;
    build.program.emplace(load_program(root));
    Program& program = *build.program;
    stats.parsed = program.modules.size();
    const std::string root_file = root.path().substr(prefix.size());
    std::vector<ModuleRecord> records;
    std::vector<bool> cached;
    if (!program.has_errors()) {
        records = describe(program, root_file);
        if (prior && prior->root_file == root_file) {
            cached = verdicts(records, *prior);
        }
    }
    CheckStats checks;
    check_program_cached(program, mode, cached, checks, options);
    stats.checked = checks.checked;
    stats.context = checks.context;
    if (program.has_errors()) {
        return build;
    }
    const bool clean = no_diagnostics(program);
    if (!want_module && !clean) {
        return build;
    }
    build.module = lower_for_cache(program, want_module);
    if (build.module) {
        stats.lowered = program.modules.size();
    }
    if (clean && build.module) {
        stats.written = write_cache(prefix, build_id, program, records, root_file, *build.module);
    }
    return build;
}

// The one rule of which runs use the cache: those with the default check options. A
// cache holds the verdict of the reference rule; under another rule (AZRI_INFER=on lets
// a non-`pub` fn omit `effects:`, which the reference rule reports as AZ-E0102) a hit
// would answer for the wrong rule and a written cache would hold a verdict of the wrong
// one, so such a run neither reads nor writes a cache.
bool uses_cache(const CheckOptions& options) {
    return options.infer == CheckOptions{}.infer;
}

}  // namespace

Build build_program(const SourceFile& root, CheckMode mode, const CheckOptions& options,
                    const CacheConfig& cache, bool want_module) {
    CacheStats local;
    CacheStats& stats = cache.stats != nullptr ? *cache.stats : local;
    stats = CacheStats{};
    if (!cache.enabled || !uses_cache(options)) {
        return build_plain(root, mode, options, want_module, stats);
    }
    const std::string prefix = module_directory_prefix(root.path());
    const std::string id = cache.build_id.empty() ? std::string(azri::build_id) : cache.build_id;
    std::optional<Graph> prior = read_graph(prefix, id);
    if (prior) {
        std::optional<ir::Module> image = read_image(prefix, *prior);
        if (!image) {
            prior.reset();  // a damaged cache is ignored whole
        } else if (std::optional<ir::Module> warm =
                       load_warm(root, prefix, *prior, std::move(*image), mode)) {
            stats.hit = true;
            Build build;
            build.module = std::move(warm);
            return build;
        }
    }
    return build_cold(root, prefix, id, mode, options, prior, want_module, stats);
}

}  // namespace azri
