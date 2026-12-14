// objgraph: the start program of the brownfield suite azri-objgraph-bf.
//
// It implements checkpoint_1.md to checkpoint_3.md of azri-objgraph with the C++20 standard
// library only: it reads a command script on stdin, writes the results to stdout, and exits 0,
// 1 for a malformed script, or 2 when it is given any argument.
//
// Ownership: every node is a heap object owned by its parent through std::unique_ptr, in child
// order, and the graph owns the root. A node's parent and the target of a ref field are raw
// pointers that never own. Each node keeps the (holder, field) pairs of the ref fields that
// point at it, so deleting it can set those fields to null. Handles resolve through a table
// id -> Node* and the generation check.

#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <queue>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace {

constexpr std::size_t max_follow = 16;  // the most fields one `follow` takes
constexpr std::size_t max_name_length = 32;
constexpr std::size_t max_handle_digits = 9;
constexpr std::size_t max_int_digits = 19;
constexpr std::int64_t int_min = std::numeric_limits<std::int64_t>::min();
constexpr std::int64_t int_max = std::numeric_limits<std::int64_t>::max();

// A line that is not a command; parse_script turns it into the number of that line.
struct Malformed {};

// A failing command: `kind` is the Kind of its `error <Kind>` line.
struct Failure {
    std::string_view kind;
};

// Throws Malformed unless the line, or the token, being checked is well formed.
void require(bool well_formed) {
    if (!well_formed) {
        throw Malformed{};
    }
}

// Throws the Failure `kind` unless the condition of a command holds.
void check(bool condition, std::string_view kind) {
    if (!condition) {
        throw Failure{kind};
    }
}

// ---------------------------------------------------------------------------------------------
// The script. The whole script becomes a list of Commands before any command runs, so a
// malformed line stops the script before it has any output.

// A handle argument `<id>#<gen>`; it is resolved only when its command runs.
struct Handle {
    std::uint32_t id = 0;
    std::uint32_t gen = 0;
};

// The literal `null`.
struct Null {};

// A value argument: an int, a string (without its quotes), null, or a reference `@<handle>`.
// The first three alternatives have the indices of the field kinds of Value (below), so a
// literal and a field have the same type exactly when their indices are equal.
using Operand = std::variant<std::int64_t, std::string, Null, Handle>;

enum class Op {
    new_node, del, set, get, add, show, children, parent, count, incoming, follow, move, path,
    prune,
};

enum class Compare { eq, ne, lt, le, gt, ge };

enum class Test { type, has, compare };

// The predicate of `prune`: `type <name>`, `has <field>` or `<field> <op> <literal>`.
struct Predicate {
    Test test = Test::type;
    std::string name;  // the type, or the field
    Compare op = Compare::eq;
    Operand literal;  // an int, a string or Null
};

struct Command {
    Op op = Op::count;
    std::vector<Handle> handles;     // the handle arguments, left to right
    std::vector<std::string> names;  // the type of new, the field of set/get/add, follow's fields
    Operand value;                   // the value of set, the int of add
    Predicate predicate;             // prune only
};

// A command with a fixed number of arguments. Each character of `forms` is the form of one
// argument: h a handle, n a name, v a value, i an int.
struct Signature {
    std::string_view name;
    Op op;
    std::string_view forms;
};

constexpr std::array<Signature, 12> fixed_commands{{
    {"new", Op::new_node, "hn"}, {"del", Op::del, "h"}, {"set", Op::set, "hnv"},
    {"get", Op::get, "hn"}, {"add", Op::add, "hni"}, {"show", Op::show, "h"},
    {"children", Op::children, "h"}, {"parent", Op::parent, "h"}, {"count", Op::count, ""},
    {"incoming", Op::incoming, "h"}, {"move", Op::move, "hh"}, {"path", Op::path, "h"},
}};

constexpr std::array<std::pair<std::string_view, Compare>, 6> comparisons{{
    {"=", Compare::eq}, {"!=", Compare::ne}, {"<", Compare::lt},
    {"<=", Compare::le}, {">", Compare::gt}, {">=", Compare::ge},
}};

bool is_digit(char c) { return c >= '0' && c <= '9'; }

bool is_lower(char c) { return c >= 'a' && c <= 'z'; }

// Whether `text` is 1 to `max_digits` decimal digits.
bool is_digits(std::string_view text, std::size_t max_digits) {
    return !text.empty() && text.size() <= max_digits &&
           std::all_of(text.begin(), text.end(), is_digit);
}

// The value of 1 to 19 decimal digits: 19 digits always fit in 64 unsigned bits.
std::uint64_t digits_value(std::string_view digits) {
    std::uint64_t value = 0;
    for (const char c : digits) {
        value = value * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return value;
}

Handle parse_handle(std::string_view token) {
    const std::size_t hash = token.find('#');
    require(hash != std::string_view::npos);
    const std::string_view id = token.substr(0, hash);
    const std::string_view gen = token.substr(hash + 1);
    require(is_digits(id, max_handle_digits) && is_digits(gen, max_handle_digits));
    return {static_cast<std::uint32_t>(digits_value(id)),
            static_cast<std::uint32_t>(digits_value(gen))};
}

std::string parse_name(std::string_view token) {
    const auto name_char = [](char c) { return is_lower(c) || is_digit(c) || c == '_'; };
    require(!token.empty() && token.size() <= max_name_length && is_lower(token.front()) &&
            std::all_of(token.begin(), token.end(), name_char));
    return std::string(token);
}

std::int64_t parse_int(std::string_view token) {
    const bool negative = token.starts_with('-');
    const std::string_view digits = negative ? token.substr(1) : token;
    require(is_digits(digits, max_int_digits));
    const std::uint64_t magnitude = digits_value(digits);
    require(magnitude <= static_cast<std::uint64_t>(int_max) + (negative ? 1U : 0U));
    if (!negative) {
        return static_cast<std::int64_t>(magnitude);
    }
    // The negation is written so that it cannot overflow when magnitude is 2^63.
    return magnitude == 0 ? 0 : -static_cast<std::int64_t>(magnitude - 1) - 1;
}

bool is_string(std::string_view token) {
    const auto string_char = [](char c) {
        return is_lower(c) || (c >= 'A' && c <= 'Z') || is_digit(c) || c == '_' || c == '.' ||
               c == '-';
    };
    return token.size() >= 2 && token.front() == '"' && token.back() == '"' &&
           std::all_of(token.begin() + 1, token.end() - 1, string_char);
}

// An int, a string or null.
Operand parse_literal(std::string_view token) {
    if (token == "null") {
        return Null{};
    }
    if (is_string(token)) {
        return std::string(token.substr(1, token.size() - 2));
    }
    return parse_int(token);
}

// A value of `set`: a literal, or a reference that keeps its handle until the command runs.
Operand parse_value(std::string_view token) {
    if (token.starts_with('@')) {
        return parse_handle(token.substr(1));
    }
    return parse_literal(token);
}

// The tokens after `prune <node> where`; their number tells the forms apart.
Predicate parse_predicate(std::span<const std::string_view> tokens) {
    Predicate predicate;
    if (tokens.size() == 2 && (tokens[0] == "type" || tokens[0] == "has")) {
        predicate.test = tokens[0] == "type" ? Test::type : Test::has;
        predicate.name = parse_name(tokens[1]);
        return predicate;
    }
    require(tokens.size() == 3);
    const auto op = std::find_if(comparisons.begin(), comparisons.end(),
                                 [&](const auto& entry) { return entry.first == tokens[1]; });
    require(op != comparisons.end());
    predicate.test = Test::compare;
    predicate.name = parse_name(tokens[0]);
    predicate.op = op->second;
    predicate.literal = parse_literal(tokens[2]);
    const bool equality = predicate.op == Compare::eq || predicate.op == Compare::ne;
    require(equality || !std::holds_alternative<Null>(predicate.literal));
    return predicate;
}

Command parse_fixed(const Signature& signature, std::span<const std::string_view> args) {
    require(args.size() == signature.forms.size());
    Command command;
    command.op = signature.op;
    for (std::size_t index = 0; index < args.size(); ++index) {
        switch (signature.forms[index]) {
        case 'h': command.handles.push_back(parse_handle(args[index])); break;
        case 'n': command.names.push_back(parse_name(args[index])); break;
        case 'v': command.value = parse_value(args[index]); break;
        default: command.value = parse_int(args[index]); break;
        }
    }
    return command;
}

Command parse_command(std::span<const std::string_view> tokens) {
    const std::string_view name = tokens.front();
    const std::span<const std::string_view> args = tokens.subspan(1);
    for (const Signature& signature : fixed_commands) {
        if (signature.name == name) {
            return parse_fixed(signature, args);
        }
    }
    Command command;
    if (name == "follow") {
        require(args.size() >= 2 && args.size() <= 1 + max_follow);
        command.op = Op::follow;
        command.handles.push_back(parse_handle(args[0]));
        for (const std::string_view field : args.subspan(1)) {
            command.names.push_back(parse_name(field));
        }
        return command;
    }
    require(name == "prune" && args.size() >= 2 && args[1] == "where");
    command.op = Op::prune;
    command.handles.push_back(parse_handle(args[0]));
    command.predicate = parse_predicate(args.subspan(2));
    return command;
}

bool is_printable(std::string_view line) {
    return std::all_of(line.begin(), line.end(),
                       [](char c) { return c == '\t' || (c >= 0x20 && c <= 0x7e); });
}

// The tokens of a line: the runs of characters between spaces and tabs.
std::vector<std::string_view> split_tokens(std::string_view line) {
    std::vector<std::string_view> tokens;
    std::size_t start = line.find_first_not_of(" \t");
    while (start != std::string_view::npos) {
        const std::size_t end = std::min(line.find_first_of(" \t", start), line.size());
        tokens.push_back(line.substr(start, end - start));
        start = line.find_first_not_of(" \t", end);
    }
    return tokens;
}

// Appends the command of one line, if it has one; blank lines and comments have none.
void parse_line(std::string_view line, std::vector<Command>& commands) {
    require(is_printable(line));
    const std::vector<std::string_view> tokens = split_tokens(line);
    if (!tokens.empty() && !tokens.front().starts_with('#')) {
        commands.push_back(parse_command(tokens));
    }
}

// The commands of a script, or the number of its first malformed line.
struct Script {
    std::vector<Command> commands;
    std::size_t malformed_line = 0;  // 0 when every line is well formed
};

// Lines end at LF; one CR at the end of a line is dropped; every line is counted.
Script parse_script(std::string_view data) {
    Script script;
    std::size_t start = 0;
    for (std::size_t number = 1;; ++number) {
        const std::size_t end = data.find('\n', start);
        const bool last = end == std::string_view::npos;
        std::string_view line = data.substr(start, last ? std::string_view::npos : end - start);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        try {
            parse_line(line, script.commands);
        } catch (const Malformed&) {
            script.commands.clear();
            script.malformed_line = number;
            return script;
        }
        if (last) {
            return script;
        }
        start = end + 1;
    }
}

// ---------------------------------------------------------------------------------------------
// The graph.

struct Node;

// A field value: an int, a string, or a ref, a pointer that never owns (nullptr for null).
using Value = std::variant<std::int64_t, std::string, Node*>;

// A ref field that points at a node: the node that holds the field, and the field's name.
struct Backref {
    Node* holder = nullptr;
    std::string field;
};

// Orders the Backrefs of a node by the id of the holder, then by field name, which is the
// order `incoming` prints. The holder of a Backref in a node's set is always live.
struct BackrefOrder {
    bool operator()(const Backref& left, const Backref& right) const;
};

struct Node {
    std::uint32_t id = 0;
    std::uint32_t gen = 0;
    std::string type;
    Node* parent = nullptr;                       // nullptr for the root
    std::vector<std::unique_ptr<Node>> children;  // owned, in child order
    std::map<std::string, Value> fields;          // by name, in byte order
    std::set<Backref, BackrefOrder> incoming;     // the ref fields that point at this node

    Node(std::uint32_t node_id, std::uint32_t generation, std::string node_type, Node* owner)
        : id(node_id), gen(generation), type(std::move(node_type)), parent(owner) {}

    Node(const Node&) = delete;
    Node& operator=(const Node&) = delete;

    // Frees the subtree without recursion, since a tree may be deep: every descendant is
    // destroyed only after its own children have been moved out of it.
    ~Node() {
        std::vector<std::unique_ptr<Node>> pending = std::move(children);
        while (!pending.empty()) {
            std::unique_ptr<Node> node = std::move(pending.back());
            pending.pop_back();
            for (std::unique_ptr<Node>& child : node->children) {
                pending.push_back(std::move(child));
            }
            node->children.clear();
        }
    }

    std::string handle() const { return std::to_string(id) + "#" + std::to_string(gen); }
};

bool BackrefOrder::operator()(const Backref& left, const Backref& right) const {
    if (left.holder->id != right.holder->id) {
        return left.holder->id < right.holder->id;
    }
    return left.field < right.field;
}

// The result of deleting a subtree: the nodes deleted and the ref fields that became null.
struct Deletion {
    std::size_t nodes = 0;
    std::size_t cleared = 0;
};

void write_line(std::string& out, std::string_view line) {
    out += line;
    out += '\n';
}

std::string value_text(const Value& value) {
    if (const auto* number = std::get_if<std::int64_t>(&value)) {
        return std::to_string(*number);
    }
    if (const auto* word = std::get_if<std::string>(&value)) {
        return "\"" + *word + "\"";
    }
    const Node* target = std::get<Node*>(value);
    return target == nullptr ? "null" : "@" + target->handle();
}

std::string deletion_text(const std::string& head, const Deletion& deletion) {
    std::string text = head + " " + std::to_string(deletion.nodes);
    if (deletion.cleared != 0) {
        text += " cleared " + std::to_string(deletion.cleared);
    }
    return text;
}

// Pushes the children of `node` onto a pre-order stack, so that the first child pops first.
void push_children(std::vector<Node*>& stack, const Node& node) {
    for (auto child = node.children.rbegin(); child != node.children.rend(); ++child) {
        stack.push_back(child->get());
    }
}

// The subtree of `top` in pre-order, without recursion: a tree may be deep.
std::vector<Node*> preorder(Node* top) {
    std::vector<Node*> order;
    std::vector<Node*> stack{top};
    while (!stack.empty()) {
        Node* node = stack.back();
        stack.pop_back();
        order.push_back(node);
        push_children(stack, *node);
    }
    return order;
}

// Takes `node` out of its parent's children; the caller owns it from then on.
std::unique_ptr<Node> detach(Node* node) {
    std::vector<std::unique_ptr<Node>>& siblings = node->parent->children;
    const auto at = std::find_if(siblings.begin(), siblings.end(),
                                 [node](const std::unique_ptr<Node>& child) {
                                     return child.get() == node;
                                 });
    std::unique_ptr<Node> owned = std::move(*at);
    siblings.erase(at);
    return owned;
}

// Records at `target` (when not null) that the field `field` of `holder` points at it.
void add_backref(Node* holder, const std::string& field, Node* target) {
    if (target != nullptr) {
        target->incoming.insert(Backref{holder, field});
    }
}

void remove_backref(Node* holder, const std::string& field, Node* target) {
    if (target != nullptr) {
        target->incoming.erase(Backref{holder, field});
    }
}

Value& field_of(Node& node, const std::string& field) {
    const auto found = node.fields.find(field);
    check(found != node.fields.end(), "NoField");
    return found->second;
}

bool holds(Compare op, std::strong_ordering order) {
    switch (op) {
    case Compare::eq: return order == 0;
    case Compare::ne: return order != 0;
    case Compare::lt: return order < 0;
    case Compare::le: return order <= 0;
    case Compare::gt: return order > 0;
    case Compare::ge: return order >= 0;
    }
    return false;
}

// Whether `node`, with its fields as they are now, matches a `prune` predicate. A field of
// another type than the literal never matches.
bool matches(const Node& node, const Predicate& predicate) {
    if (predicate.test == Test::type) {
        return node.type == predicate.name;
    }
    if (predicate.test == Test::has) {
        return node.fields.contains(predicate.name);
    }
    const auto found = node.fields.find(predicate.name);
    if (found == node.fields.end() || found->second.index() != predicate.literal.index()) {
        return false;
    }
    const Value& value = found->second;
    if (const auto* number = std::get_if<std::int64_t>(&value)) {
        return holds(predicate.op, *number <=> std::get<std::int64_t>(predicate.literal));
    }
    if (const auto* word = std::get_if<std::string>(&value)) {
        return holds(predicate.op, word->compare(std::get<std::string>(predicate.literal)) <=> 0);
    }
    const bool is_null = std::get<Node*>(value) == nullptr;
    return is_null == (predicate.op == Compare::eq);
}

std::string children_text(const Node& node) {
    std::string text;
    for (const std::unique_ptr<Node>& child : node.children) {
        text += (text.empty() ? "" : " ") + child->handle();
    }
    return text.empty() ? "-" : text;
}

std::string incoming_text(const Node& node) {
    std::string text;
    for (const Backref& backref : node.incoming) {
        text += (text.empty() ? "" : " ") + backref.holder->handle() + "." + backref.field;
    }
    return text.empty() ? "-" : text;
}

std::string path_text(const Node& node) {
    std::vector<std::string> steps;
    for (const Node* step = &node; step != nullptr; step = step->parent) {
        steps.push_back(step->handle());
    }
    std::string text;
    for (auto step = steps.rbegin(); step != steps.rend(); ++step) {
        text += (text.empty() ? "" : "/") + *step;
    }
    return text;
}

// `show`: the subtree of `top` in pre-order, two spaces of indent per level below `top`.
void show(const Node& top, std::string& out) {
    std::vector<std::pair<const Node*, std::size_t>> stack{{&top, 0}};
    while (!stack.empty()) {
        const auto [node, depth] = stack.back();
        stack.pop_back();
        std::string line(2 * depth, ' ');
        line += node->handle() + " " + node->type;
        for (const auto& [name, value] : node->fields) {
            line += " " + name + "=" + value_text(value);
        }
        write_line(out, line);
        for (auto child = node->children.rbegin(); child != node->children.rend(); ++child) {
            stack.emplace_back(child->get(), depth + 1);
        }
    }
}

// `follow`: walks the ref fields from `node` and returns the last node reached.
Node* follow(Node* node, const std::vector<std::string>& fields) {
    for (const std::string& field : fields) {
        Node** target = std::get_if<Node*>(&field_of(*node, field));
        check(target != nullptr, "TypeMismatch");
        check(*target != nullptr, "NullRef");
        node = *target;
    }
    return node;
}

// `add`: adds `delta` to an int field and returns the new value as printed.
std::string add(Node& node, const std::string& field, std::int64_t delta) {
    auto* number = std::get_if<std::int64_t>(&field_of(node, field));
    check(number != nullptr, "TypeMismatch");
    check(!(delta > 0 && *number > int_max - delta) && !(delta < 0 && *number < int_min - delta),
          "Overflow");
    *number += delta;
    return std::to_string(*number);
}

void set_field(Node* node, const std::string& field, Value value) {
    const auto old = node->fields.find(field);
    if (old != node->fields.end()) {
        check(old->second.index() == value.index(), "TypeMismatch");
        if (Node** target = std::get_if<Node*>(&old->second)) {
            remove_backref(node, field, *target);
        }
    }
    if (Node** target = std::get_if<Node*>(&value)) {
        add_backref(node, field, *target);
    }
    node->fields.insert_or_assign(field, std::move(value));
}

class Graph {
public:
    Graph() : root_(std::make_unique<Node>(0, 0, "root", nullptr)) {
        live_.emplace(0, root_.get());
    }

    // Runs one command; a failing command writes its error line and changes nothing.
    void run(const Command& command, std::string& out) {
        try {
            execute(command, out);
        } catch (const Failure& failure) {
            write_line(out, "error " + std::string(failure.kind));
        }
    }

private:
    std::unique_ptr<Node> root_;
    std::unordered_map<std::uint32_t, Node*> live_;           // the live nodes by id
    std::unordered_map<std::uint32_t, std::uint32_t> given_;  // id -> nodes given that id
    std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<>> free_;
    std::uint32_t next_id_ = 1;  // the ids below it that no live node has are in free_

    Node* resolve(const Handle& handle) const {
        const auto live = live_.find(handle.id);
        if (live != live_.end() && live->second->gen == handle.gen) {
            return live->second;
        }
        const auto given = given_.find(handle.id);
        const std::uint32_t count = given == given_.end() ? 0 : given->second;
        check(handle.id == 0 || handle.gen < 1 || handle.gen > count, "StaleHandle");
        throw Failure{"UnknownHandle"};
    }

    // The value `set` stores; a reference is resolved here, after the node's own handle.
    Value resolve_value(const Operand& operand) const {
        if (const auto* handle = std::get_if<Handle>(&operand)) {
            return resolve(*handle);
        }
        if (const auto* number = std::get_if<std::int64_t>(&operand)) {
            return *number;
        }
        if (const auto* word = std::get_if<std::string>(&operand)) {
            return *word;
        }
        return static_cast<Node*>(nullptr);
    }

    // A new node gets the smallest positive id that no live node has.
    Node* create(Node* parent, const std::string& type) {
        std::uint32_t id = next_id_;
        if (free_.empty()) {
            ++next_id_;
        } else {
            id = free_.top();
            free_.pop();
        }
        const std::uint32_t gen = ++given_[id];
        auto node = std::make_unique<Node>(id, gen, type, parent);
        Node* created = node.get();
        parent->children.push_back(std::move(node));
        live_.emplace(id, created);
        return created;
    }

    // Deletes `top` with its subtree. The refs the doomed nodes hold are removed first, so
    // only the ref fields of the remaining nodes are set to null and counted.
    Deletion delete_subtree(Node* top) {
        const std::vector<Node*> doomed = preorder(top);
        const std::unique_ptr<Node> owned = detach(top);  // frees the subtree on return
        for (Node* node : doomed) {
            for (const auto& [field, value] : node->fields) {
                if (const auto* target = std::get_if<Node*>(&value)) {
                    remove_backref(node, field, *target);
                }
            }
        }
        std::size_t cleared = 0;
        for (Node* node : doomed) {
            for (const Backref& backref : node->incoming) {
                backref.holder->fields.find(backref.field)->second = static_cast<Node*>(nullptr);
                ++cleared;
            }
            node->incoming.clear();
        }
        for (const Node* node : doomed) {
            live_.erase(node->id);
            free_.push(node->id);
        }
        return {doomed.size(), cleared};
    }

    void move(Node* node, Node* parent) {
        check(node != root_.get(), "RootNode");
        for (const Node* ancestor = parent; ancestor != nullptr; ancestor = ancestor->parent) {
            check(ancestor != node, "Cycle");
        }
        std::unique_ptr<Node> owned = detach(node);
        node->parent = parent;
        parent->children.push_back(std::move(owned));
    }

    // Deletes matching nodes during a pre-order walk below `top` (checkpoint_3.md). Only the
    // children of a node that did not match are pushed, so no node on the stack is ever in a
    // deleted subtree.
    std::string prune(Node* top, const Predicate& predicate) {
        std::size_t matched = 0;
        Deletion total;
        std::vector<Node*> stack;
        push_children(stack, *top);
        while (!stack.empty()) {
            Node* node = stack.back();
            stack.pop_back();
            if (matches(*node, predicate)) {
                const Deletion deletion = delete_subtree(node);
                ++matched;
                total.nodes += deletion.nodes;
                total.cleared += deletion.cleared;
            } else {
                push_children(stack, *node);
            }
        }
        return deletion_text("pruned " + std::to_string(matched) + " deleted", total);
    }

    // The handle arguments are resolved first, left to right, then each command makes its own
    // checks before it changes anything.
    void execute(const Command& command, std::string& out) {
        if (command.op == Op::count) {
            write_line(out, std::to_string(live_.size()));
            return;
        }
        Node* node = resolve(command.handles.front());
        switch (command.op) {
        case Op::new_node: write_line(out, create(node, command.names[0])->handle()); break;
        case Op::del:
            check(node != root_.get(), "RootNode");
            write_line(out, deletion_text("deleted", delete_subtree(node)));
            break;
        case Op::set: set_field(node, command.names[0], resolve_value(command.value)); break;
        case Op::get: write_line(out, value_text(field_of(*node, command.names[0]))); break;
        case Op::add:
            write_line(out, add(*node, command.names[0], std::get<std::int64_t>(command.value)));
            break;
        case Op::show: show(*node, out); break;
        case Op::children: write_line(out, children_text(*node)); break;
        case Op::parent: write_line(out, node->parent ? node->parent->handle() : "-"); break;
        case Op::incoming: write_line(out, incoming_text(*node)); break;
        case Op::follow: write_line(out, follow(node, command.names)->handle()); break;
        case Op::move: move(node, resolve(command.handles[1])); break;
        case Op::path: write_line(out, path_text(*node)); break;
        case Op::prune: write_line(out, prune(node, command.predicate)); break;
        case Op::count: break;
        }
    }
};

// ---------------------------------------------------------------------------------------------
// Standard input and output.

// The script's bytes pass through unchanged: on Windows stdin and stdout leave text mode,
// which would read CR LF as LF and stop at a Ctrl-Z byte. Elsewhere nothing changes.
void binary_standard_streams() {
#if defined(_WIN32)
    (void)_setmode(_fileno(stdout), _O_BINARY);
    const int input = _fileno(stdin);
    if (input >= 0) {
        (void)_setmode(input, _O_BINARY);
    }
#endif
}

std::string read_standard_input() {
    std::string data;
    std::array<char, 4096> buffer{};
    std::size_t got = 0;
    while ((got = std::fread(buffer.data(), 1, buffer.size(), stdin)) > 0) {
        data.append(buffer.data(), got);
    }
    return data;
}

void write_standard_output(const std::string& text) {
    (void)std::fwrite(text.data(), 1, text.size(), stdout);
    (void)std::fflush(stdout);
}

}  // namespace

int main(int argc, char** /*argv*/) {
    if (argc > 1) {
        (void)std::fputs("usage: objgraph < script (objgraph takes no arguments)\n", stderr);
        return 2;
    }
    binary_standard_streams();
    const std::string input = read_standard_input();
    const Script script = parse_script(input);
    if (script.malformed_line != 0) {
        write_standard_output("malformed line " + std::to_string(script.malformed_line) + "\n");
        return 1;
    }
    Graph graph;
    std::string out;
    for (const Command& command : script.commands) {
        graph.run(command, out);
    }
    write_standard_output(out);
    return 0;
}
