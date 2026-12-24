#pragma once
// Integer P&L. The unit is 5e-5 dollars (half of ITCH's 1e-4), so
//   price * shares  ->  2 * price * shares
//   mid * shares    ->  (bid + ask) * shares
// and a rebate of $0.0020 is 40 units per share. Nothing is ever rounded.

#include <cstdint>
#include <cstdlib>

namespace maker {

struct Account {
    std::int64_t position = 0;
    std::int64_t cash = 0;       // from trades only
    std::int64_t spread = 0;     // sum of side * qty * (mid before the order - price)
    std::int64_t inventory = 0;  // sum of position * change in mid
    std::int64_t shares = 0, fills = 0, max_abs_position = 0;
    std::int64_t mark = 0;       // mid2 the position was last valued at

    // Revalues the position at a new mid. Call before any fill at that mid.
    void mark_to(std::int64_t mid2) {
        inventory += position * (mid2 - mark);
        mark = mid2;
    }
    void fill(int side, std::int64_t price, std::int64_t qty, std::int64_t mid2_before) {
        mark_to(mid2_before);
        spread += side * qty * (mid2_before - 2 * price);
        cash -= side * qty * 2 * price;
        position += side * qty;
        shares += qty;
        ++fills;
        max_abs_position = std::max<std::int64_t>(max_abs_position, std::llabs(position));
    }
    // Two routes to the same number, both before rebates.
    std::int64_t pnl_from_cash(std::int64_t mid2) const { return cash + position * mid2; }
    std::int64_t pnl_from_parts(std::int64_t mid2) const { return spread + inventory + position * (mid2 - mark); }
};

}  // namespace maker
