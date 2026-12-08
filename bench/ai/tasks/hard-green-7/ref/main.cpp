#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using Interval = std::pair<int, int>;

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

bool digits(const std::string& text) {
    return !text.empty() &&
           std::all_of(text.begin(), text.end(), [](char ch) { return ch >= '0' && ch <= '9'; });
}

int parse_time(const std::string& text) {
    if (text.size() != 5 || text[2] != ':' || !digits(text.substr(0, 2)) ||
        !digits(text.substr(3, 2))) {
        return -1;
    }
    const int hours = std::stoi(text.substr(0, 2));
    const int minutes = std::stoi(text.substr(3, 2));
    if (hours == 24 && minutes == 0) {
        return 1440;
    }
    if (hours > 23 || minutes > 59) {
        return -1;
    }
    return hours * 60 + minutes;
}

int parse_duration(const std::string& text) {
    if (text.empty() || text.size() > 4 || !digits(text)) {
        return 0;
    }
    const int value = std::stoi(text);
    return value > 1440 ? 0 : value;
}

bool is_date(const std::string& text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return false;
    }
    if (!digits(text.substr(0, 4)) || !digits(text.substr(5, 2)) || !digits(text.substr(8, 2))) {
        return false;
    }
    const int month = std::stoi(text.substr(5, 2));
    const int day = std::stoi(text.substr(8, 2));
    return month >= 1 && month <= 12 && day >= 1 && day <= 31;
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

// Parses one line into `days`; returns the error reason, or "".
std::string parse_line(const std::string& line, std::map<std::string, std::vector<Interval>>& days) {
    if (line.size() != 22 || !is_date(line.substr(0, 10)) || line[10] != ' ' || line[16] != '-') {
        return "bad line";
    }
    const int begin = parse_time(line.substr(11, 5));
    const int finish = parse_time(line.substr(17, 5));
    if (begin < 0 || finish < 0) {
        return "bad line";
    }
    if (begin >= finish) {
        return "empty interval";
    }
    days[line.substr(0, 10)].push_back(Interval{begin, finish});
    return "";
}

std::string two_digits(int value) {
    return (value < 10 ? "0" : "") + std::to_string(value);
}

std::string describe(const std::vector<Interval>& intervals) {
    if (intervals.empty()) {
        return " none";
    }
    std::string text;
    for (const Interval& interval : intervals) {
        text += " " + two_digits(interval.first / 60) + ":" + two_digits(interval.first % 60) + "-" +
                two_digits(interval.second / 60) + ":" + two_digits(interval.second % 60);
    }
    return text;
}

std::vector<Interval> busy_intervals(std::vector<Interval> intervals, int opening, int closing) {
    std::sort(intervals.begin(), intervals.end());
    std::vector<Interval> merged;
    for (const Interval& interval : intervals) {
        if (!merged.empty() && interval.first <= merged.back().second) {
            merged.back().second = std::max(merged.back().second, interval.second);
        } else {
            merged.push_back(interval);
        }
    }
    std::vector<Interval> busy;
    for (const Interval& interval : merged) {
        const int low = std::max(interval.first, opening);
        const int high = std::min(interval.second, closing);
        if (low < high) {
            busy.push_back(Interval{low, high});
        }
    }
    return busy;
}

std::vector<Interval> free_slots(const std::vector<Interval>& busy, int opening, int closing,
                                 int needed) {
    std::vector<Interval> free;
    int cursor = opening;
    for (std::size_t index = 0; index <= busy.size(); ++index) {
        const int limit = index < busy.size() ? busy[index].first : closing;
        if (limit - cursor >= needed) {
            free.push_back(Interval{cursor, limit});
        }
        if (index < busy.size()) {
            cursor = busy[index].second;
        }
    }
    return free;
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() != 4) {
        std::cout << "usage: freeslots <file> <start> <end> <minutes>\n";
        return 1;
    }
    const int opening = parse_time(args[1]);
    const int closing = parse_time(args[2]);
    if (opening < 0 || closing < 0 || opening >= closing) {
        std::cout << "error: bad hours\n";
        return 1;
    }
    const int needed = parse_duration(args[3]);
    if (needed < 1) {
        std::cout << "error: bad duration\n";
        return 1;
    }
    std::string text;
    if (!read_file(args[0], text)) {
        std::cout << "error: cannot read " << args[0] << "\n";
        return 1;
    }
    const std::vector<std::string> lines = split_lines(text);
    std::map<std::string, std::vector<Interval>> days;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (lines[index].empty()) {
            continue;
        }
        const std::string reason = parse_line(lines[index], days);
        if (!reason.empty()) {
            std::cout << "error: line " << index + 1 << ": " << reason << "\n";
            return 1;
        }
    }
    for (const auto& [date, intervals] : days) {
        const std::vector<Interval> busy = busy_intervals(intervals, opening, closing);
        std::cout << date << " busy" << describe(busy) << "\n";
        std::cout << date << " free" << describe(free_slots(busy, opening, closing, needed)) << "\n";
    }
    return 0;
}
