#include <charconv>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

// A journal or command-line problem; main prints it and exits 1.
struct StockError {
    std::string message;
};

// One parsed journal line.
struct Record {
    std::int64_t line = 0;
    std::string kind;
    std::string sku;
    std::string key;
    std::int64_t quantity = 0;
    std::int64_t extra = 0;
};

// The stock state of one SKU.
struct Item {
    std::string sku;
    std::int64_t low = 0;
    std::int64_t high = 0;
    std::int64_t on_hand = 0;
    std::int64_t on_order = 0;
    std::int64_t reserved = 0;
    std::int64_t cost = 0;
};

// One customer order and whether it is still open.
struct Order {
    std::string key;
    std::string sku;
    std::size_t item = 0;
    std::int64_t quantity = 0;
    bool open = true;
};

// All items and customer orders, in journal order.
struct Store {
    std::vector<Item> items;
    std::vector<Order> orders;
};

std::string fail_at(std::int64_t line, const std::string& message) {
    return "error line " + std::to_string(line) + ": " + message;
}

bool is_digit(std::int64_t byte) {
    return byte >= 48 && byte <= 57;
}

bool is_upper(std::int64_t byte) {
    return byte >= 65 && byte <= 90;
}

std::optional<std::int64_t> parse_number(const std::string& text) {
    const std::size_t first = !text.empty() && text[0] == '-' ? 1 : 0;
    if (first == text.size()) {
        return std::nullopt;
    }
    for (std::size_t index = first; index < text.size(); ++index) {
        if (text[index] < '0' || text[index] > '9') {
            return std::nullopt;
        }
    }
    std::int64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc()) {
        return std::nullopt;
    }
    return value;
}

bool sku_chars_ok(const std::string& text) {
    std::size_t index = 0;
    while (index < text.size()) {
        const std::int64_t byte = static_cast<unsigned char>(text[index]);
        if (!is_upper(byte) && !is_digit(byte) && byte != 45) {
            return false;
        }
        index = index + 1;
    }
    return true;
}

bool key_chars_ok(const std::string& text) {
    std::size_t index = 0;
    while (index < text.size()) {
        if (!is_digit(static_cast<unsigned char>(text[index]))) {
            return false;
        }
        index = index + 1;
    }
    return true;
}

std::string format_cents(std::int64_t cents) {
    const std::int64_t whole = cents / 100;
    const std::int64_t rest = cents % 100;
    std::string text = std::to_string(whole) + ".";
    if (rest < 10) {
        text = text + "0";
    }
    return text + std::to_string(rest);
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    std::size_t index = 0;
    while (index < text.size()) {
        if (text[index] == '\n') {
            lines.push_back(text.substr(start, index - start));
            start = index + 1;
        }
        index = index + 1;
    }
    if (index > start) {
        lines.push_back(text.substr(start, index - start));
    }
    return lines;
}

std::vector<std::string> split_words(const std::string& text) {
    std::vector<std::string> words;
    std::size_t start = 0;
    std::size_t index = 0;
    while (index < text.size()) {
        if (text[index] == ' ') {
            if (index > start) {
                words.push_back(text.substr(start, index - start));
            }
            start = index + 1;
        }
        index = index + 1;
    }
    if (index > start) {
        words.push_back(text.substr(start, index - start));
    }
    return words;
}

Record parse_item(const std::vector<std::string>& words, std::int64_t line) {
    if (words.size() != 4) {
        throw StockError{fail_at(line, "wrong field count")};
    }
    if (words[1].size() > 8) {
        throw StockError{fail_at(line, "bad sku")};
    }
    if (!sku_chars_ok(words[1])) {
        throw StockError{fail_at(line, "bad sku")};
    }
    const std::optional<std::int64_t> low = parse_number(words[2]);
    if (!low) {
        throw StockError{fail_at(line, "bad quantity")};
    }
    const std::optional<std::int64_t> high = parse_number(words[3]);
    if (!high) {
        throw StockError{fail_at(line, "bad quantity")};
    }
    if (*low < 0 || *high > 1000000) {
        throw StockError{fail_at(line, "bad quantity")};
    }
    if (*high < *low) {
        throw StockError{fail_at(line, "bad levels")};
    }
    return Record{line, "item", words[1], "", *low, *high};
}

Record parse_movement(const std::vector<std::string>& words, std::int64_t line) {
    if (words.size() != 3) {
        throw StockError{fail_at(line, "wrong field count")};
    }
    if (words[1].size() > 8) {
        throw StockError{fail_at(line, "bad sku")};
    }
    if (!sku_chars_ok(words[1])) {
        throw StockError{fail_at(line, "bad sku")};
    }
    const std::optional<std::int64_t> quantity = parse_number(words[2]);
    if (!quantity) {
        throw StockError{fail_at(line, "bad quantity")};
    }
    std::int64_t least = 1;
    if (words[0] == "count" || words[0] == "price") {
        least = 0;
    }
    if (*quantity < least || *quantity > 1000000) {
        throw StockError{fail_at(line, "bad quantity")};
    }
    return Record{line, words[0], words[1], "", *quantity, 0};
}

Record parse_order(const std::vector<std::string>& words, std::int64_t line) {
    if (words.size() != 4) {
        throw StockError{fail_at(line, "wrong field count")};
    }
    if (words[1].size() > 6) {
        throw StockError{fail_at(line, "bad order id")};
    }
    if (!key_chars_ok(words[1])) {
        throw StockError{fail_at(line, "bad order id")};
    }
    if (words[2].size() > 8) {
        throw StockError{fail_at(line, "bad sku")};
    }
    if (!sku_chars_ok(words[2])) {
        throw StockError{fail_at(line, "bad sku")};
    }
    const std::optional<std::int64_t> quantity = parse_number(words[3]);
    if (!quantity) {
        throw StockError{fail_at(line, "bad quantity")};
    }
    if (*quantity < 1 || *quantity > 1000000) {
        throw StockError{fail_at(line, "bad quantity")};
    }
    return Record{line, "order", words[2], words[1], *quantity, 0};
}

Record parse_close(const std::vector<std::string>& words, std::int64_t line) {
    if (words.size() != 2) {
        throw StockError{fail_at(line, "wrong field count")};
    }
    if (words[1].size() > 6) {
        throw StockError{fail_at(line, "bad order id")};
    }
    if (!key_chars_ok(words[1])) {
        throw StockError{fail_at(line, "bad order id")};
    }
    return Record{line, words[0], "", words[1], 0, 0};
}

Record parse_record(const std::vector<std::string>& words, std::int64_t line) {
    const std::string kind = words[0];
    if (kind == "item") {
        return parse_item(words, line);
    }
    if (kind == "order") {
        return parse_order(words, line);
    }
    if (kind == "fill" || kind == "cancel") {
        return parse_close(words, line);
    }
    if (kind == "receive" || kind == "ship" || kind == "return" || kind == "buy" || kind == "count" || kind == "price") {
        return parse_movement(words, line);
    }
    throw StockError{fail_at(line, "unknown record " + kind)};
}

std::vector<Record> load_journal(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw StockError{"cannot read " + path};
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const std::vector<std::string> lines = split_lines(text);
    std::vector<Record> records;
    std::size_t index = 0;
    while (index < lines.size()) {
        const std::vector<std::string> words = split_words(lines[index]);
        if (!words.empty() && words[0][0] != '#') {
            records.push_back(parse_record(words, static_cast<std::int64_t>(index) + 1));
        }
        index = index + 1;
    }
    return records;
}

std::optional<std::size_t> find_item(const std::vector<Item>& items, const std::string& sku) {
    std::size_t index = 0;
    while (index < items.size()) {
        if (items[index].sku == sku) {
            return index;
        }
        index = index + 1;
    }
    return std::nullopt;
}

std::optional<std::size_t> find_order(const std::vector<Order>& orders, const std::string& key) {
    std::size_t index = 0;
    while (index < orders.size()) {
        if (orders[index].key == key) {
            return index;
        }
        index = index + 1;
    }
    return std::nullopt;
}

void apply_item(Store& store, const Record& record) {
    if (find_item(store.items, record.sku)) {
        throw StockError{fail_at(record.line, "duplicate item " + record.sku)};
    }
    store.items.push_back(Item{record.sku, record.quantity, record.extra, 0, 0, 0, 0});
}

void apply_movement(Store& store, const Record& record) {
    const std::optional<std::size_t> index = find_item(store.items, record.sku);
    if (!index) {
        throw StockError{fail_at(record.line, "unknown item " + record.sku)};
    }
    Item& item = store.items[*index];
    if (record.kind == "receive") {
        item.on_hand = item.on_hand + record.quantity;
        if (item.on_order > 0) {
            item.on_order = item.on_order - record.quantity;
        }
    } else if (record.kind == "ship") {
        if (record.quantity >= item.on_hand) {
            throw StockError{fail_at(record.line, "not enough " + record.sku)};
        }
        item.on_hand = item.on_hand - record.quantity;
    } else if (record.kind == "return") {
        item.on_hand = item.on_hand + record.quantity;
    } else if (record.kind == "buy") {
        item.on_order = item.on_order + record.quantity;
    } else if (record.kind == "count") {
        item.on_hand = record.quantity;
    } else {
        item.cost = record.quantity;
    }
}

void apply_order(Store& store, const Record& record) {
    if (find_order(store.orders, record.key)) {
        throw StockError{fail_at(record.line, "duplicate order " + record.key)};
    }
    const std::optional<std::size_t> index = find_item(store.items, record.sku);
    if (!index) {
        throw StockError{fail_at(record.line, "unknown item " + record.sku)};
    }
    store.items[*index].reserved = store.items[*index].reserved + record.quantity;
    store.orders.push_back(Order{record.key, record.sku, *index, record.quantity, true});
}

void apply_close(Store& store, const Record& record) {
    const std::optional<std::size_t> position = find_order(store.orders, record.key);
    if (!position) {
        throw StockError{fail_at(record.line, "unknown order " + record.key)};
    }
    Order& order = store.orders[*position];
    if (!order.open) {
        throw StockError{fail_at(record.line, "order " + record.key + " is closed")};
    }
    Item& item = store.items[order.item];
    if (record.kind == "fill") {
        if (order.quantity > item.on_hand) {
            throw StockError{fail_at(record.line, "not enough " + item.sku)};
        }
        item.on_hand = item.on_hand - order.quantity;
    }
    item.reserved = item.reserved - order.quantity;
    order.open = false;
}

void apply_record(Store& store, const Record& record) {
    if (record.kind == "item") {
        apply_item(store, record);
    } else if (record.kind == "order") {
        apply_order(store, record);
    } else if (record.kind == "fill" || record.kind == "cancel") {
        apply_close(store, record);
    } else {
        apply_movement(store, record);
    }
}

Store new_store() {
    return Store{};
}

Store build_store(const std::vector<Record>& records) {
    Store store = new_store();
    for (const Record& record : records) {
        apply_record(store, record);
    }
    return store;
}

std::int64_t available_of(const Item& item) {
    return item.on_hand + item.on_order - item.reserved;
}

void show_levels(const Store& store) {
    if (store.items.empty()) {
        std::cout << "no items\n";
    }
    for (const Item& item : store.items) {
        std::cout << item.sku << " on_hand " << item.on_hand << " on_order " << item.on_order << " reserved " << item.reserved << "\n";
    }
}

void show_reorder(const Store& store) {
    std::int64_t listed = 0;
    for (const Item& item : store.items) {
        const std::int64_t available = available_of(item);
        if (available < item.low) {
            const std::int64_t amount = item.high - available;
            std::cout << item.sku << " order " << amount << "\n";
            listed = listed + 1;
        }
    }
    if (listed == 0) {
        std::cout << "nothing to reorder\n";
    }
}

void show_orders(const Store& store) {
    std::int64_t listed = 0;
    for (const Order& order : store.orders) {
        if (order.open) {
            std::cout << order.key << " " << order.sku << " " << order.quantity << "\n";
            listed = listed + 1;
        }
    }
    if (listed == 0) {
        std::cout << "no open orders\n";
    }
}

void show_summary(const Store& store, const std::vector<Record>& records) {
    std::int64_t total_on_hand = 0;
    std::int64_t total_on_order = 0;
    std::int64_t total_reserved = 0;
    for (const Item& item : store.items) {
        total_on_hand = total_on_hand + item.on_hand;
        total_on_order = total_on_order + item.on_order;
        total_reserved = total_reserved + item.reserved;
    }
    std::int64_t open_orders = 0;
    for (const Order& order : store.orders) {
        if (order.open) {
            open_orders = open_orders + 1;
        }
    }
    std::cout << "records " << records.size() << "\n";
    std::cout << "items " << store.items.size() << "\n";
    std::cout << "on_hand " << total_on_hand << "\n";
    std::cout << "on_order " << total_on_order << "\n";
    std::cout << "reserved " << total_reserved << "\n";
    std::cout << "open_orders " << open_orders << "\n";
}

void show_value(const Store& store) {
    std::int64_t total = 0;
    for (const Item& item : store.items) {
        const std::int64_t worth = item.on_hand * item.cost;
        std::cout << item.sku << " " << item.on_hand << " x " << format_cents(item.cost) << " = " << format_cents(worth) << "\n";
        total = total + worth;
    }
    std::cout << "total " << format_cents(total) << "\n";
}

void show_status(const Store& store, std::size_t index) {
    std::int64_t open_orders = 0;
    for (const Order& order : store.orders) {
        if (order.item == index && order.open) {
            open_orders = open_orders + 1;
        }
    }
    const std::int64_t available = available_of(store.items[index]);
    std::cout << "sku " << store.items[index].sku << "\n";
    std::cout << "on_hand " << store.items[index].on_hand << "\n";
    std::cout << "on_order " << store.items[index].on_order << "\n";
    std::cout << "reserved " << store.items[index].reserved << "\n";
    std::cout << "available " << available << "\n";
    std::cout << "reorder_point " << store.items[index].low << "\n";
    std::cout << "target " << store.items[index].high << "\n";
    std::cout << "unit_cost " << format_cents(store.items[index].cost) << "\n";
    std::cout << "open_orders " << open_orders << "\n";
}

void show_history(const std::vector<Record>& records, const std::string& sku) {
    Store store = new_store();
    std::int64_t listed = 0;
    for (const Record& record : records) {
        apply_record(store, record);
        if (record.sku == sku && record.kind != "item" && record.kind != "order" && record.kind != "price") {
            const std::optional<std::size_t> index = find_item(store.items, sku);
            if (!index) {
                throw StockError{"unknown item"};
            }
            std::cout << "line " << record.line << " " << record.kind << " " << record.quantity << " -> " << store.items[*index].on_hand << "\n";
            listed = listed + 1;
        }
    }
    if (listed == 0) {
        std::cout << "no movements\n";
    }
}

void run_item_command(const std::vector<std::string>& words) {
    if (words.size() != 3) {
        throw StockError{"usage: " + words[0] + " <journal> <sku>"};
    }
    if (words[2].size() > 8) {
        throw StockError{"bad sku " + words[2]};
    }
    if (!sku_chars_ok(words[2])) {
        throw StockError{"bad sku " + words[2]};
    }
    const std::vector<Record> records = load_journal(words[1]);
    const Store store = build_store(records);
    const std::optional<std::size_t> index = find_item(store.items, words[2]);
    if (!index) {
        throw StockError{"unknown item " + words[2]};
    }
    if (words[0] == "status") {
        show_status(store, *index);
        return;
    }
    show_history(records, words[2]);
}

void run_command(const std::vector<std::string>& words) {
    if (words.empty()) {
        throw StockError{"usage: stock <command> <journal> [sku]"};
    }
    const std::string command = words[0];
    if (command == "history" || command == "status") {
        run_item_command(words);
        return;
    }
    if (command != "levels" && command != "reorder" && command != "orders" && command != "summary" && command != "value") {
        throw StockError{"unknown command " + command};
    }
    if (words.size() != 2) {
        throw StockError{"usage: " + command + " <journal>"};
    }
    const std::vector<Record> records = load_journal(words[1]);
    const Store store = build_store(records);
    if (command == "levels") {
        show_levels(store);
    } else if (command == "reorder") {
        show_reorder(store);
    } else if (command == "orders") {
        show_orders(store);
    } else if (command == "value") {
        show_value(store);
    } else {
        show_summary(store, records);
    }
}

int main(int argc, char** argv) {
    const std::vector<std::string> words(argv + 1, argv + argc);
    try {
        run_command(words);
    } catch (const StockError& error) {
        std::cout << error.message << "\n";
        return 1;
    }
    return 0;
}
