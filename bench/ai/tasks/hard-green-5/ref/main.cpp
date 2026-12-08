#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

using Graph = std::map<std::string, std::set<std::string>>;

struct Use {
    int line;
    std::string name;
};

bool read_file(const std::string& path, std::string& text) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return false;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    text = buffer.str();
    return true;
}

std::vector<std::string> split(const std::string& text, char separator) {
    std::vector<std::string> parts;
    std::string current;
    for (const char ch : text) {
        if (ch == separator) {
            parts.push_back(current);
            current.clear();
        } else {
            current += ch;
        }
    }
    parts.push_back(current);
    return parts;
}

bool is_name(const std::string& text) {
    if (text.empty()) {
        return false;
    }
    return std::all_of(text.begin(), text.end(), [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-';
    });
}

// Reads every definition; returns the first syntax or duplicate error, or "".
std::string parse(const std::string& text, Graph& graph, std::vector<Use>& uses) {
    const std::vector<std::string> lines = split(text, '\n');
    for (std::size_t index = 0; index < lines.size(); ++index) {
        std::vector<std::string> fields;
        for (const std::string& field : split(lines[index], ' ')) {
            if (!field.empty()) {
                fields.push_back(field);
            }
        }
        if (fields.empty()) {
            continue;
        }
        const int number = static_cast<int>(index) + 1;
        const std::string prefix = "error: line " + std::to_string(number) + ": ";
        const std::string& head = fields[0];
        const std::string name = head.size() >= 2 ? head.substr(0, head.size() - 1) : std::string();
        bool valid = head.size() >= 2 && head.back() == ':' && is_name(name);
        for (std::size_t field = 1; field < fields.size(); ++field) {
            valid = valid && is_name(fields[field]);
        }
        if (!valid) {
            return prefix + "bad syntax";
        }
        if (graph.count(name) != 0) {
            return prefix + "duplicate " + name;
        }
        std::set<std::string>& deps = graph[name];
        for (std::size_t field = 1; field < fields.size(); ++field) {
            deps.insert(fields[field]);
            uses.push_back(Use{number, fields[field]});
        }
    }
    return "";
}

bool visit(const std::string& name, const Graph& graph, std::set<std::string>& visited,
           std::vector<std::string>& path, std::vector<std::string>& cycle) {
    visited.insert(name);
    path.push_back(name);
    for (const std::string& dep : graph.at(name)) {
        const auto found = std::find(path.begin(), path.end(), dep);
        if (found != path.end()) {
            cycle.assign(found, path.end());
            return true;
        }
        if (visited.count(dep) == 0 && visit(dep, graph, visited, path, cycle)) {
            return true;
        }
    }
    path.pop_back();
    return false;
}

std::string describe_cycle(const std::vector<std::string>& cycle) {
    const auto smallest = std::min_element(cycle.begin(), cycle.end());
    const std::size_t start = static_cast<std::size_t>(smallest - cycle.begin());
    std::string line = "cycle: ";
    for (std::size_t step = 0; step < cycle.size(); ++step) {
        line += cycle[(start + step) % cycle.size()] + " -> ";
    }
    return line + cycle[start];
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() != 1) {
        std::cout << "usage: deporder <file>\n";
        return 1;
    }
    std::string text;
    if (!read_file(args[0], text)) {
        std::cout << "error: cannot read " << args[0] << "\n";
        return 1;
    }
    Graph graph;
    std::vector<Use> uses;
    const std::string error = parse(text, graph, uses);
    if (!error.empty()) {
        std::cout << error << "\n";
        return 1;
    }
    for (const Use& use : uses) {
        if (graph.count(use.name) == 0) {
            std::cout << "error: line " << use.line << ": unknown " << use.name << "\n";
            return 1;
        }
    }
    std::set<std::string> visited;
    for (const auto& entry : graph) {
        if (visited.count(entry.first) != 0) {
            continue;
        }
        std::vector<std::string> path;
        std::vector<std::string> cycle;
        if (visit(entry.first, graph, visited, path, cycle)) {
            std::cout << describe_cycle(cycle) << "\n";
            return 1;
        }
    }
    std::set<std::string> printed;
    while (printed.size() < graph.size()) {
        for (const auto& entry : graph) {
            if (printed.count(entry.first) != 0) {
                continue;
            }
            bool ready = true;
            for (const std::string& dep : entry.second) {
                ready = ready && printed.count(dep) != 0;
            }
            if (ready) {
                printed.insert(entry.first);
                std::cout << entry.first << "\n";
                break;
            }
        }
    }
    return 0;
}
