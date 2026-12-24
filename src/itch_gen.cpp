// Synthetic market with a known answer, as a real ITCH file.
//
// Trades arrive at random. With probability alpha a trade is informed: 1 ms
// later the public value, and every quote, moves `jump` ticks in the trade's
// direction. Other trades carry no information. Unrelated jumps also happen.
// So the true price impact at 1 s is alpha * jump ticks, and a maker with half
// spread h breaks even before rebates exactly when h = alpha * jump.
// (This is the zero-profit condition of Glosten and Milgrom.)
//
// usage: itch_gen OUT.itch [--seed N] [--trades-per-second X] [--alpha-scale X]

#include "itch/ItchWriter.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace tickwire;
constexpr std::uint64_t kSec = 1'000'000'000ull;

struct Sym { const char* name; std::uint16_t loc; std::uint32_t spread_ticks; double alpha; int jump; };

struct Order { std::uint64_t ref; std::uint32_t shares; };
struct Market {
    Sym s;
    std::int64_t bid;                  // in ticks (cents)
    std::deque<Order> level[2][3];     // side, depth, FIFO
    std::uint64_t next_trade = 0, next_churn = 0, next_jump = 0, pending_at = 0;
    int pending_dir = 0;
};

int main(int argc, char** argv) {
    std::string out;
    std::uint64_t seed = 7;
    double tps = 1.0, scale = 1.0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--seed") seed = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--trades-per-second") tps = std::atof(argv[++i]);
        else if (a == "--alpha-scale") scale = std::atof(argv[++i]);
        else out = a;
    }
    std::mt19937_64 rng(seed);
    auto uni = [&] { return std::uniform_real_distribution<>(0, 1)(rng); };
    auto expo = [&](double rate) { return static_cast<std::uint64_t>(std::exponential_distribution<>(rate)(rng) * 1e9) + 1; };
    auto lot = [&] { return static_cast<std::uint32_t>(100 * (1 + rng() % 5)); };
    itch::Writer w;
    std::uint64_t ref = 1, match = 1;
    // Half spread is spread/2 ticks; impact is alpha*jump ticks.
    std::vector<Market> mk;
    const Sym syms[] = {{"TICKA", 1, 1, 0.30, 1}, {"TICKB", 2, 1, 0.70, 1}, {"MEDA", 3, 3, 0.30, 2},
                        {"MEDB", 4, 3, 0.60, 3},  {"WIDEA", 5, 8, 0.25, 4}, {"WIDEB", 6, 8, 0.60, 5}};
    const std::uint64_t open = 9 * 3600 * kSec + 25 * 60 * kSec, end = 16 * 3600 * kSec;
    for (auto s : syms) {
        s.alpha = std::min(1.0, s.alpha * scale);
        w.stock_directory(s.loc, open - 10 * kSec, s.name);
        w.trading_action(s.loc, open - 9 * kSec, s.name, 'T');
        mk.push_back({s, 5000 + 500 * s.loc, {}, 0, 0, 0, 0, 0});
    }
    auto price = [](const Market& m, int side, int d) {
        return static_cast<std::uint32_t>(100 * (side == 0 ? m.bid - d : m.bid + m.s.spread_ticks + d));
    };
    auto add = [&](Market& m, int side, int d, std::uint64_t t) {
        const std::uint32_t q = lot();
        w.add(m.s.loc, t, ref, side == 0 ? 'B' : 'S', q, m.s.name, price(m, side, d));
        m.level[side][d].push_back({ref++, q});
    };
    // All quotes move by `dir` ticks: cancel the losing side first so the book never crosses.
    auto shift = [&](Market& m, int dir, std::uint64_t t) {
        const int first = dir > 0 ? 1 : 0;
        m.bid += dir;
        for (int side : {first, 1 - first})
            for (int d = side == first ? 2 : 0; side == first ? d >= 0 : d < 3; side == first ? --d : ++d) {
                for (auto& o : m.level[side][d]) {
                    w.replace(m.s.loc, t, o.ref, ref, o.shares, price(m, side, d));
                    o.ref = ref++;
                }
            }
    };
    auto trade = [&](Market& m, int side, std::uint64_t t) {  // hits resting orders on `side`
        std::uint32_t left = lot();
        if (uni() < 0.02) {  // a hidden order at the same price takes it
            w.trade(m.s.loc, t, 'B', left, m.s.name, price(m, side, 0) + (side == 0 ? 50 : -50), match++);
            return;
        }
        auto& q = m.level[side][0];
        while (left && !q.empty()) {
            const std::uint32_t x = std::min(left, q.front().shares);
            w.executed(m.s.loc, t, q.front().ref, x, match++);
            left -= x;
            if (!(q.front().shares -= x)) q.pop_front();
        }
        while (q.size() < 4) add(m, side, 0, t + 5000);  // makers refill 5 us later
    };
    for (auto& m : mk) {
        for (int side = 0; side < 2; ++side)
            for (int d = 0; d < 3; ++d)
                for (int n = 0; n < 8; ++n) add(m, side, d, open + m.s.loc);
        m.next_trade = open + expo(tps);
        m.next_churn = open + expo(4 * tps);
        m.next_jump = open + expo(0.2);
    }
    for (std::uint64_t now = 0;;) {
        Market* best = nullptr;
        std::uint64_t t = end;
        for (auto& m : mk) {
            std::uint64_t x = std::min({m.next_trade, m.next_churn, m.next_jump});
            if (m.pending_dir) x = std::min(x, m.pending_at);
            if (x < t) { t = x; best = &m; }
        }
        if (!best) break;
        now = std::max(t, now + 10'000);  // leave room for the refill messages
        Market& m = *best;
        if (m.pending_dir && m.pending_at == t) {
            shift(m, m.pending_dir * m.s.jump, now);
            m.pending_dir = 0;
        } else if (m.next_trade == t) {
            const int side = rng() & 1;
            const bool informed = !m.pending_dir && uni() < m.s.alpha;
            trade(m, side, now);
            if (informed) { m.pending_dir = side == 0 ? -1 : 1; m.pending_at = now + 1'000'000; }
            m.next_trade = now + expo(tps) + 2'000'000;
        } else if (m.next_churn == t) {
            const int side = rng() & 1, d = int(rng() % 3);
            auto& q = m.level[side][d];
            if (q.size() > 6) {
                const std::size_t i = rng() % q.size();
                w.del(m.s.loc, now, q[i].ref);
                q.erase(q.begin() + std::ptrdiff_t(i));
            } else add(m, side, d, now);
            m.next_churn = now + expo(4 * tps);
        } else {
            shift(m, (rng() & 1) ? 1 : -1, now);
            m.next_jump = now + expo(0.2);
        }
    }
    std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(w.bytes().data()), std::streamsize(w.bytes().size()));
    std::printf("wrote %s: %.1f MB\n", out.c_str(), double(w.bytes().size()) / 1e6);
    return 0;
}
