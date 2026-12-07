#include "azri/workspace.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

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

namespace azri {

namespace fs = std::filesystem;

namespace workspace_detail {

// One version of one file. `items` exists whenever the file lexes and parses,
// also when a later stage reported an error, so a staged file with a type error
// still has an outline. `checked` holds the full check; when the file does not
// parse it holds only the lex and parse diagnostics.
struct FileState {
    std::string hash;
    std::unique_ptr<SourceFile> source;  // on the heap: never moves while `checked` refers to it
    bool parses = false;
    std::vector<OutlineItem> items;
    CheckResult checked;
    std::optional<SymbolIndex> index;  // built by the first explain

    bool has_errors() const { return checked.has_errors(); }
};

}  // namespace workspace_detail

using workspace_detail::FileState;

struct Workspace::Entry : FileState {
    explicit Entry(FileState&& state) : FileState(std::move(state)) {}
};

namespace {

// [proposal] Bounds of one call: a larger file is refused, and `check` without a
// file refuses a tree with more `.azr` files.
constexpr std::uintmax_t kMaxFileBytes = 8u * 1024u * 1024u;
constexpr std::size_t kMaxCheckFiles = 10'000;

FileState analyze(const std::string& file, std::string text) {
    FileState state;
    state.hash = hash16(text);
    state.source = std::make_unique<SourceFile>(file, std::move(text));
    DiagnosticSink sink;
    const std::vector<Token> tokens = lex(*state.source, sink);
    const ast::File tree = parse(*state.source, tokens, sink);
    if (sink.has_errors()) {
        state.checked.diagnostics = sink.all();
        return state;
    }
    state.parses = true;
    state.items = outline(*state.source, tree);
    state.checked = check_source(*state.source);
    return state;
}

// "Workspace paths". A segment ending in `.` or a space is refused as well:
// Windows drops those characters, so `.. ` would name the parent there. So is a
// control byte (below 0x20, NUL included, or 0x7F): a NUL would cut the path
// short in the operating system, and no workspace file needs one.
bool valid_path(std::string_view path) {
    const auto control = [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return byte < 0x20 || byte == 0x7F;
    };
    if (!path.ends_with(".azr") || path.find_first_of("\\:") != std::string_view::npos ||
        std::any_of(path.begin(), path.end(), control)) {
        return false;
    }
    std::size_t start = 0;
    while (true) {
        const std::size_t slash = path.find('/', start);
        const std::string_view segment =
            path.substr(start, slash == std::string_view::npos ? slash : slash - start);
        if (segment.empty() || segment == "." || segment == ".." || segment.back() == '.' ||
            segment.back() == ' ') {
            return false;
        }
        if (slash == std::string_view::npos) {
            return true;
        }
        start = slash + 1;
    }
}

fs::path native(const fs::path& root, std::string_view file) {
    return root / fs::path(std::u8string(file.begin(), file.end()));
}

std::string generic(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

enum class DiskState { missing, present, too_large, unreadable };

struct Disk {
    DiskState state;
    std::string bytes;
};

// A path that does not resolve (the status lookup reports not found) or names no
// regular file is missing; any other error of the lookup makes it unreadable.
// `is_regular_file(path, error)` alone cannot tell them apart: it sets `error`
// for a path that does not exist as well.
Disk read_disk(const fs::path& path) {
    std::error_code error;
    const fs::file_status status = fs::status(path, error);
    if (status.type() == fs::file_type::not_found) {
        return {DiskState::missing, {}};
    }
    if (error) {
        return {DiskState::unreadable, {}};
    }
    if (!fs::is_regular_file(status)) {
        return {DiskState::missing, {}};
    }
    const std::uintmax_t size = fs::file_size(path, error);
    if (error) {
        return {DiskState::unreadable, {}};
    }
    if (size > kMaxFileBytes) {
        return {DiskState::too_large, {}};
    }
    std::ifstream in(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in.is_open() || in.bad()) {
        return {DiskState::unreadable, {}};
    }
    return {DiskState::present, std::move(bytes)};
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

std::string diagnostics_text(const FileState& state) {
    return render_text(*state.source, state.checked.diagnostics);
}

Reply refuse(const std::string& prefix, const std::string& reason,
             const std::string& details = {}) {
    return Reply{false, prefix + "refused: " + reason + "\n" + details};
}

std::string unknown_symbol(const FileState& state, std::string_view symbol) {
    std::string reason = "unknown symbol ";
    reason += symbol;
    if (const std::optional<std::string> nearest = suggest_address(state.items, symbol)) {
        reason += "; did you mean " + *nearest;
    }
    return reason;
}

// The outline line of every item of `now` that is new or whose text changed.
std::string changed_items(const FileState* old, const FileState& now) {
    std::string out;
    for (const OutlineItem& item : now.items) {
        const OutlineItem* before = old != nullptr ? find_item(old->items, item.address) : nullptr;
        if (before == nullptr || before->hash != item.hash) {
            out += outline_line(item);
            out += '\n';
        }
    }
    return out;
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
                      std::optional<std::string_view> lines) {
    const Loaded loaded = load(file, true);
    if (loaded.refusal) {
        return refuse(loaded.prefix, *loaded.refusal);
    }
    const FileState& state = *loaded.entry;
    if (symbol && lines) {
        return refuse(loaded.prefix, "give symbol or lines, not both");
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
    const auto entry = std::make_shared<Entry>(analyze(request.file, std::move(*formatted.text)));
    if (!entry->parses) {
        return refuse(loaded.prefix, "does not parse", diagnostics_text(*entry));
    }
    if (!transaction_ && entry->has_errors()) {
        return refuse(loaded.prefix, "has errors", diagnostics_text(*entry));
    }
    const std::string changed = changed_items(loaded.entry.get(), *entry);
    std::string status;
    if (transaction_) {
        const auto staged = transaction_->files.find(request.file);
        std::optional<std::string> base =
            staged != transaction_->files.end() ? staged->second.base : disk_hash(request.file);
        transaction_->files[request.file] = Staged{entry, std::move(base)};
        status = loaded.prefix + "staged\n";
    } else {
        // An auto-committed edit is a one-edit transaction by the default author.
        Transaction single{default_author_, std::nullopt, {}};
        single.files.emplace(request.file, Staged{entry, disk_hash(request.file)});
        const Reply committed = apply(single, loaded.prefix);
        if (!committed.ok) {
            return committed;
        }
        status = committed.text;
    }
    return Reply{true, status + changed + "file " + request.file + " " + entry->hash + "\n" +
                           diagnostics_text(*entry)};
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
// leaving every file byte-identical, when a staged file has an error or its file
// changed on disk since it was staged; otherwise it writes every staged file.
Reply Workspace::apply(const Transaction& transaction, std::string prefix) {
    std::vector<std::string> erroneous;
    std::vector<std::string> changed;
    std::string details;
    for (const auto& [file, staged] : transaction.files) {
        std::optional<std::string> refusal;
        prefix += sync(file, refusal);
        if (refusal) {
            return refuse(prefix, *refusal);
        }
        if (disk_hash(file) != staged.base) {
            changed.push_back(file);
        }
        if (staged.entry->has_errors()) {
            erroneous.push_back(file);
            details += diagnostics_text(*staged.entry);
        }
    }
    if (!erroneous.empty()) {
        return refuse(prefix, "errors in " + join(erroneous), details);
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
        fs::rename(pending[i].temporary, pending[i].target, error);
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
    std::string prefix;
    std::string body;
    std::size_t count = 0;
    std::size_t errors = 0;
    std::size_t warnings = 0;
    for (const std::string& file : files) {
        std::optional<std::string> refusal;
        prefix += sync(file, refusal);
        if (refusal) {
            return refuse(prefix, *refusal);
        }
        const std::shared_ptr<Entry> entry = view(file);
        if (!entry) {
            continue;
        }
        ++count;
        const std::vector<Diagnostic> found = with_receipt_warning(*entry, native(root_, file));
        for (const Diagnostic& diagnostic : found) {
            errors += diagnostic.severity == Severity::error ? 1 : 0;
            warnings += diagnostic.severity == Severity::warning ? 1 : 0;
        }
        body += render_text(*entry->source, found);
    }
    return Reply{true, prefix + body + std::to_string(count) + " files, " + std::to_string(errors) +
                           " errors, " + std::to_string(warnings) + " warnings\n"};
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
    const OutlineItem* item = find_item(entry.items, symbol);
    if (item == nullptr) {
        return refuse(loaded.prefix, unknown_symbol(entry, symbol));
    }
    if (!entry.index) {
        entry.index = build_index(*entry.source, *entry.checked.file, *entry.checked.resolved,
                                  *entry.checked.typed);
    }
    // Test blocks and the module line have no symbol entry: the outline line only.
    SymbolInfo bare;
    bare.address = item->address;
    const SymbolInfo* info = entry.index->find(item->address);
    return Reply{true, loaded.prefix + render_explain(*item, info != nullptr ? *info : bare)};
}

// "Run limits": run and test use the disk text, so a transaction refuses them.
// AZ-W0002 reads the file under the root; every report names the workspace path.
Reply Workspace::execute(Command command, std::string_view file,
                         std::span<const std::string_view> args) {
    const Loaded loaded =
        transaction_ ? Loaded{{}, "commit or roll back first", nullptr} : load(file, true);
    if (loaded.refusal) {
        return refuse(loaded.prefix, *loaded.refusal);
    }
    RunHooks hooks;
    hooks.step_limit = step_limit_;
    BoundedOutput out;  // kMaxRunOutputBytes each, so a print loop cannot flood a reply
    BoundedOutput err;
    const int code = run_command_with_receipt(command, *loaded.entry->source, native(root_, file),
                                              args, false, out.stream(), err.stream(), hooks);
    return Reply{true, loaded.prefix + "exit " + std::to_string(code) + "\n" + out.text() +
                           (err.empty() ? std::string() : "--- stderr\n" + err.text())};
}

}  // namespace azri
