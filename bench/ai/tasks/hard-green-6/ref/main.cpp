#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using Record = std::vector<std::string>;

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

bool is_digit(char ch) {
    return ch >= '0' && ch <= '9';
}

int parse_width(const std::string& text) {
    if (text.empty() || text.size() > 3) {
        return 0;
    }
    int value = 0;
    for (const char ch : text) {
        if (!is_digit(ch)) {
            return 0;
        }
        value = value * 10 + (ch - '0');
    }
    return value;
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::string current;
    for (const char ch : text) {
        if (ch == '\n') {
            lines.push_back(current);
            current.clear();
        } else {
            current += ch;
        }
    }
    lines.push_back(current);
    return lines;
}

std::string quote_error(std::size_t number, std::size_t column, const std::string& reason) {
    return "error: line " + std::to_string(number) + ", column " + std::to_string(column) + ": " +
           reason;
}

// Reads one record into `fields`; returns the quoting error, or "".
std::string parse_record(const std::string& line, std::size_t number, Record& fields) {
    const std::size_t length = line.size();
    std::size_t index = 0;
    while (true) {
        if (index < length && line[index] == '"') {
            const std::size_t opening = index;
            std::string value;
            bool closed = false;
            ++index;
            while (!closed && index < length) {
                if (line[index] != '"') {
                    value += line[index];
                    ++index;
                } else if (index + 1 < length && line[index + 1] == '"') {
                    value += '"';
                    index += 2;
                } else {
                    closed = true;
                    ++index;
                }
            }
            if (!closed) {
                return quote_error(number, opening + 1, "unterminated quote");
            }
            if (index < length && line[index] != ',') {
                return quote_error(number, index + 1, "expected comma");
            }
            fields.push_back(value);
        } else {
            const std::size_t start = index;
            while (index < length && line[index] != ',') {
                if (line[index] == '"') {
                    return quote_error(number, index + 1, "unexpected quote");
                }
                ++index;
            }
            fields.push_back(line.substr(start, index - start));
        }
        if (index < length) {
            ++index;
        } else {
            return "";
        }
    }
}

bool is_number(const std::string& text) {
    std::size_t index = text.empty() || text[0] != '-' ? 0 : 1;
    std::size_t start = index;
    while (index < text.size() && is_digit(text[index])) {
        ++index;
    }
    if (index == start) {
        return false;
    }
    if (index == text.size()) {
        return true;
    }
    if (text[index] != '.') {
        return false;
    }
    ++index;
    start = index;
    while (index < text.size() && is_digit(text[index])) {
        ++index;
    }
    return index > start && index == text.size();
}

std::string shown(const std::string& value, std::size_t limit) {
    if (value.size() <= limit) {
        return value;
    }
    return value.substr(0, limit - 1) + "~";
}

std::string render(const Record& row, const std::vector<std::size_t>& widths,
                   const std::vector<bool>& numeric, std::size_t limit) {
    std::string line;
    for (std::size_t column = 0; column < row.size(); ++column) {
        if (column > 0) {
            line += " | ";
        }
        const std::string text = shown(row[column], limit);
        const std::string padding(widths[column] - text.size(), ' ');
        line += numeric[column] ? padding + text : text + padding;
    }
    return line;
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() != 2) {
        std::cout << "usage: csvtable <file> <width>\n";
        return 1;
    }
    const int width = parse_width(args[1]);
    if (width < 1) {
        std::cout << "error: bad width\n";
        return 1;
    }
    const std::size_t limit = static_cast<std::size_t>(width);
    std::string text;
    if (!read_file(args[0], text)) {
        std::cout << "error: cannot read " << args[0] << "\n";
        return 1;
    }
    const std::vector<std::string> lines = split_lines(text);
    std::vector<Record> records;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (lines[index].empty()) {
            continue;
        }
        Record fields;
        const std::string error = parse_record(lines[index], index + 1, fields);
        if (!error.empty()) {
            std::cout << error << "\n";
            return 1;
        }
        if (!records.empty() && fields.size() != records[0].size()) {
            std::cout << "error: line " << index + 1 << ": expected " << records[0].size()
                      << " fields, found " << fields.size() << "\n";
            return 1;
        }
        records.push_back(fields);
    }
    if (records.empty()) {
        std::cout << "error: no records\n";
        return 1;
    }
    const std::size_t count = records[0].size();
    std::vector<std::size_t> widths(count, 0);
    std::vector<bool> numeric(count, records.size() > 1);
    for (std::size_t row = 0; row < records.size(); ++row) {
        for (std::size_t column = 0; column < count; ++column) {
            widths[column] = std::max(widths[column], shown(records[row][column], limit).size());
            if (row > 0 && !is_number(records[row][column])) {
                numeric[column] = false;
            }
        }
    }
    std::cout << render(records[0], widths, numeric, limit) << "\n";
    std::string separator;
    for (std::size_t column = 0; column < count; ++column) {
        if (column > 0) {
            separator += "-+-";
        }
        separator += std::string(widths[column], '-');
    }
    std::cout << separator << "\n";
    for (std::size_t row = 1; row < records.size(); ++row) {
        std::cout << render(records[row], widths, numeric, limit) << "\n";
    }
    return 0;
}
