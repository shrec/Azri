#include "azri/workspace.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>
#include <thread>

#include "azri/ast.hpp"
#include "azri/bounded_output.hpp"
#include "azri/diag.hpp"
#include "azri/driver.hpp"
#include "azri/format.hpp"
#include "azri/hash.hpp"
#include "azri/index.hpp"
#include "azri/json.hpp"
#include "azri/lexer.hpp"
#include "azri/outline.hpp"
#include "azri/parser.hpp"
#include "azri/receipts.hpp"
#include "azri/source.hpp"
#include "azri/token.hpp"
#include "azri/workspace_detail.hpp"

namespace azri {

namespace fs = std::filesystem;

using workspace_detail::analyze;
using workspace_detail::changed_items;
using workspace_detail::diagnostics_text;
using workspace_detail::Disk;
using workspace_detail::DiskState;
using workspace_detail::FileDiagnostics;
using workspace_detail::FileState;
using workspace_detail::GateResult;
using workspace_detail::kMaxFileBytes;
using workspace_detail::native;
using workspace_detail::read_disk;
using workspace_detail::refuse;
using workspace_detail::valid_path;

namespace {

// [proposal] `check` without a file refuses a tree with more `.azr` files.
constexpr std::size_t kMaxCheckFiles = 10'000;

std::string generic(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

bool write_bytes(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    return !out.fail();
}

std::string with_lf(std::string_view text) {
    std::string out(text);
    if (out.empty() || out.back() != '\n') {
        out += '\n';
    }
    return out;
}

std::string join(const std::vector<std::string>& parts) {
    std::string out;
    for (const std::string& part : parts) {
        out += out.empty() ? "" : ", ";
        out += part;
    }
    return out;
}

std::string unknown_symbol(const FileState& state, std::string_view symbol) {
    std::string reason = "unknown symbol ";
    reason += symbol;
    if (const std::optional<std::string> nearest = suggest_address(state.items, symbol)) {
        reason += "; did you mean " + *nearest;
    }
    return reason;
}

// The addresses of `items` that `other` lacks, or (`changed`) holds with another hash.
Json addresses(const std::vector<OutlineItem>& items, const std::vector<OutlineItem>& other,
               bool changed) {
    Json::Array out;
    for (const OutlineItem& item : items) {
        const OutlineItem* match = find_item(other, item.address);
        if (changed ? (match != nullptr && match->hash != item.hash) : match == nullptr) {
            out.push_back(Json::make_string(item.address));
        }
    }
    return Json::make_array(std::move(out));
}

// One `files` entry of a receipt, its diff appended to `diff`; `old` is null for a new file.
Json receipt_file(const std::string& file, const FileState* old, const FileState& now,
                  std::string& diff) {
    static const std::vector<OutlineItem> none;
    const std::vector<OutlineItem>& before = old ? old->items : none;
    diff += unified_diff(file, old ? old->source->text() : std::string_view(), now.source->text());
    return Json::make_object(
        {{"path", Json::make_string(file)},
         {"before", old != nullptr ? Json::make_string(old->hash) : Json::make_null()},
         {"after", Json::make_string(now.hash)},
         {"added", addresses(now.items, before, false)},
         {"changed", addresses(now.items, before, true)},
         {"removed", addresses(before, now.items, false)}});
}

// The diagnostics of `state` plus AZ-W0002 for the file on disk at `path`.
std::vector<Diagnostic> with_receipt_warning(const FileState& state, const fs::path& path) {
    std::vector<Diagnostic> all = state.checked.diagnostics;
    if (std::optional<Diagnostic> warning = receipt_warning(path)) {
        all.push_back(std::move(*warning));
    }
    return all;
}

// The file text after a `replace`, `insert_after` or `delete`, or why there is none.
struct Splice {
    std::optional<std::string> text;
    std::string reason;
    std::string details;
};

Splice splice(const FileState* old, const EditRequest& request) {
    if (old == nullptr) {
        return {std::nullopt, "no such file: " + request.file, {}};
    }
    if (!old->parses) {
        return {std::nullopt, request.file + " does not parse", diagnostics_text(*old)};
    }
    if (request.symbol.empty()) {
        return {std::nullopt, "symbol required", {}};
    }
    if (request.hash.empty()) {
        return {std::nullopt, "hash required", {}};
    }
    const OutlineItem* item = find_item(old->items, request.symbol);
    if (item == nullptr) {
        return {std::nullopt, unknown_symbol(*old, request.symbol), {}};
    }
    if (item->hash != request.hash) {
        return {std::nullopt, "stale: " + item->address + " changed",
                outline_line(*item) + "\n" + with_lf(old->source->slice(item->span))};
    }
    const std::string_view text = old->source->text();
    const std::string before(text.substr(0, item->span.start));
    const std::string after(text.substr(item->span.end));
    if (request.op == "replace") {
        return {before + request.text + after, {}, {}};
    }
    if (request.op == "insert_after") {
        return {std::string(text.substr(0, item->span.end)) + "\n\n" + request.text + after, {}, {}};
    }
    return {before + after, {}, {}};
}

// The canonical layout of `text`, or its lex and parse diagnostics.
struct Formatted {
    std::optional<std::string> text;
    std::string diagnostics;
};

Formatted format_candidate(const std::string& file, const std::string& text) {
    const SourceFile candidate(file, text);
    DiagnosticSink sink;
    const std::vector<Token> tokens = lex(candidate, sink);
    const ast::File tree = parse(candidate, tokens, sink);
    if (sink.has_errors()) {
        return {std::nullopt, render_text(candidate, sink.all())};
    }
    return {format_file(candidate, tree), {}};
}

std::optional<std::uint32_t> parse_number(std::string_view digits) {
    if (digits.empty() || digits.size() > 9) {
        return std::nullopt;
    }
    std::uint32_t value = 0;
    for (const char c : digits) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        value = value * 10 + static_cast<std::uint32_t>(c - '0');
    }
    return value;
}

// Lines end at LF; a CR before the LF is dropped; a last line without LF counts.
std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(start, end - start);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        lines.push_back(line);
        start = end + 1;
    }
    return lines;
}

Reply read_lines(const std::string& prefix, const FileState& state, std::string_view range) {
    const std::vector<std::string_view> lines = split_lines(state.source->text());
    const std::size_t dash = range.find('-');
    const std::optional<std::uint32_t> first =
        dash == std::string_view::npos ? std::nullopt : parse_number(range.substr(0, dash));
    const std::optional<std::uint32_t> last =
        dash == std::string_view::npos ? std::nullopt : parse_number(range.substr(dash + 1));
    if (!first || !last || *first < 1 || *last < *first || *last > lines.size()) {
        return refuse(prefix, "invalid lines: " + std::string(range));
    }
    std::string out =
        prefix + state.source->path() + " " + state.hash + " " + std::string(range) + "\n";
    for (std::uint32_t line = *first; line <= *last; ++line) {
        out += lines[line - 1];
        out += '\n';
    }
    return Reply{true, std::move(out)};
}

// Renames `from` over `to`, retrying a refused rename. On Windows another
// process (an antivirus scan, the search indexer, a concurrent reader) can hold
// the target open for a moment without FILE_SHARE_DELETE, and the rename then
// fails with access denied although nothing is wrong. The retry waits 10 ms
// before the first repeat and doubles the wait each time: 10 + 20 + ... + 320 ms
// = 630 ms of sleep at most (the next wait, 640 ms, would pass 1 s). A permanent
// failure, such as a directory standing at the target, still fails, only after
// that bounded wait. `error` holds the last attempt's error.
void rename_with_retry(const fs::path& from, const fs::path& to, std::error_code& error) {
    constexpr std::chrono::milliseconds kFirstWait{10};
    constexpr std::chrono::milliseconds kTotalWait{1000};
    std::chrono::milliseconds wait = kFirstWait;
    std::chrono::milliseconds slept{0};
    fs::rename(from, to, error);
    while (error && slept + wait <= kTotalWait) {
        std::this_thread::sleep_for(wait);
        slept += wait;
        wait *= 2;
        fs::rename(from, to, error);
    }
}

// Returns `target` to its state before the commit: the `previous` bytes written
// via `temporary` and renamed over it, or no file when the commit created it.
bool restore(const fs::path& target, const fs::path& temporary,
             std::optional<std::string_view> previous) {
    std::error_code error;
    if (!previous) {
        fs::remove(target, error);
        return !error;
    }
    if (write_bytes(temporary, *previous)) {
        fs::rename(temporary, target, error);
        if (!error) {
            return true;
        }
    }
    std::error_code ignored;
    if (fs::is_regular_file(temporary, ignored)) {
        fs::remove(temporary, ignored);
    }
    return false;
}

}  // namespace

// "Out-of-band changes": hashes the bytes on disk and reloads the cache entry
// when they differ. Returns `reloaded <file>` when a cached version was replaced
// or dropped.
std::string Workspace::sync(const std::string& file, std::optional<std::string>& refusal) {
    Disk disk = read_disk(native(root_, file));
    const auto cached = cache_.find(file);
    if (disk.state == DiskState::too_large) {
        refusal = file + " is larger than " + std::to_string(kMaxFileBytes) + " bytes";
        return {};
    }
    if (disk.state == DiskState::unreadable) {
        refusal = "cannot read " + file;
        return {};
    }
    if (disk.state == DiskState::missing) {
        modules_.erase({file, true});  // a file that is gone keeps no module result
        modules_.erase({file, false});
        if (cached == cache_.end()) {
            return {};
        }
        cache_.erase(cached);
        return "reloaded " + file + "\n";
    }
    if (cached != cache_.end() && cached->second->hash == hash16(disk.bytes)) {
        return {};
    }
    const bool reloaded = cached != cache_.end();
    cache_[file] = std::make_shared<Entry>(analyze(file, std::move(disk.bytes)));
    return reloaded ? "reloaded " + file + "\n" : std::string();
}

// The staged version during a transaction, else the disk version.
std::shared_ptr<Workspace::Entry> Workspace::view(const std::string& file) const {
    if (transaction_) {
        const auto staged = transaction_->files.find(file);
        if (staged != transaction_->files.end()) {
            return staged->second.entry;
        }
    }
    const auto cached = cache_.find(file);
    return cached == cache_.end() ? nullptr : cached->second;
}

std::optional<std::string> Workspace::disk_hash(const std::string& file) const {
    const auto cached = cache_.find(file);
    if (cached == cache_.end()) {
        return std::nullopt;
    }
    return cached->second->hash;
}

Workspace::Loaded Workspace::load(std::string_view file, bool must_exist) {
    Loaded loaded;
    if (!valid_path(file)) {
        loaded.refusal = "invalid path: " + std::string(file);
        return loaded;
    }
    const std::string name(file);
    loaded.prefix = sync(name, loaded.refusal);
    if (!loaded.refusal) {
        loaded.entry = view(name);
        if (must_exist && !loaded.entry) {
            loaded.refusal = "no such file: " + name;
        }
    }
    return loaded;
}

Reply Workspace::read(std::string_view file, std::optional<std::string_view> symbol,
                      std::optional<std::string_view> lines, std::optional<std::string_view> view) {
    const Loaded loaded = load(file, true);
    if (loaded.refusal) {
        return refuse(loaded.prefix, *loaded.refusal);
    }
    const FileState& state = *loaded.entry;
    if (symbol && lines) {
        return refuse(loaded.prefix, "give symbol or lines, not both");
    }
    if (view) {
        if (symbol || lines) {
            return refuse(loaded.prefix, "give view without symbol and lines");
        }
        if (*view != "pub") {
            return refuse(loaded.prefix, "unknown view " + std::string(*view));
        }
        return Reply{true, loaded.prefix + workspace_detail::pub_view_text(state)};
    }
    if (lines) {
        return read_lines(loaded.prefix, state, *lines);
    }
    if (!symbol) {
        // A file that does not parse has no items: its header, then why.
        std::string text = loaded.prefix + render_outline(*state.source, state.items);
        if (!state.parses) {
            text += diagnostics_text(state);
        }
        return Reply{true, std::move(text)};
    }
    if (!state.parses) {
        return refuse(loaded.prefix, std::string(file) + " does not parse", diagnostics_text(state));
    }
    const OutlineItem* item = find_item(state.items, *symbol);
    if (item == nullptr) {
        return refuse(loaded.prefix, unknown_symbol(state, *symbol));
    }
    return Reply{true, loaded.prefix + outline_line(*item) + "\n" +
                           with_lf(state.source->slice(item->span))};
}

Reply Workspace::edit(const EditRequest& request) {
    const std::string& op = request.op;
    if (op != "create" && op != "replace" && op != "insert_after" && op != "delete") {
        return refuse({}, "unknown op " + op);
    }
    const Loaded loaded = load(request.file);
    if (loaded.refusal) {
        return refuse(loaded.prefix, *loaded.refusal);
    }
    std::string text = request.text;
    if (op == "create" && loaded.entry) {
        return refuse(loaded.prefix, "file exists");
    }
    if (op != "create") {
        Splice spliced = splice(loaded.entry.get(), request);
        if (!spliced.text) {
            return refuse(loaded.prefix, spliced.reason, spliced.details);
        }
        text = std::move(*spliced.text);
    }
    // The edited file must lex and parse; it is stored in its canonical layout,
    // so layout (AZ-E0007) never fails an edit. One edit re-checks one file.
    Formatted formatted = format_candidate(request.file, text);
    if (!formatted.text) {
        return refuse(loaded.prefix, "does not parse", formatted.diagnostics);
    }
    const auto entry =
        std::make_shared<Entry>(analyze(request.file, std::move(*formatted.text)));
    if (!entry->parses) {
        return refuse(loaded.prefix, "does not parse", diagnostics_text(*entry));
    }
    // D6: outside a transaction the edit commits only when no file that reaches
    // it through `use` has an error; one-file workspaces see their own check only.
    std::string prefix = loaded.prefix;
    std::string diagnostics = diagnostics_text(*entry);
    if (!transaction_) {
        GateResult gated = gate({{request.file, entry}}, prefix);
        if (gated.refusal) {
            return refuse(prefix, *gated.refusal);
        }
        if (!gated.erroneous.empty()) {
            return refuse(prefix, "has errors", gated.erroneous_text);
        }
        if (!gated.broken.empty()) {
            return refuse(prefix, "breaks " + join(gated.broken), gated.broken_text);
        }
        diagnostics = gated.diagnostics[request.file];
    } else if (entry->module_root()) {
        diagnostics = program_diagnostics(request.file, {{request.file, entry}}, prefix);
    }
    const std::string changed = changed_items(loaded.entry.get(), *entry);
    const Reply stored = store(request.file, prefix, entry, !transaction_);
    if (!stored.ok) {
        return stored;
    }
    return Reply{true, stored.text + changed + "file " + request.file + " " + entry->hash + "\n" +
                           diagnostics};
}

// The one write path of an edit and of `skeleton`: stages `entry` in the open
// transaction (`staged`), else commits it alone as a one-edit transaction by the
// default author (`committed r<N>`, or the refusal of the commit). `gated`: the
// caller already ran the D6 gate on exactly this entry.
Reply Workspace::store(const std::string& file, const std::string& prefix,
                       const std::shared_ptr<Entry>& entry, bool gated) {
    if (transaction_) {
        const auto staged = transaction_->files.find(file);
        std::optional<std::string> base =
            staged != transaction_->files.end() ? staged->second.base : disk_hash(file);
        transaction_->files[file] = Staged{entry, std::move(base)};
        return Reply{true, prefix + "staged\n"};
    }
    Transaction single{default_author_, std::nullopt, {}};
    single.files.emplace(file, Staged{entry, disk_hash(file)});
    return apply(single, prefix, gated);
}

Reply Workspace::begin(std::string author, std::optional<std::string> task) {
    if (transaction_) {
        return refuse({}, "transaction open");
    }
    transaction_ = Transaction{author.empty() ? default_author_ : std::move(author), std::move(task), {}};
    return Reply{true, "begun\n"};
}

Reply Workspace::commit() {
    if (!transaction_) {
        return refuse({}, "no transaction");
    }
    if (transaction_->files.empty()) {
        return refuse({}, "nothing staged");
    }
    Reply reply = apply(*transaction_, {});
    if (reply.ok) {
        transaction_.reset();
    }
    return reply;
}

Reply Workspace::rollback() {
    if (!transaction_) {
        return refuse({}, "no transaction");
    }
    transaction_.reset();
    return Reply{true, "rolled back\n"};
}

// The one commit path, for `commit` and for an auto-committed edit. It refuses,
// leaving every file byte-identical, when a staged file has an error, a file
// that reaches a staged file through `use` has one (D6, `breaks <files>`), or a
// staged file changed on disk since it was staged; otherwise it writes every
// staged file. `gated`: edit already ran the gate on this one-file transaction.
Reply Workspace::apply(const Transaction& transaction, std::string prefix, bool gated) {
    std::vector<std::string> changed;
    Overlay staged_files;
    for (const auto& [file, staged] : transaction.files) {
        std::optional<std::string> refusal;
        prefix += sync(file, refusal);
        if (refusal) {
            return refuse(prefix, *refusal);
        }
        if (disk_hash(file) != staged.base) {
            changed.push_back(file);
        }
        staged_files.emplace(file, staged.entry);
    }
    if (!gated) {
        const GateResult result = gate(staged_files, prefix);
        if (result.refusal) {
            return refuse(prefix, *result.refusal);
        }
        if (!result.erroneous.empty()) {
            return refuse(prefix, "errors in " + join(result.erroneous), result.erroneous_text);
        }
        if (!result.broken.empty()) {
            return refuse(prefix, "breaks " + join(result.broken), result.broken_text);
        }
    }
    if (!changed.empty()) {
        return refuse(prefix, "changed on disk: " + join(changed));
    }
    if (const std::optional<std::string> failure = write_files(transaction)) {
        return refuse(prefix, *failure);
    }
    Json::Array files;
    std::string diff;
    for (const auto& [file, staged] : transaction.files) {
        const auto cached = cache_.find(file);
        files.push_back(receipt_file(file, cached != cache_.end() ? cached->second.get() : nullptr,
                                     *staged.entry, diff));
        cache_[file] = staged.entry;
    }
    const Json task = transaction.task ? Json::make_string(*transaction.task) : Json::make_null();
    std::string id;
    try {  // after the last rename only: a refused commit leaves receipts.jsonl untouched
        id = append_receipt(
            root_, Json::make_object({{"author", Json::make_string(transaction.author)},
                                      {"task", task},
                                      {"files", Json::make_array(std::move(files))},
                                      {"diff", Json::make_string(std::move(diff))}}));
    } catch (const std::exception& error) {  // the renames cannot be undone
        return Reply{true, prefix + "committed; receipt not written: " + error.what() + "\n"};
    }
    return Reply{true, prefix + "committed " + id + "\n"};
}

// Phase 1 writes every staged file to `<file>.azri-tmp`; phase 2 renames them
// and runs only when phase 1 wrote every file, so a write failure leaves every
// file unchanged. When rename i fails, files 0..i-1 get their pre-commit state
// back from the disk view and the other temporaries are discarded; a file that
// cannot be restored is named in the failure. Returns the failure, if any.
std::optional<std::string> Workspace::write_files(const Transaction& transaction) {
    struct Pending {
        fs::path target;
        fs::path temporary;
        const std::string* file;
        std::optional<std::string_view> previous;  // the disk bytes; none: no file before
    };
    std::vector<Pending> pending;
    const auto discard = [&pending](std::size_t from) {
        for (std::size_t i = from; i < pending.size(); ++i) {
            std::error_code ignored;
            if (fs::is_regular_file(pending[i].temporary, ignored)) {
                fs::remove(pending[i].temporary, ignored);
            }
        }
    };
    for (const auto& [file, staged] : transaction.files) {
        Pending next{native(root_, file), {}, &file, std::nullopt};
        next.temporary = next.target;
        next.temporary += ".azri-tmp";
        if (const auto cached = cache_.find(file); cached != cache_.end()) {
            next.previous = cached->second->source->text();
        }
        std::error_code ignored;
        fs::create_directories(next.target.parent_path(), ignored);
        pending.push_back(next);
        if (!write_bytes(next.temporary, staged.entry->source->text())) {
            discard(0);
            return "write failed: " + file;
        }
    }
    for (std::size_t i = 0; i < pending.size(); ++i) {
        std::error_code error;
        rename_with_retry(pending[i].temporary, pending[i].target, error);
        if (!error) {
            continue;
        }
        discard(i);
        std::vector<std::string> left;
        for (std::size_t j = 0; j < i; ++j) {
            if (!restore(pending[j].target, pending[j].temporary, pending[j].previous)) {
                left.push_back(*pending[j].file);
            }
        }
        std::string failure = "rename failed: " + *pending[i].file;
        if (!left.empty()) {
            failure += "; left changed: " + join(left);
        }
        return failure;
    }
    return std::nullopt;
}

Reply Workspace::check(std::optional<std::string_view> file) {
    if (!file) {
        return check_all();
    }
    const Loaded loaded = load(*file, true);
    if (loaded.refusal) {
        return refuse(loaded.prefix, *loaded.refusal);
    }
    if (loaded.entry->module_root()) {  // the program rooted at the file (M1-4)
        return check_program_reply(std::string(*file), loaded.prefix);
    }
    const std::vector<Diagnostic> found = with_receipt_warning(*loaded.entry, native(root_, *file));
    return Reply{true, loaded.prefix + (found.empty() ? std::string("ok\n")
                                                      : render_text(*loaded.entry->source, found))};
}

// Every `.azr` file under the root outside dot-directories (so never `.azri/`),
// plus the files created in the open transaction, in path order.
Reply Workspace::check_all() {
    std::vector<std::string> files;
    std::error_code error;
    fs::recursive_directory_iterator it(root_, fs::directory_options::skip_permission_denied,
                                        error);
    for (; !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        const fs::directory_entry& found = *it;
        std::error_code type_error;
        if (found.is_directory(type_error)) {
            if (generic(found.path().filename()).starts_with('.')) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!found.is_regular_file(type_error) || found.path().extension() != ".azr") {
            continue;
        }
        std::string relative = generic(found.path().lexically_relative(root_));
        if (!valid_path(relative)) {
            continue;
        }
        if (files.size() == kMaxCheckFiles) {
            return refuse({}, "more than " + std::to_string(kMaxCheckFiles) + " .azr files");
        }
        files.push_back(std::move(relative));
    }
    if (error) {
        return refuse({}, "cannot list " + generic(root_));
    }
    if (transaction_) {
        for (const auto& staged : transaction_->files) {
            files.push_back(staged.first);
        }
    }
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    // A file with `use` lines is checked as the root of its program (M1-4); each
    // diagnostic of a module is listed once, under the module's file.
    std::string prefix;
    std::map<std::string, FileDiagnostics> found;
    for (const std::string& file : files) {
        if (const std::optional<std::string> refusal = collect(file, {}, found, prefix)) {
            return refuse(prefix, *refusal);
        }
    }
    std::string body;
    std::size_t errors = 0;
    std::size_t warnings = 0;
    for (const auto& [file, checked] : found) {
        std::vector<Diagnostic> all = checked.diagnostics;
        if (std::optional<Diagnostic> warning = receipt_warning(native(root_, file))) {
            all.push_back(std::move(*warning));
        }
        for (const Diagnostic& diagnostic : all) {
            errors += diagnostic.severity == Severity::error ? 1 : 0;
            warnings += diagnostic.severity == Severity::warning ? 1 : 0;
        }
        body += render_text(*checked.state->source, all);
    }
    return Reply{true, prefix + body + std::to_string(found.size()) + " files, " +
                           std::to_string(errors) + " errors, " + std::to_string(warnings) +
                           " warnings\n"};
}

Reply Workspace::explain(std::string_view file, std::string_view symbol) {
    const Loaded loaded = load(file, true);
    if (loaded.refusal) {
        return refuse(loaded.prefix, *loaded.refusal);
    }
    Entry& entry = *loaded.entry;
    if (!entry.parses || entry.has_errors()) {
        return refuse(loaded.prefix, "explain needs a file without errors", diagnostics_text(entry));
    }
    // D9: `<kind> M.x` explains item `x` of the used module `M`, in its own file.
    if (std::optional<Reply> followed = explain_qualified(std::string(file), entry, symbol,
                                                          loaded.prefix)) {
        return std::move(*followed);
    }
    const OutlineItem* item = find_item(entry.items, symbol);
    if (item == nullptr) {
        return refuse(loaded.prefix, unknown_symbol(entry, symbol));
    }
    if (entry.module_root()) {  // its index comes from the check of its program
        return explain_in_program(std::string(file), loaded.prefix, entry, *item);
    }
    if (!entry.index) {
        entry.index = build_index(*entry.source, *entry.checked.file, *entry.checked.resolved,
                                  *entry.checked.typed);
    }
    // Test blocks and the module line have no symbol entry: the outline line only.
    SymbolInfo bare;
    bare.address = item->address;
    const SymbolInfo* info = entry.index->find(item->address);
    return Reply{true, loaded.prefix + render_explain(*item, info != nullptr ? *info : bare) +
                           used_lines(std::string(file), entry, *item, entry.checked.file.get())};
}

// "Run limits": run and test use the disk text, so a transaction refuses them.
// AZ-W0002 reads the file under the root; every report names the workspace path.
Reply Workspace::execute(Command command, std::string_view file,
                         std::span<const std::string_view> args, std::string_view stdin_text) {
    const Loaded loaded =
        transaction_ ? Loaded{{}, "commit or roll back first", nullptr} : load(file, true);
    if (loaded.refusal) {
        return refuse(loaded.prefix, *loaded.refusal);
    }
    RunHooks hooks;
    hooks.step_limit = step_limit_;
    // The run tool's `stdin` text is the program's whole standard input, never the
    // server's own stdin, which carries the protocol.
    hooks.read_stdin = [text = std::string(stdin_text)] { return std::optional<std::string>(text); };
    BoundedOutput out;  // kMaxRunOutputBytes each, so a print loop cannot flood a reply
    BoundedOutput err;
    const int code = run_command_with_receipt(command, *loaded.entry->source, native(root_, file),
                                              args, false, out.stream(), err.stream(), hooks);
    return Reply{true, loaded.prefix + "exit " + std::to_string(code) + "\n" + out.text() +
                           (err.empty() ? std::string() : "--- stderr\n" + err.text())};
}

}  // namespace azri
