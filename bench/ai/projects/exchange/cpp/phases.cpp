// phases: market phases, the stop check, the resume of a halt and expiry (phases.hpp).

#include "phases.hpp"

#include <array>
#include <utility>

#include "accounts.hpp"

namespace {

const std::array<std::pair<const char*, const char*>, 6> transitions{{
    {"closed", "auction"},
    {"auction", "continuous"},
    {"continuous", "halted"},
    {"continuous", "auction"},
    {"continuous", "closed"},
    {"halted", "continuous"},
}};

bool stop_holds(const Order& order, Int mark) {
    if (order.side == "buy") {
        return mark >= order.stop;
    }
    return mark <= order.stop;
}

bool allowed(const std::string& from, const std::string& to) {
    for (const auto& [a, b] : transitions) {
        if (from == a && to == b) {
            return true;
        }
    }
    return false;
}

}  // namespace

bool is_phase(const std::string& name) {
    return name == "closed" || name == "auction" || name == "continuous" || name == "halted";
}

void check_stops(Exchange& ex, Instrument& inst, Lines& out) {
    while (inst.phase == "continuous") {
        reprice(ex, inst, out);
        Order* found = nullptr;
        for (Order* order : open_orders(ex, inst.sym, "")) {
            if (order->status == "stop-waiting" && stop_holds(*order, inst.mark())) {
                found = order;
                break;
            }
        }
        if (found == nullptr) {
            return;
        }
        found->status = "triggered";
        out.push_back("order " + std::to_string(found->id) + " triggered");
        activate(ex, *found, out);
    }
}

void activate_checked(Exchange& ex, Order& order, Lines& out) {
    activate(ex, order, out);
    check_stops(ex, ex.instruments.at(order.sym), out);
}

std::optional<std::string> set_phase(Exchange& ex, Instrument& inst, const std::string& phase,
                                     Lines& out) {
    if (!allowed(inst.phase, phase)) {
        return "cannot go from " + inst.phase + " to " + phase;
    }
    const std::string old = inst.phase;
    inst.phase = phase;
    out.push_back("phase " + inst.sym + " " + phase);
    if (old == "auction") {
        uncross(ex, inst, out);
        check_stops(ex, inst, out);
    } else if (old == "halted") {
        check_stops(ex, inst, out);
        for (Order* order : open_orders(ex, inst.sym, "")) {
            if (order->status == "new") {
                activate_checked(ex, *order, out);
            }
        }
    }
    return std::nullopt;
}

void advance_clock(Exchange& ex, Int time, Lines& out) {
    ex.clock = time;
    out.push_back("clock " + std::to_string(time));
    for (auto& [id, order] : ex.orders) {
        if (is_open(order.status) && order.expire > 0 && order.expire <= time) {
            close_order(ex, order, "expired");
            out.push_back("order " + std::to_string(id) + " expired");
        }
    }
}
