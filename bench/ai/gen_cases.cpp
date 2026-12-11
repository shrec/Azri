// The gen-cases subcommand of azri_ai_bench (gen_cases.hpp).

#include "gen_cases.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "azri/json.hpp"
#include "cases.hpp"
#include "chains.hpp"
#include "commands.hpp"
#include "files.hpp"
#include "process.hpp"
#include "program.hpp"
#include "tasks.hpp"

namespace azri::ai {

namespace fs = std::filesystem;

namespace {

using azri::Json;

constexpr std::int64_t max_pool_value = 1000000000;
constexpr std::size_t line_limit = 200;  // bytes of an output line in a report
constexpr std::string_view generated_prefix = "gen-";

bool only_keys(const Json& object, std::initializer_list<std::string_view> keys) {
    return std::all_of(object.members().begin(), object.members().end(),
                       [&keys](const Json::Member& member) {
                           return std::find(keys.begin(), keys.end(), member.first) != keys.end();
                       });
}

// An optional integer member, which must lie in low..high; false when it does not.
bool read_int(const Json& object, std::string_view key, std::int64_t low, std::int64_t high,
              std::int64_t& value) {
    const Json* member = object.find(key);
    if (member == nullptr) {
        return true;
    }
    const std::optional<std::int64_t> number = member->as_int64();
    if (!number || *number < low || *number > high) {
        return false;
    }
    value = *number;
    return true;
}

std::optional<GenPool::Kind> kind_named(std::string_view name) {
    constexpr std::array<std::pair<std::string_view, GenPool::Kind>, 6> kinds{{
        {"range", GenPool::Kind::range},
        {"issued", GenPool::Kind::issued},
        {"saved", GenPool::Kind::saved},
        {"next_phase", GenPool::Kind::next_phase},
        {"clock", GenPool::Kind::clock},
        {"ahead", GenPool::Kind::ahead},
    }};
    for (const auto& [text, kind] : kinds) {
        if (text == name) {
            return kind;
        }
    }
    return std::nullopt;
}

std::optional<std::string> parse_pool(const Json& value, GenPool& pool) {
    if (value.is_array()) {
        for (const Json& item : value.items()) {
            const std::optional<std::string_view> word = item.as_string();
            if (!word || word->empty() || word->find(' ') != std::string_view::npos) {
                return std::string("a list holds non-empty words without spaces");
            }
            pool.items.emplace_back(*word);
        }
        if (pool.items.empty()) {
            return std::string("a list is empty");
        }
        return std::nullopt;
    }
    const Json* kind = value.find("kind");
    const std::optional<GenPool::Kind> named =
        kind != nullptr && kind->as_string() ? kind_named(*kind->as_string()) : std::nullopt;
    if (!named || !only_keys(value, {"kind", "min", "max"})) {
        return std::string(
            "must be a list of words or an object with a kind (range, issued, saved, next_phase, "
            "clock or ahead) and, for range, clock and ahead, min and max");
    }
    pool.kind = *named;
    if (*named == GenPool::Kind::range || *named == GenPool::Kind::clock ||
        *named == GenPool::Kind::ahead) {
        std::int64_t low = -1;
        std::int64_t high = -1;
        if (!read_int(value, "min", 0, max_pool_value, low) ||
            !read_int(value, "max", 0, max_pool_value, high) || low < 0 || low > high) {
            return std::string("needs integers 0 <= min <= max <= 1000000000");
        }
        pool.low = low;
        pool.high = high;
    }
    return std::nullopt;
}

// Fills `item.names` with the placeholders of its text.
std::optional<std::string> read_names(GenTemplate& item) {
    const std::string& text = item.text;
    for (std::size_t at = text.find_first_of("{}"); at != std::string::npos;
         at = text.find_first_of("{}", at)) {
        const std::size_t close = text[at] == '{' ? text.find('}', at + 1) : std::string::npos;
        if (close == std::string::npos || close == at + 1 || text.find('{', at + 1) < close) {
            return std::string("every { needs a name and a } after it, and every } a { before it");
        }
        item.names.push_back(text.substr(at + 1, close - at - 1));
        at = close + 1;
    }
    return std::nullopt;
}

std::optional<std::string> parse_template(const Json& value, GenTemplate& item) {
    const Json* text = value.find("text");
    if (!only_keys(value, {"text", "weight", "step", "issues_id", "effect"}) || text == nullptr ||
        !text->as_string() || text->as_string()->empty()) {
        return std::string(
            "must be an object with a text and, optionally, weight, step, issues_id and effect");
    }
    std::int64_t weight = 1;
    std::int64_t step = 0;
    if (!read_int(value, "weight", 1, 1000, weight) || !read_int(value, "step", 0, 1000, step)) {
        return std::string("weight is an integer 1 to 1000 and step an integer 0 to 1000");
    }
    const Json* flag = value.find("issues_id");
    const Json* effect = value.find("effect");
    if ((flag != nullptr && !flag->as_bool()) ||
        (effect != nullptr && (!effect->as_string() || (*effect->as_string() != "snapshot" &&
                                                         *effect->as_string() != "restore")))) {
        return std::string("issues_id is true or false, effect \"snapshot\" or \"restore\"");
    }
    item.text = std::string(*text->as_string());
    item.weight = static_cast<std::uint64_t>(weight);
    item.step = static_cast<std::size_t>(step);
    item.issues_id = flag != nullptr && *flag->as_bool();
    item.effect = effect != nullptr ? std::string(*effect->as_string()) : std::string();
    return read_names(item);
}

std::optional<std::string> read_sections(const Json& root, GenGrammar& grammar) {
    const Json* setup = root.find("setup");
    const Json* pools = root.find("pools");
    const Json* templates = root.find("templates");
    if (!only_keys(root, {"setup", "pools", "templates"}) || setup == nullptr ||
        !setup->is_array() || pools == nullptr || !pools->is_object() || templates == nullptr ||
        !templates->is_array() || templates->items().empty()) {
        return std::string(
            "must be an object with a setup list, a pools object and a non-empty templates list");
    }
    for (const Json& item : setup->items()) {
        const std::optional<std::string_view> line = item.as_string();
        if (!line || line->empty() || line->find('\n') != std::string_view::npos) {
            return std::string("setup holds non-empty one-line strings");
        }
        grammar.setup.emplace_back(*line);
    }
    for (const Json::Member& member : pools->members()) {
        GenPool pool;
        if (const std::optional<std::string> reason = parse_pool(member.second, pool)) {
            return "pool '" + member.first + "': " + *reason;
        }
        grammar.pools[member.first] = std::move(pool);
    }
    for (std::size_t index = 0; index < templates->items().size(); ++index) {
        const std::string label = "template " + std::to_string(index + 1) + ": ";
        GenTemplate item;
        if (const std::optional<std::string> reason =
                parse_template(templates->items()[index], item)) {
            return label + *reason;
        }
        for (const std::string& name : item.names) {
            const auto found = grammar.pools.find(name);
            if (found == grammar.pools.end()) {
                return label + "no pool named '" + name + "'";
            }
            if (found->second.kind == GenPool::Kind::next_phase &&
                !grammar.pools.contains("symbol")) {
                return label + "a next_phase pool needs a pool named 'symbol'";
            }
        }
        grammar.templates.push_back(std::move(item));
    }
    return std::nullopt;
}

std::vector<std::string> words_of(const std::string& line) {
    std::istringstream stream(line);
    return std::vector<std::string>(std::istream_iterator<std::string>(stream),
                                    std::istream_iterator<std::string>());
}

// The splitmix64 finalizer: a case's generator depends on its seed, step and index only.
std::uint64_t mix(std::uint64_t value) {
    value += 0x9E3779B97F4A7C15ULL;
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ULL;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBULL;
    return value ^ (value >> 31);
}

// The engine is std::mt19937_64, whose output the standard fixes exactly; the mapping to
// a range is the remainder below, not a library distribution (those differ between
// standard libraries).
class Rng {
public:
    explicit Rng(std::uint64_t seed) : engine_(seed) {}

    std::uint64_t below(std::uint64_t count) { return engine_() % count; }

    // An integer low..high, low <= high.
    std::int64_t between(std::int64_t low, std::int64_t high) {
        return low + static_cast<std::int64_t>(below(static_cast<std::uint64_t>(high - low) + 1));
    }

private:
    std::mt19937_64 engine_;
};

// What the generator knows of the exchange it writes for: the order ids issued, the
// clock and the phases, which a snapshot saves and a restore brings back.
struct Marks {
    std::size_t issued = 0;
    std::int64_t clock = 0;
    std::map<std::string, std::string> phases;
};

struct Model {
    Marks now;
    std::map<std::string, Marks> saved;
};

// The phases a legal `phase` command can move an instrument to; a repeated entry makes
// that move more likely.
std::vector<std::string_view> phase_moves(std::string_view phase) {
    if (phase == "continuous") {
        return {"halted", "halted", "auction", "auction", "closed"};
    }
    if (phase == "auction" || phase == "halted") {
        return {"continuous"};
    }
    return {"auction"};
}

class Expander {
public:
    Expander(const GenGrammar& grammar, Rng& rng, Model& model)
        : grammar_(grammar), rng_(rng), model_(model) {}

    // One command line of `item`: every placeholder drawn once, then its effects.
    std::string line(const GenTemplate& item) {
        chosen_.clear();
        std::string out;
        const std::string& text = item.text;
        std::size_t at = 0;
        while (at < text.size()) {
            const std::size_t open = text.find('{', at);
            if (open == std::string::npos) {
                out.append(text, at, std::string::npos);
                break;
            }
            out.append(text, at, open - at);
            const std::size_t close = text.find('}', open);
            out += value(text.substr(open + 1, close - open - 1));
            at = close + 1;
        }
        model_.now.issued += item.issues_id ? 1 : 0;
        const std::vector<std::string> words = words_of(out);
        if (!item.effect.empty() && words.size() > 1) {
            if (item.effect == "snapshot") {
                model_.saved[words[1]] = model_.now;
            } else if (const auto found = model_.saved.find(words[1]); found != model_.saved.end()) {
                model_.now = found->second;
            }
        }
        return out;
    }

private:
    const std::string& value(const std::string& name) {
        const auto found = chosen_.find(name);
        if (found != chosen_.end()) {
            return found->second;
        }
        std::string drawn = draw(grammar_.pools.at(name));
        return chosen_.emplace(name, std::move(drawn)).first->second;
    }

    std::string draw(const GenPool& pool) {
        switch (pool.kind) {
        case GenPool::Kind::list:
            return pool.items[rng_.below(pool.items.size())];
        case GenPool::Kind::range:
            return std::to_string(rng_.between(pool.low, pool.high));
        case GenPool::Kind::issued:
            return std::to_string(1 + rng_.below(model_.now.issued));
        case GenPool::Kind::saved: {
            auto found = model_.saved.begin();
            std::advance(found, static_cast<std::ptrdiff_t>(rng_.below(model_.saved.size())));
            return found->first;
        }
        case GenPool::Kind::next_phase: {
            std::string& phase = model_.now.phases[value("symbol")];
            const std::vector<std::string_view> moves = phase_moves(phase.empty() ? "closed" : phase);
            phase = std::string(moves[rng_.below(moves.size())]);
            return phase;
        }
        case GenPool::Kind::clock:
            model_.now.clock += rng_.between(pool.low, pool.high);
            return std::to_string(model_.now.clock);
        case GenPool::Kind::ahead:
            return std::to_string(model_.now.clock + rng_.between(pool.low, pool.high));
        }
        return {};
    }

    const GenGrammar& grammar_;
    Rng& rng_;
    Model& model_;
    std::map<std::string, std::string> chosen_;
};

// A template is used from its step on, and only while the pools it draws from have
// something to give: an issued order id, a saved snapshot.
bool eligible(const GenGrammar& grammar, const GenTemplate& item, const Model& model,
              std::size_t step) {
    if (item.step > step) {
        return false;
    }
    for (const std::string& name : item.names) {
        const GenPool::Kind kind = grammar.pools.at(name).kind;
        if ((kind == GenPool::Kind::issued && model.now.issued == 0) ||
            (kind == GenPool::Kind::saved && model.saved.empty())) {
            return false;
        }
    }
    return true;
}

std::string json_quoted(std::string_view text) {
    return azri::to_json(Json::make_string(std::string(text)));
}

// A case in the one-line form of the corpus's case files.
std::string case_json(const Case& item) {
    std::string text = "{\"name\": " + json_quoted(item.name) + ", \"args\": [";
    for (std::size_t at = 0; at < item.args.size(); ++at) {
        text += (at == 0 ? "" : ", ") + json_quoted(item.args[at]);
    }
    text += "], \"files\": {";
    for (std::size_t at = 0; at < item.files.size(); ++at) {
        text += (at == 0 ? "" : ", ") + json_quoted(item.files[at].first) + ": " +
                json_quoted(item.files[at].second);
    }
    return text + "}, \"stdout\": " + json_quoted(item.stdout_text) +
           ", \"exit\": " + std::to_string(item.exit_code) + "}";
}

// The pieces of `text` between LFs, the last one included (empty after a final LF).
std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> pieces;
    std::size_t at = 0;
    for (std::size_t end = text.find('\n'); end != std::string_view::npos;
         end = text.find('\n', at)) {
        pieces.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    pieces.push_back(text.substr(at));
    return pieces;
}

// The text of each case of a case file in the corpus's layout: a line `[`, one line
// `  {...},` per case (no comma after the last), a line `]`.
std::optional<std::vector<std::string>> case_lines(std::string_view text) {
    std::vector<std::string_view> lines = split_lines(text);
    lines.resize(lines.size() - (lines.back().empty() ? 1U : 0U));  // the piece after a final LF
    const std::size_t count = lines.size();
    if (count < 2 || lines[0] != "[" || lines[count - 1] != "]") {
        return std::nullopt;
    }
    std::vector<std::string> cases;
    for (std::size_t at = 1; at + 1 < count; ++at) {
        std::string_view line = lines[at];
        if (!line.starts_with("  {")) {
            return std::nullopt;
        }
        line.remove_prefix(2);
        line.remove_suffix(line.ends_with(',') ? 1 : 0);
        cases.emplace_back(line);
    }
    return cases;
}

std::string shown(const std::vector<std::string_view>& lines, std::size_t at) {
    return at < lines.size() ? cut(lines[at], line_limit) : std::string("<end of output>");
}

bool refuse(std::ostream& out, const fs::path& path, const std::string& reason) {
    out << "invalid " << display_path(path) << ": " << reason << '\n';
    return false;
}

}  // namespace

std::optional<GenGrammar> parse_grammar(std::string_view json, std::string* error) {
    std::string reason;
    GenGrammar grammar;
    const std::optional<Json> root = azri::parse_json(json, &reason);
    if (!root) {
        reason = "invalid JSON: " + reason;
    } else if (const std::optional<std::string> problem = read_sections(*root, grammar)) {
        reason = *problem;
    } else {
        return grammar;
    }
    if (error != nullptr) {
        *error = reason;
    }
    return std::nullopt;
}

std::string generate_script(const GenGrammar& grammar, std::uint64_t seed, std::size_t step,
                            std::size_t index, std::size_t commands) {
    Rng rng(mix(mix(mix(seed) ^ step) ^ index));
    Model model;
    Expander expander(grammar, rng, model);
    std::string script;
    for (const std::string& line : grammar.setup) {
        script += line + "\n";
        const std::vector<std::string> words = words_of(line);
        if (words.size() == 3 && words[0] == "phase") {
            model.now.phases[words[1]] = words[2];
        }
    }
    for (std::size_t made = 0; made < commands; ++made) {
        std::uint64_t total = 0;
        for (const GenTemplate& item : grammar.templates) {
            if (eligible(grammar, item, model, step)) {
                total += item.weight;
            }
        }
        std::uint64_t pick = total == 0 ? 0 : rng.below(total);
        for (const GenTemplate& item : grammar.templates) {
            if (!eligible(grammar, item, model, step)) {
                continue;
            }
            if (pick < item.weight) {
                script += expander.line(item) + "\n";
                break;
            }
            pick -= item.weight;
        }
    }
    return script + "audit\n";
}

std::string first_difference(std::string_view python_out, std::string_view cpp_out) {
    const std::vector<std::string_view> left = split_lines(python_out);
    const std::vector<std::string_view> right = split_lines(cpp_out);
    for (std::size_t at = 0; at < std::max(left.size(), right.size()); ++at) {
        if (at < left.size() && at < right.size() && left[at] == right[at]) {
            continue;
        }
        return "line " + std::to_string(at + 1) + ": python \"" + shown(left, at) + "\" cpp \"" +
               shown(right, at) + "\"";
    }
    return {};
}

namespace {

// What a step's files hold that this command keeps.
struct StepFiles {
    std::vector<std::string> hand;         // the text of each hand-written case
    std::vector<std::string> hand_retire;  // the hand-written entries of retire.json
    bool retire_had_generated = false;
};

bool read_retire_file(const fs::path& path, StepFiles& files, std::ostream& out) {
    std::error_code ignored;
    if (!fs::exists(path, ignored)) {
        return true;
    }
    const std::optional<std::string> text = read_corpus_text(path);
    const std::optional<Json> value = text ? azri::parse_json(*text) : std::nullopt;
    if (!value || !value->is_array()) {
        return refuse(out, path, "is not a JSON array of case names");
    }
    for (const Json& item : value->items()) {
        const std::optional<std::string_view> name = item.as_string();
        if (!name) {
            return refuse(out, path, "must hold only strings");
        }
        if (name->starts_with(generated_prefix)) {
            files.retire_had_generated = true;
        } else {
            files.hand_retire.emplace_back(*name);
        }
    }
    return true;
}

// The hand-written cases are the ones whose name does not start with `gen-`; one named
// like a carried case the step does not retire is a copy of it (the chain loader refuses
// another) and is dropped. A retired name is kept, for the chain loader to judge.
bool read_step_files(const ChainStep& step, StepFiles& files, std::ostream& out) {
    const fs::path hidden = step.task.dir / "hidden.json";
    const std::optional<std::string> text = read_corpus_text(hidden);
    const std::optional<std::vector<std::string>> lines = text ? case_lines(*text) : std::nullopt;
    if (!lines) {
        return refuse(out, hidden, text ? "must be a line [, one case per line, a line ]"
                                        : "cannot read");
    }
    for (const std::string& line : *lines) {
        std::string error;
        const std::optional<std::vector<Case>> parsed = parse_cases("[" + line + "]", &error);
        if (!parsed) {
            return refuse(out, hidden, error);
        }
        const std::string& name = parsed->front().name;
        if (!name.starts_with(generated_prefix) &&
            (std::ranges::count(step.carried, name) == 0 ||
             std::ranges::count(step.retire, name) != 0)) {
            files.hand.push_back(line);
        }
    }
    return read_retire_file(step.task.dir / "retire.json", files, out);
}

// Why the two references' runs of one script differ; empty when they agree.
std::string disagreement(const CaseResult& python, const CaseResult& cpp) {
    for (const auto& [lang, run] : {std::pair{"python", &python}, std::pair{"cpp", &cpp}}) {
        if (run->timed_out || run->start_failed) {
            return std::string(lang) + (run->timed_out ? " timed out" : " could not start");
        }
    }
    std::string why = first_difference(python.stdout_text, cpp.stdout_text);
    if (why.empty() && python.exit_code != cpp.exit_code) {
        why = "exit python " + std::to_string(python.exit_code) + " cpp " +
              std::to_string(cpp.exit_code);
    }
    return why;
}

struct StepResult {
    std::vector<Case> generated;       // every generated case of the step, carried on
    std::vector<Case> own;             // those hidden.json holds: the new and the re-added
    std::vector<std::string> retired;  // carried names the step retires
    std::size_t readded = 0, skipped = 0;
};

// Sorts the outcomes of `scripts` into `result`: the first `old` are the carried cases of
// the step before (with their old output), the others new scripts. Prints disagreements.
void judge(std::size_t step, std::size_t old, const std::vector<Case>& scripts,
           const std::vector<CaseResult>& python, const std::vector<CaseResult>& cpp,
           StepResult& result, std::ostream& out) {
    for (std::size_t index = 0; index < scripts.size(); ++index) {
        if (const std::string why = disagreement(python[index], cpp[index]); !why.empty()) {
            out << "disagree " << scripts[index].name << ": " << why << '\n';
            ++result.skipped;
            if (index < old) {
                result.retired.push_back(scripts[index].name);
            }
            continue;
        }
        Case kept = scripts[index];
        kept.stdout_text = python[index].stdout_text;
        kept.exit_code = python[index].exit_code;
        if (index < old && !same_case_content(scripts[index], kept)) {
            result.retired.push_back(scripts[index].name);
            kept.name += "-s" + std::to_string(step + 1);
            ++result.readded;
        }
        if (index >= old || kept.name != scripts[index].name) {
            result.own.push_back(kept);  // a new case or a re-added one
        }
        result.generated.push_back(std::move(kept));
    }
}

// What one run reads and writes, shared by its steps.
struct Setup {
    const GenOptions& options;
    const Chain& chain;
    const GenGrammar& grammar;
    const std::array<std::vector<Program>, 2>& states;  // python, cpp: state_1..state_m
    std::ostream& out;
};

constexpr std::array<Lang, 2> reference_langs{Lang::python, Lang::cpp};

Case fresh_case(const Setup& setup, std::size_t step, std::size_t index) {
    Case item;
    item.name = "gen-" + std::to_string(setup.options.seed) + "-" + std::to_string(step) + "-" +
                std::to_string(index + 1);
    item.args = {"script.txt"};
    item.files.emplace_back(
        "script.txt",
        generate_script(setup.grammar, setup.options.seed, step, index, setup.options.commands));
    return item;
}

// Builds state_{step+1} of reference `which` in `dir`; prints the reason when it fails.
bool build_state(const Setup& setup, std::size_t which, std::size_t step, const fs::path& dir) {
    const Lang lang = reference_langs[which];
    const BuildResult built = build_program_files(lang, setup.states[which][step].files, dir,
                                                  setup.options.tools);
    if (built.ok) {
        return true;
    }
    std::string reason = cut(built.output, line_limit);
    std::replace(reason.begin(), reason.end(), '\n', ' ');
    return refuse(setup.out, setup.chain.steps[step].task.dir / "ref",
                  "the " + std::string(lang_name(lang)) + " reference does not build: " + reason);
}

// Step `step` (from 0): the carried generated cases of the step before and `count` new
// scripts, run on state_{step+1} of both references.
bool run_step(const Setup& setup, std::size_t step, const std::vector<Case>& previous,
              StepFiles& files, StepResult& result) {
    if (!read_step_files(setup.chain.steps[step], files, setup.out)) {
        return false;
    }
    std::vector<Case> scripts = previous;
    for (std::size_t index = 0; index < setup.options.count; ++index) {
        scripts.push_back(fresh_case(setup, step + 1, index));
    }
    std::array<std::vector<CaseResult>, 2> ran;
    for (std::size_t which = 0; which < reference_langs.size(); ++which) {
        const std::string name(lang_name(reference_langs[which]));
        const fs::path dir = setup.options.scratch / (name + "-" + std::to_string(step + 1));
        const bool built = build_state(setup, which, step, dir);
        if (built) {
            ran[which] = run_cases(reference_langs[which], dir, scripts, setup.options.tools,
                                   setup.options.scratch / ("cases-" + name));
        }
        std::error_code ignored;
        fs::remove_all(dir, ignored);
        if (!built) {
            return false;
        }
    }
    judge(step, previous.size(), scripts, ran[0], ran[1], result, setup.out);
    setup.out << "step " << step + 1 << ": " << result.generated.size() << " kept, "
              << result.readded << " re-added, " << result.retired.size() << " retired, "
              << result.skipped << " skipped\n";
    return true;
}

// A file to write, or to remove when the text is nullopt; all after every step ran.
using Write = std::pair<fs::path, std::optional<std::string>>;

std::string array_text(const std::vector<std::string>& elements) {
    std::string text = "[\n";
    for (std::size_t at = 0; at < elements.size(); ++at) {
        text += "  " + elements[at] + (at + 1 < elements.size() ? ",\n" : "\n");
    }
    return text + "]\n";
}

// One step's files: hidden.json with its own cases only, retire.json when it changes.
void add_writes(const fs::path& dir, const StepFiles& files, const StepResult& result,
                std::vector<Write>& writes) {
    std::vector<std::string> cases = files.hand;
    for (const Case& item : result.own) {
        cases.push_back(case_json(item));
    }
    writes.emplace_back(dir / "hidden.json", array_text(cases));
    if (result.retired.empty() && !files.retire_had_generated) {
        return;  // retire.json, if there is one, stays as it is
    }
    std::vector<std::string> names;
    for (const std::vector<std::string>* list : {&files.hand_retire, &result.retired}) {
        for (const std::string& name : *list) {
            names.push_back(json_quoted(name));
        }
    }
    writes.emplace_back(dir / "retire.json", names.empty()
                                                 ? std::nullopt
                                                 : std::optional<std::string>(array_text(names)));
}

bool write_all(const std::vector<Write>& writes, std::ostream& out) {
    bool ok = true;
    for (const auto& [path, text] : writes) {
        std::error_code ignored;
        if (!text) {
            fs::remove(path, ignored);
        } else if (!write_file(path, *text)) {
            ok = refuse(out, path, "cannot write");
        }
    }
    return ok;
}

// state_1..state_m of both references, each through every step; nullopt after a printed reason.
std::optional<std::array<std::vector<Program>, 2>> read_states(const Chain& chain,
                                                               std::ostream& out) {
    std::array<std::vector<Program>, 2> states;
    for (std::size_t which = 0; which < reference_langs.size(); ++which) {
        std::vector<std::string> errors;
        std::optional<ApplyFailure> apply_error;
        auto read = chain_states(chain, reference_langs[which], errors, apply_error);
        if (!read) {
            out << "invalid " << (errors.empty() ? "cannot read the project" : errors.front())
                << '\n';
            return std::nullopt;
        }
        if (apply_error || chain.partial(reference_langs[which])) {  // refs_through: one left
            refuse(out, apply_error ? apply_error->path : chain.dir / "chain.json",
                   apply_error ? apply_error->reason : refs_end(chain, reference_langs[which]));
            return std::nullopt;
        }
        states[which] = std::move(*read);
    }
    return states;
}

int generate_chain(const GenOptions& options, const Chain& chain, std::ostream& out) {
    const fs::path grammar_path = chain.dir / "gen.json";
    const std::optional<std::string> grammar_text = read_corpus_text(grammar_path);
    std::string error = "cannot read";
    const std::optional<GenGrammar> grammar =
        grammar_text ? parse_grammar(*grammar_text, &error) : std::nullopt;
    if (!grammar) {
        refuse(out, grammar_path, error);
        return 1;
    }
    const std::optional<std::array<std::vector<Program>, 2>> states = read_states(chain, out);
    if (!states) {
        return 1;
    }
    const Setup setup{options, chain, *grammar, *states, out};
    std::error_code ignored;
    fs::remove_all(options.scratch, ignored);
    fs::create_directories(options.scratch, ignored);
    std::vector<Write> writes;
    std::vector<Case> previous;  // the generated cases of the step before
    bool ok = true;
    for (std::size_t step = 0; step < chain.steps.size() && ok; ++step) {
        StepFiles files;
        StepResult result;
        ok = run_step(setup, step, previous, files, result);
        if (ok) {
            add_writes(chain.steps[step].task.dir, files, result, writes);
            previous = std::move(result.generated);
        }
    }
    fs::remove_all(options.scratch, ignored);
    return ok && write_all(writes, out) ? 0 : 1;
}

}  // namespace

int gen_cases_command(const GenOptions& options, std::ostream& out) {
    if (options.count < 1 || options.count > max_gen_count || options.commands < 1 ||
        options.commands > max_gen_commands) {
        out << "--count needs a number from 1 to " << max_gen_count << " and --commands one from 1 to "
            << max_gen_commands << '\n';
        return 2;
    }
    if (options.tools.python.empty()) {
        out << "python3 not found\n";
        return 1;
    }
    std::vector<std::string> errors;
    const std::optional<Corpus> corpus = load_corpus(options.root, &errors);
    if (!corpus) {
        refuse(out, options.root, "needs the directories projects/ and tasks/");
        return 1;
    }
    const std::vector<Chain> chains = load_chains(options.root, *corpus, &errors);
    const auto found = std::find_if(chains.begin(), chains.end(), [&options](const Chain& chain) {
        return chain.id == options.chain;
    });
    if (found == chains.end()) {
        for (const std::string& error : errors) {
            out << "invalid " << error << '\n';
        }
        refuse(out, options.root / "chains" / utf8_path(options.chain),
               "no valid chain of this name");
        return 1;
    }
    return generate_chain(options, *found, out);
}

}  // namespace azri::ai
