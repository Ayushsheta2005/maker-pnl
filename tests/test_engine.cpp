// Hand-worked and randomised checks of fills, queue position, latency,
// markouts and the exact P&L split.

#include "itch/ItchWriter.hpp"
#include "maker/Engine.hpp"

#include <cstdio>
#include <random>

using namespace maker;
using tickwire::itch::Writer;

static int failures = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); } } while (0)
#define EQ(a, b) do { ++checks; const auto va = (a); const auto vb = (b); if (!(va == vb)) { ++failures; \
    std::printf("FAIL %s:%d  %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, (long long)va, (long long)vb); } } while (0)

static constexpr std::uint64_t T0 = 36000 * kSec, END = 57600 * kSec;

static InstanceConfig cfg(FillRule r, std::uint64_t latency, std::uint64_t to = T0 + 100 * kSec) {
    InstanceConfig c;
    c.name = "t"; c.rule = r; c.latency = latency; c.from = T0; c.to = to; c.log_orders = true;
    return c;
}
static Engine run(const Writer& w, std::vector<InstanceConfig> c, Plant p = Plant::None) {
    Engine e(std::move(c), Model{}, T0 - 100 * kSec, END, p);
    e.run(w.bytes().data(), w.bytes().size());
    return e;
}
// Bid 10.00 x 300, ask 10.02 x 300, one order each.
static void open_book(Writer& w) {
    w.add(1, T0 - 10, 1, 'B', 300, "X", 100000);
    w.add(1, T0 - 10, 2, 'S', 300, "X", 100200);
}

// Worked by hand. We join behind 300 at 10.00. 300 trade (not us), a later
// order of 100 joins behind us, and the next 100 to trade are ours.
static void test_queue_then_fill() {
    Writer w;
    open_book(w);
    w.add(1, T0, 3, 'B', 50, "X", 99900);           // wakes the strategy: it joins with 300 ahead
    w.add(1, T0 + 1000, 4, 'B', 100, "X", 100000);  // behind us
    w.executed(1, T0 + 2000, 1, 200, 1);
    w.executed(1, T0 + 3000, 1, 100, 2);            // the queue ahead is now gone
    w.executed(1, T0 + 4000, 4, 60, 3);             // hits an order behind us, so really us
    w.del(1, T0 + 5000, 4);                         // bid drops to 9.99, mid 10.005
    w.add(1, T0 + 200 * kSec, 9, 'B', 1, "X", 99000);
    auto e = run(w, {cfg(FillRule::Queue, 0), cfg(FillRule::Front, 0), cfg(FillRule::Through, 0)});
    std::vector<Fill> f[3];
    for (auto& x : e.fills) f[x.inst].push_back(x);
    EQ(f[0].size(), 1u);
    EQ(f[0][0].ts, T0 + 4000);
    EQ(f[0][0].qty, 60u);
    EQ(f[0][0].side, 1);
    EQ(f[0][0].ahead_arrival, 300u);
    EQ(f[0][0].bid + f[0][0].ask, 200200u);         // mid 10.01 before the trade
    EQ(f[0][0].mid2[6], 99900u + 100200u);          // mid 10.005 one second later
    const auto& a = e.inst[0].acc;
    EQ(a.cash, -60LL * 2 * 100000);
    EQ(a.spread, 60LL * (200200 - 200000));         // 60 shares x 1 cent = $0.60 = 12000 units
    EQ(a.spread, 12000LL);
    EQ(e.inst[0].final_mid2, 200100LL);
    EQ(a.pnl_from_cash(200100), 6000LL);            // bought at 10.000, worth 10.005: $0.30
    EQ(a.pnl_from_parts(200100), 6000LL);
    EQ(f[1].size(), 3u);                            // always first: every one of the three trades fills it
    EQ(f[1][0].ts, T0 + 2000);
    EQ(f[1][0].qty, 100u);
    EQ(f[2].size(), 0u);                            // the level never traded through
}

// Cancels move us forward only when they were ahead of us.
static void test_cancel_ahead_and_behind() {
    Writer w;
    open_book(w);
    w.add(1, T0, 3, 'B', 100, "X", 99900);
    w.add(1, T0 + 1000, 4, 'B', 500, "X", 100000);
    w.del(1, T0 + 2000, 4);                         // behind: no help
    w.add(1, T0 + 2500, 5, 'B', 500, "X", 100000);
    w.cancel(1, T0 + 3000, 1, 250);                 // ahead: 50 left
    w.executed(1, T0 + 4000, 1, 50, 1);
    w.executed(1, T0 + 4000, 5, 30, 2);             // same incoming order reaches us
    auto e = run(w, {cfg(FillRule::Queue, 0)});
    EQ(e.fills.size(), 1u);
    EQ(e.fills[0].qty, 30u);
    EQ(e.fills[0].parent_shares, 80u);
    EQ(e.execs.size(), 2u);
    EQ(e.execs[0].parent, e.execs[1].parent);
    EQ(e.execs[0].behind, 500u);
    EQ(e.execs[1].behind, 0u);
    EQ(e.execs[0].level_before, 550u);
}

// The price falls while our cancel is in flight: slow is filled, fast is not.
static void test_latency_race() {
    Writer w;
    open_book(w);
    w.add(1, T0, 3, 'B', 100, "X", 99900);
    w.del(1, T0 + kMs, 1);                           // everyone else leaves 10.00
    w.add(1, T0 + kMs + 50 * kUs, 6, 'S', 400, "X", 100000);  // a seller arrives at 10.00
    auto e = run(w, {cfg(FillRule::Queue, 10 * kUs), cfg(FillRule::Queue, 100 * kUs), cfg(FillRule::Front, 100 * kUs), cfg(FillRule::PostOnly, 100 * kUs)});
    EQ(e.fills.size(), 1u);
    EQ(e.fills[0].inst, 1u);
    EQ(e.fills[0].reason, std::uint32_t(kLockFill));
    EQ(e.fills[0].qty, 100u);
    CHECK(e.fills[0].decision_ts + 100 * kUs < e.fills[0].ts);
}

// Zero latency may not react between two messages with the same timestamp.
static void test_no_reaction_inside_a_batch() {
    Writer w;
    open_book(w);
    w.add(1, T0, 3, 'B', 100, "X", 99900);
    w.executed(1, T0 + 1000, 1, 300, 1);             // clears 10.00...
    w.executed(1, T0 + 1000, 3, 100, 2);             // ...and trades at 9.99 in the same nanosecond
    auto e = run(w, {cfg(FillRule::Queue, 0)});
    EQ(e.fills.size(), 1u);
    EQ(e.fills[0].price, 100000u);
    EQ(e.fills[0].reason, std::uint32_t(kThroughFill));
    EQ(e.fills[0].parent_shares, 400u);
    EQ(e.execs[1].parent_levels, 2u);
}

static void test_hidden_and_post_only() {
    Writer w;
    open_book(w);
    w.add(1, T0, 3, 'B', 100, "X", 99900);
    w.trade(1, T0 + 1000, 'B', 40, "X", 100000, 1);  // hidden at our price, but 300 displayed ahead: not us
    w.trade(1, T0 + 2000, 'B', 40, "X", 99950, 2);   // hidden below our bid: we would have been first
    w.trade(1, T0 + 3000, 'B', 40, "X", 100100, 3);  // at the mid: side unknown
    auto e = run(w, {cfg(FillRule::Queue, 0)});
    EQ(e.fills.size(), 1u);
    EQ(e.fills[0].qty, 40u);
    EQ(e.fills[0].reason, std::uint32_t(kHiddenFill));
    EQ(e.execs.size(), 3u);
    EQ(e.execs[2].side, 0);

    Writer v;                                        // our bid arrives after the ask has come down to it
    open_book(v);
    v.add(1, T0, 3, 'B', 100, "X", 99900);
    v.del(1, T0 + 10, 1);
    v.add(1, T0 + 20, 4, 'S', 100, "X", 100000);
    auto g = run(v, {cfg(FillRule::Queue, kUs)});
    CHECK(g.inst[0].rejected >= 1);
    EQ(g.fills.size(), 0u);
}

// A cancel that lands in the same nanosecond as the seller is too late.
static void test_ties_go_to_the_market() {
    for (std::uint64_t early : {std::uint64_t(0), std::uint64_t(1)}) {
        Writer w;
        open_book(w);
        w.add(1, T0, 3, 'B', 100, "X", 99900);
        w.del(1, T0 + kMs, 1);                                       // we send a new price now
        w.add(1, T0 + kMs + 10 * kUs + early, 6, 'S', 400, "X", 100000);
        auto e = run(w, {cfg(FillRule::Queue, 10 * kUs)});
        EQ(e.fills.size(), early ? 0u : 1u);
    }
}

// Cancels behind us leave our place unchanged: a hidden trade at our price
// still belongs to the displayed shares ahead.
static void test_cancel_behind_keeps_our_place() {
    Writer w;
    open_book(w);
    w.add(1, T0, 3, 'B', 100, "X", 99900);
    w.add(1, T0 + 1000, 4, 'B', 500, "X", 100000);
    w.del(1, T0 + 2000, 4);
    w.trade(1, T0 + 3000, 'B', 40, "X", 100000, 1);
    w.del(1, T0 + 4000, 1);                                          // now nobody is ahead
    w.trade(1, T0 + 4000, 'B', 40, "X", 100000, 2);
    auto e = run(w, {cfg(FillRule::Queue, 0)});
    EQ(e.fills.size(), 1u);
    EQ(e.fills[0].ts, T0 + 4000);
}

// A rejected post-only order must not stay in the market.
static void test_rejected_order_never_fills() {
    Writer w;
    open_book(w);
    w.add(1, T0, 3, 'B', 100, "X", 99900);                           // we send 10.00
    w.del(1, T0 + 10, 1);
    w.add(1, T0 + 20, 4, 'S', 100, "X", 100000);                     // the ask is 10.00 when it arrives
    w.add(1, T0 + kUs + 5, 5, 'S', 100, "X", 100000);
    auto e = run(w, {cfg(FillRule::Queue, kUs)});
    EQ(e.fills.size(), 0u);
}

// The mid used for a markout is the one at that time, not a later one.
static void test_markout_time() {
    Writer w;
    open_book(w);
    w.executed(1, T0, 1, 10, 1);
    w.add(1, T0 + kSec, 7, 'B', 100, "X", 100100);                   // exactly one second later: counts
    w.del(1, T0 + kSec + 1, 7);                                      // 1 ns after: does not
    auto e = run(w, {});
    EQ(e.execs[0].mid2[5], 200200u);
    EQ(e.execs[0].mid2[6], 200300u);
    EQ(e.execs[0].mid2[7], 200200u);
}

// Random order flow: both P&L routes and the four-part split agree to the unit.
static void random_tape(Writer& w, std::uint64_t seed, int n) {
    std::mt19937_64 r(seed);
    struct O { std::uint64_t ref; bool buy; std::uint32_t px, sh; };
    std::vector<O> live;
    std::uint64_t ref = 1, ts = T0 - kSec;
    std::int64_t c = 1000;
    for (int i = 0; i < n; ++i) {
        if (r() % 4) ts += r() % (20 * kMs);
        if (r() % 50 == 0) c += (r() & 1) ? 1 : -1;
        const auto what = r() % 10;
        std::uint32_t bb = 0, ba = ~0u;
        for (auto& o : live) { if (o.buy) bb = std::max(bb, o.px); else ba = std::min(ba, o.px); }
        if (what < 5 || live.size() < 20) {
            const bool buy = r() & 1;
            std::uint32_t px = static_cast<std::uint32_t>(100 * (buy ? c - 1 - std::int64_t(r() % 4) : c + 1 + std::int64_t(r() % 4)));
            if (buy && px >= ba) px = ba - 100;
            if (!buy && px <= bb) px = bb + 100;
            const std::uint32_t sh = 1 + r() % 400;
            w.add(1, ts, ref, buy ? 'B' : 'S', sh, "X", px);
            live.push_back({ref++, buy, px, sh});
        } else if (what < 7) {
            const std::size_t k = r() % live.size();
            w.del(1, ts, live[k].ref);
            live.erase(live.begin() + std::ptrdiff_t(k));
        } else {  // incoming order: price-time priority
            const bool hit_bid = r() & 1;
            std::uint32_t left = 1 + r() % 900;
            while (left) {
                std::size_t k = live.size();
                for (std::size_t j = 0; j < live.size(); ++j)
                    if (live[j].buy == hit_bid && (k == live.size() || (hit_bid ? live[j].px > live[k].px : live[j].px < live[k].px))) k = j;
                if (k == live.size()) break;
                const std::uint32_t x = std::min(left, live[k].sh);
                w.executed(1, ts, live[k].ref, x, ref);
                left -= x;
                if (!(live[k].sh -= x)) live.erase(live.begin() + std::ptrdiff_t(k));
            }
        }
    }
}
static void test_accounting_random() {
    for (std::uint64_t seed = 1; seed <= 40; ++seed) {
        Writer w;
        random_tape(w, seed, 4000);
        std::vector<InstanceConfig> c;
        for (auto r : {FillRule::Front, FillRule::Queue, FillRule::Through, FillRule::PostOnly})
            for (std::uint64_t l : {std::uint64_t(0), kMs, 20 * kMs}) c.push_back(cfg(r, l, T0 + 30 * kSec));
        auto e = run(w, c);
        CHECK(e.fills.size() > 50);
        for (std::uint32_t i = 0; i < e.inst.size(); ++i) {
            const auto& s = e.inst[i];
            std::int64_t spread = 0, adverse = 0, inv = 0, pos = 0;
            for (const auto& f : e.fills) {
                if (f.inst != i) continue;
                const std::int64_t m0 = std::int64_t(f.bid) + f.ask, mh = f.mid2[6], q = std::int64_t(f.side) * f.qty;
                CHECK(f.decision_ts <= f.ts - s.cfg.latency);
                spread += q * (m0 - 2 * std::int64_t(f.price));
                adverse += q * (mh - m0);
                inv += q * (s.final_mid2 - mh);
                pos += q;
                EQ(std::int64_t(f.position), pos);
            }
            EQ(spread + adverse + inv, s.acc.pnl_from_cash(s.final_mid2));
            EQ(s.acc.pnl_from_parts(s.final_mid2), s.acc.pnl_from_cash(s.final_mid2));
            CHECK(s.acc.max_abs_position <= 500 + 200);
        }
    }
}

int main() {
    test_queue_then_fill();
    test_cancel_ahead_and_behind();
    test_latency_race();
    test_no_reaction_inside_a_batch();
    test_hidden_and_post_only();
    test_ties_go_to_the_market();
    test_cancel_behind_keeps_our_place();
    test_rejected_order_never_fills();
    test_markout_time();
    test_accounting_random();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
