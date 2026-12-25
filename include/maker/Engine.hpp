#pragma once
// One pass over one symbol's tape. It keeps the order book, records every real
// maker execution, and runs many simulated makers side by side on the same
// market.
//
// Time rule: messages sharing a nanosecond form a batch. Features are updated
// and decisions are made only when a batch is complete, and a decision made at
// T with latency L takes effect after every message stamped T+L or earlier.
// Nothing inside a batch can be reacted to inside that batch.

#include "itch/Itch.hpp"
#include "l3/L3Book.hpp"
#include "maker/Account.hpp"
#include "maker/Records.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <string>
#include <vector>

namespace maker {

using tickwire::itch::be32;
using tickwire::itch::be48;
using tickwire::itch::be64;

// PostOnly is Queue, except that an opposite order arriving at our price is
// assumed to be post-only and does not trade with us.
enum class FillRule { Front, Queue, Through, PostOnly };
enum class Plant { None, SameEvent, FutureMid };  // deliberate look-ahead bugs, used by tests only

// Linear score of a maker fill, per side. Directional features are multiplied
// by the side, so one set of weights serves bids and asks.
inline constexpr int kWeights = kFeatures + 1;  // + queue_frac
struct Model {
    double b0 = 0;
    double w[kWeights] = {};
    double score(const Feat& f, int side, double queue_frac) const {
        double s = b0;
        for (int i = 0; i < kFeatures; ++i) s += w[i] * (i < kVol10s ? side * f.v[i] : f.v[i]);
        return s + w[kFeatures] * queue_frac;
    }
};

struct InstanceConfig {
    std::string name;
    FillRule rule = FillRule::Queue;
    std::uint64_t latency = 0, from = 0, to = 0;
    std::int64_t max_position = 500;
    std::uint32_t size = 100;
    bool use_model = false;
    std::uint64_t signal_delay = 0;  // placebo: act on the signal this much later
    bool log_orders = false;
};

struct Quote {
    bool live = false;
    std::uint32_t price = 0, remaining = 0, ahead_arrival = 0;
    std::uint64_t ahead = 0, arrived = 0;
    std::uint32_t seq = 0;  // book orders numbered below this were here first
};

struct Action { std::uint64_t arrival; std::uint32_t price; };  // price 0 = cancel only

struct OrderLog { std::uint64_t arrived, ended; std::int32_t side; std::uint32_t price, size, filled; std::uint64_t ahead; std::uint64_t first_fill; };

struct Instance {
    InstanceConfig cfg;
    Account acc;
    Quote quote[2];               // 0 = bid, 1 = ask
    std::deque<Action> flight[2];
    std::uint32_t last_sent[2] = {0, 0};
    std::uint64_t sent = 0, rejected = 0, pulled_ns = 0, quoted_ns = 0;
    bool pull[2] = {false, false};
    std::deque<std::pair<std::uint64_t, std::array<bool, 2>>> pull_history;
    std::deque<std::pair<std::uint64_t, std::array<float, 2>>> frac_history;
    std::uint64_t last_batch = 0;
    std::int64_t final_mid2 = 0;
    bool finished = false;
    int log_open[2] = {-1, -1};
};

class Engine {
public:
    using Book = tickwire::l3::FastBook;

    Engine(std::vector<InstanceConfig> cfgs, Model model, std::uint64_t record_from, std::uint64_t end, Plant plant = Plant::None)
        : book_(1u << 17), model_(model), record_from_(record_from), end_(end), plant_(plant) {
        for (auto& c : cfgs) {
            max_latency_ = std::max(max_latency_, c.latency);
            inst.push_back(Instance{});
            inst.back().cfg = std::move(c);
        }
        states_.push_back({0, Feat{}});
    }

    void run(const std::uint8_t* data, std::size_t size) {
        tickwire::itch::FrameReader r(data, size);
        while (const std::uint8_t* m = r.next()) {
            const std::uint64_t ts = be48(m + 5);
            if (ts >= end_) break;
            advance(ts);
            on_message(m, ts);
            ++msg_;
        }
        advance(end_);
        settle_records(end_ + 1);
        for (auto& s : inst) if (!s.finished) finish(s, end_);
    }

    std::vector<Exec> execs;
    std::vector<Fill> fills;
    std::vector<OrderLog> orders;
    std::vector<Instance> inst;
    struct Second { std::uint32_t bid, ask, bid_size, ask_size; };
    std::vector<Second> grid;                 // the book at each whole second from 09:30
    struct Block { double dt = 0, spread = 0, depth = 0; };
    std::vector<Block> blocks = std::vector<Block>(78);  // 5-minute time-weighted averages from 09:30

private:
    static constexpr std::uint64_t kOpen = (9 * 3600 + 30 * 60) * kSec;
    struct Bbo { std::uint32_t bid = 0, ask = 0, bid_size = 0, ask_size = 0; bool operator==(const Bbo&) const = default; };

    Bbo bbo() const {
        const auto& b = book_.book(locate_);
        Bbo q;
        if (const auto* l = b.bids.best()) { q.bid = l->price; q.bid_size = static_cast<std::uint32_t>(l->shares); }
        if (const auto* l = b.asks.best()) { q.ask = l->price; q.ask_size = static_cast<std::uint32_t>(l->shares); }
        return q;
    }
    static bool ok(const Bbo& q) { return q.bid && q.ask > q.bid; }

    // ------------------------------------------------------------ time

    // Moves the clock to `ts`: closes the previous batch, then lets everything
    // due strictly before `ts` happen, in order.
    void advance(std::uint64_t ts) {
        if (ts <= now_) return;
        if (now_) close_batch();
        settle_records(ts);
        weigh_time(ts);
        for (auto& s : inst) {
            if (s.finished) continue;
            const bool ends = ts > s.cfg.to;
            deliver(s, ends ? s.cfg.to : ts);
            if (ends) finish(s, s.cfg.to);
        }
        now_ = ts;
    }

    void close_batch() {
        parent_open_ = false;
        cur_ = bbo();
        if (ok(cur_)) {
            valid_ = cur_;
            mid2_ = cur_.bid + cur_.ask;
            micro_ = micro(cur_);
        }
        update_state(now_);
        if (plant_ == Plant::SameEvent) {
            for (; planted_exec_ < execs.size(); ++planted_exec_) execs[planted_exec_].before = states_.back().second;
            for (; planted_fill_ < fills.size(); ++planted_fill_) fills[planted_fill_].before = fills[planted_fill_].decision = states_.back().second;
        }
        for (std::uint32_t i = 0; i < inst.size(); ++i) {
            Instance& s = inst[i];
            if (!s.finished && now_ >= s.cfg.from) decide(s);
        }
        const std::uint64_t keep = now_ > max_latency_ ? now_ - max_latency_ : 0;
        while (states_.size() > 1 && states_[1].first < keep) states_.pop_front();
    }

    static float micro(const Bbo& q) {
        const double total = double(q.bid_size) + q.ask_size;
        return static_cast<float>((q.ask - q.bid) / 2.0 * (double(q.bid_size) - q.ask_size) / total);
    }

    // Writes the mid at ts+h into every record whose ts+h is before `ts`.
    void settle_records(std::uint64_t ts) {
        for (int h = 0; h < kHorizons; ++h) {
            settle(execs, exec_cursor_[h], h, ts);
            settle(fills, fill_cursor_[h], h, ts);
        }
    }
    template <class V>
    void settle(V& v, std::size_t& c, int h, std::uint64_t ts) {
        for (; c < v.size() && v[c].ts + kHorizonNs[h] < ts; ++c) {
            v[c].mid2[h] = static_cast<std::uint32_t>(mid2_);
            v[c].micro[h] = micro_;
            if (plant_ == Plant::FutureMid && h == 3) {
                v[c].before.v[kRet1s] = static_cast<float>(mid2_ / 2.0 - (v[c].bid + v[c].ask) / 2.0);
                if constexpr (requires { v[c].decision; }) v[c].decision.v[kRet1s] = v[c].before.v[kRet1s];
            }
        }
    }

    void weigh_time(std::uint64_t ts) {
        while (kOpen + grid.size() * kSec < ts && grid.size() < 23400) grid.push_back({valid_.bid, valid_.ask, valid_.bid_size, valid_.ask_size});
        std::uint64_t t = std::max(now_, kOpen);
        while (t < ts && ok(cur_)) {
            const std::size_t b = (t - kOpen) / (300 * kSec);
            if (b >= blocks.size()) break;
            const std::uint64_t stop = std::min(ts, kOpen + (b + 1) * 300 * kSec);
            const double dt = double(stop - t);
            blocks[b].dt += dt;
            blocks[b].spread += dt * (cur_.ask - cur_.bid);
            blocks[b].depth += dt * (cur_.bid_size + cur_.ask_size) / 2.0;
            t = stop;
        }
    }

    // -------------------------------------------------------- features

    void update_state(std::uint64_t t) {
        const double dt = state_ts_ ? double(t - state_ts_) : 0;
        const double d100 = std::exp(-dt / 1e8), d1 = std::exp(-dt / 1e9), d10 = std::exp(-dt / 1e10);
        flow100_ = flow100_ * d100 + batch_flow_;
        flow1_ = flow1_ * d1 + batch_flow_;
        batch_flow_ = 0;
        // Order-flow imbalance (Cont, Kukanov, Stoikov): net change at the best prices.
        double e = 0;
        const Bbo& p = prev_, &q = cur_;
        if (p.bid && q.bid) e += (q.bid >= p.bid ? double(q.bid_size) : 0) - (q.bid <= p.bid ? double(p.bid_size) : 0);
        if (p.ask && q.ask) e -= (q.ask <= p.ask ? double(q.ask_size) : 0) - (q.ask >= p.ask ? double(p.ask_size) : 0);
        ofi100_ = ofi100_ * d100 + e;
        ofi1_ = ofi1_ * d1 + e;
        prev_ = cur_;
        const double mid = mid2_ / 2.0;
        if (!last_mid_) { ema_ = last_mid_ = mid; }
        ema_ = last_mid_ + (ema_ - last_mid_) * d1;  // the mid was last_mid_ since the previous batch
        var_ = var_ * d10 + (mid - last_mid_) * (mid - last_mid_);
        last_mid_ = mid;
        state_ts_ = t;

        Feat f;
        if (ok(cur_)) {
            double b5 = 0, a5 = 0;
            int n = 0;
            const auto& b = book_.book(locate_);
            b.bids.for_each_best_first([&](const auto& l) { b5 += double(l.shares); return ++n < 5; });
            n = 0;
            b.asks.for_each_best_first([&](const auto& l) { a5 += double(l.shares); return ++n < 5; });
            f.v[kImb1] = float((double(cur_.bid_size) - cur_.ask_size) / (double(cur_.bid_size) + cur_.ask_size));
            f.v[kImb5] = float((b5 - a5) / (b5 + a5));
            f.v[kMicro] = micro(cur_);
            f.v[kSpread] = float(cur_.ask - cur_.bid);
        }
        f.v[kFlow100ms] = float(flow100_);
        f.v[kFlow1s] = float(flow1_);
        f.v[kOfi100ms] = float(ofi100_);
        f.v[kOfi1s] = float(ofi1_);
        f.v[kRet1s] = float(mid - ema_);
        f.v[kVol10s] = float(std::sqrt(var_));
        states_.push_back({t, f});
    }

    // Latest value stamped strictly before `t`.
    template <class D>
    static const typename D::value_type* latest_before(const D& d, std::uint64_t t) {
        auto it = std::partition_point(d.begin(), d.end(), [&](const auto& x) { return x.first < t; });
        return it == d.begin() ? nullptr : &*(it - 1);
    }

    // -------------------------------------------------------- strategy

    // Share of the queue ahead of us; 1 when we would have to join at the back.
    float queue_frac(const Quote& q, bool bid) const {
        if (!q.live) return 1.f;
        const std::uint32_t best = bid ? cur_.bid : cur_.ask, size = bid ? cur_.bid_size : cur_.ask_size;
        if (q.price != best) return (bid ? q.price > best : q.price < best) ? 0.f : 1.f;
        return size ? std::min(1.f, float(q.ahead) / float(size)) : 0.f;
    }

    void decide(Instance& s) {
        const bool two = ok(cur_);
        const std::array<float, 2> frac = {queue_frac(s.quote[0], true), queue_frac(s.quote[1], false)};
        if (s.frac_history.empty() || s.frac_history.back().second != frac) s.frac_history.push_back({now_, frac});
        const std::uint64_t keep = now_ > s.cfg.latency ? now_ - s.cfg.latency : 0;
        while (s.frac_history.size() > 1 && s.frac_history[1].first < keep) s.frac_history.pop_front();

        if (s.cfg.use_model) {
            if (s.last_batch) {
                s.quoted_ns += 2 * (now_ - s.last_batch);
                s.pulled_ns += (now_ - s.last_batch) * (int(s.pull[0]) + int(s.pull[1]));
            }
            s.last_batch = now_;
            const Feat& f = states_.back().second;
            std::array<bool, 2> want = {two && model_.score(f, +1, frac[0]) < 0, two && model_.score(f, -1, frac[1]) < 0};
            if (s.cfg.signal_delay) {
                if (s.pull_history.empty() || s.pull_history.back().second != want) s.pull_history.push_back({now_, want});
                const std::uint64_t t = now_ - s.cfg.signal_delay;
                while (s.pull_history.size() > 1 && s.pull_history[1].first <= t) s.pull_history.pop_front();
                want = s.pull_history.front().first <= t ? s.pull_history.front().second : std::array<bool, 2>{true, true};  // no signal yet: stay out
            }
            s.pull[0] = want[0];
            s.pull[1] = want[1];
        }
        const std::int64_t pos = s.acc.position, cap = s.cfg.max_position;
        send(s, 0, two && pos < cap && !s.pull[0] ? cur_.bid : 0);
        send(s, 1, two && pos > -cap && !s.pull[1] ? cur_.ask : 0);
    }

    void send(Instance& s, int k, std::uint32_t want) {
        const Quote& q = s.quote[k];
        const std::uint32_t target = !s.flight[k].empty() ? s.last_sent[k] : q.live ? q.price : 0;
        if (target == want) return;
        s.last_sent[k] = want;
        s.flight[k].push_back({now_ + s.cfg.latency, want});
        s.sent += want != 0;
    }

    // Messages of ours that reach the exchange before `ts`. The book has not
    // changed since the last batch, so it is the book they meet.
    void deliver(Instance& s, std::uint64_t ts) {
        for (int k = 0; k < 2; ++k) {
            while (!s.flight[k].empty() && s.flight[k].front().arrival < ts) {
                const Action a = s.flight[k].front();
                s.flight[k].pop_front();
                Quote& q = s.quote[k];
                close_log(s, k, a.arrival);
                q.live = false;
                if (!a.price) continue;
                const Bbo b = bbo();
                if (k == 0 ? (b.ask && a.price >= b.ask) : (b.bid && a.price <= b.bid)) {
                    ++s.rejected;  // post-only: it would have taken liquidity
                    continue;
                }
                const auto& sb = book_.book(locate_);
                std::uint64_t there = 0;
                auto look = [&](const auto& l) { if (l.price == a.price) there = l.shares; return l.price != a.price; };
                if (k == 0) sb.bids.for_each_best_first(look);
                else sb.asks.for_each_best_first(look);
                q = {true, a.price, s.cfg.size, static_cast<std::uint32_t>(there), there, a.arrival, book_.next_seq()};
                if (s.cfg.log_orders) {
                    s.log_open[k] = static_cast<int>(orders.size());
                    orders.push_back({a.arrival, 0, k == 0 ? 1 : -1, a.price, s.cfg.size, 0, there, 0});
                }
            }
        }
    }

    void close_log(Instance& s, int k, std::uint64_t t) {
        if (s.log_open[k] >= 0) orders[std::size_t(s.log_open[k])].ended = t;
        s.log_open[k] = -1;
    }

    void finish(Instance& s, std::uint64_t t) {
        s.final_mid2 = mid2_;
        s.finished = true;
        for (int k = 0; k < 2; ++k) { close_log(s, k, t); s.quote[k].live = false; s.flight[k].clear(); }
    }

    // ----------------------------------------------------------- fills

    void fill(Instance& s, int k, std::uint32_t available, Reason why, const Bbo& before, std::uint32_t parent, std::uint32_t parent_shares) {
        Quote& q = s.quote[k];
        const std::uint32_t qty = std::min(q.remaining, available);
        if (!qty) return;
        const int side = k == 0 ? 1 : -1;
        const Bbo& b = ok(before) ? before : valid_;
        s.acc.fill(side, q.price, qty, std::int64_t(b.bid) + b.ask);
        Fill f{};
        f.ts = now_;
        f.age = now_ - q.arrived;
        f.msg = msg_;
        f.inst = static_cast<std::uint32_t>(&s - inst.data());
        f.side = side;
        f.reason = why;
        f.price = q.price;
        f.qty = qty;
        f.parent = parent;
        f.parent_shares = parent_shares;
        f.bid = b.bid; f.ask = b.ask; f.bid_size = b.bid_size; f.ask_size = b.ask_size;
        f.ahead_arrival = q.ahead_arrival;
        f.position = static_cast<std::int32_t>(s.acc.position);
        f.before = states_.back().second;
        const std::uint64_t cut = now_ > s.cfg.latency ? now_ - s.cfg.latency : 0;
        if (const auto* st = latest_before(states_, cut)) { f.decision = st->second; f.decision_ts = st->first; }
        const auto* fr = latest_before(s.frac_history, cut);
        f.queue_frac = fr ? fr->second[std::size_t(k)] : 1.f;
        if (s.log_open[k] >= 0) {
            OrderLog& o = orders[std::size_t(s.log_open[k])];
            o.filled += qty;
            if (!o.first_fill) o.first_fill = now_;
        }
        q.remaining -= qty;
        if (!q.remaining) { q.live = false; close_log(s, k, now_); }
        fills.push_back(f);
    }

    // A real order at `price` on side k (0 = bid) traded `shares`.
    void on_trade(int k, std::uint32_t price, std::uint32_t seq, std::uint32_t shares, bool hidden) {
        for (auto& s : inst) {
            Quote& q = s.quote[k];
            if (!q.live) continue;
            const bool worse = k == 0 ? price < q.price : price > q.price;
            const bool same = price == q.price;
            if (!worse && !same) continue;
            const Reason why = hidden ? kHiddenFill : worse ? kThroughFill : kQueueFill;
            bool hit = worse;
            if (same && s.cfg.rule == FillRule::Front) hit = true;
            if (same && (s.cfg.rule == FillRule::Queue || s.cfg.rule == FillRule::PostOnly)) {
                if (hidden) hit = q.ahead == 0;  // displayed shares trade before hidden ones
                else if (seq >= q.seq) hit = true;
                else q.ahead -= std::min<std::uint64_t>(q.ahead, shares);
            }
            if (hit) fill(s, k, shares, why, parent_bbo_, parent_, 0);
        }
    }

    // Shares left the queue without trading.
    void on_cancel(int k, std::uint32_t price, std::uint32_t seq, std::uint32_t shares) {
        for (auto& s : inst) {
            Quote& q = s.quote[k];
            if (q.live && q.price == price && seq < q.seq) q.ahead -= std::min<std::uint64_t>(q.ahead, shares);
        }
    }

    // A new order joined on side k. If it reaches our opposite quote it would
    // have traded with us, even though the tape shows it resting.
    void on_new_order(int k, std::uint32_t price, std::uint32_t shares) {
        const int o = 1 - k;
        for (auto& s : inst) {
            Quote& q = s.quote[o];
            if (!q.live || s.cfg.rule == FillRule::Front || s.cfg.rule == FillRule::PostOnly) continue;
            if (o == 0 ? price <= q.price : price >= q.price) fill(s, o, shares, kLockFill, bbo(), kNoParent, shares);
        }
    }

    // -------------------------------------------------------- messages

    // Starts or continues the incoming order that is trading now.
    void touch_parent(int passive_side, std::uint32_t price, std::uint32_t shares) {
        if (!parent_open_ || parent_side_ != passive_side) {
            parent_open_ = true;
            parent_side_ = passive_side;
            ++parent_;
            parent_bbo_ = bbo();
            if (!ok(parent_bbo_)) parent_bbo_ = valid_;
            parent_first_ = execs.size();
            parent_total_ = parent_levels_ = 0;
            parent_price_ = 0;
            parent_first_fill_ = fills.size();
        }
        parent_total_ += shares;
        if (price != parent_price_) {
            ++parent_levels_;
            parent_price_ = price;
            const auto& b = book_.book(locate_);
            level_before_ = 0;
            auto look = [&](const auto& l) { if (l.price == price) level_before_ = static_cast<std::uint32_t>(l.shares); return l.price != price; };
            if (passive_side > 0) b.bids.for_each_best_first(look);
            else if (passive_side < 0) b.asks.for_each_best_first(look);
        }
    }
    void finish_touch() {
        for (std::size_t i = parent_first_; i < execs.size(); ++i) { execs[i].parent_shares = parent_total_; execs[i].parent_levels = parent_levels_; }
        for (std::size_t i = parent_first_fill_; i < fills.size(); ++i) fills[i].parent_shares = parent_total_;
        batch_flow_ -= parent_side_ * double(parent_last_shares_);
    }

    void record(int side, std::uint32_t price, std::uint32_t shares, std::uint64_t age, std::uint32_t behind, std::uint32_t ahead, bool hidden) {
        if (now_ < record_from_) return;
        Exec e{};
        e.ts = now_; e.age = age; e.msg = msg_; e.price = price; e.shares = shares; e.parent = parent_;
        e.bid = parent_bbo_.bid; e.ask = parent_bbo_.ask; e.bid_size = parent_bbo_.bid_size; e.ask_size = parent_bbo_.ask_size;
        e.level_before = level_before_; e.behind = behind; e.ahead_arrival = ahead; e.side = side; e.hidden = hidden;
        e.before = states_.back().second;
        execs.push_back(e);
    }

    void on_message(const std::uint8_t* m, std::uint64_t ts) {
        switch (static_cast<char>(m[0])) {
        case 'A': case 'F': {
            const auto a = tickwire::itch::decode_add(m);
            locate_ = a.h.locate;
            add(a.ref, a.side == 'B' ? 0 : 1, a.shares, a.price, ts);
            break;
        }
        case 'E': case 'C': {
            const auto* o = book_.find(be64(m + 11));
            if (!o) break;
            const std::uint32_t shares = std::min(be32(m + 19), o->shares);
            if (m[0] == 'E' || m[31] == 'Y') {  // non-printable 'C' prints belong to a cross
                const int k = o->side, side = k == 0 ? 1 : -1;
                touch_parent(side, o->price, shares);
                on_trade(k, o->price, o->seq, shares, false);
                const Meta& meta = meta_[slot(o)];
                const auto& b = book_.book(locate_);
                std::uint64_t level = 0;
                auto look = [&](const auto& l) { if (l.price == o->price) level = l.shares; return l.price != o->price; };
                if (k == 0) b.bids.for_each_best_first(look);
                else b.asks.for_each_best_first(look);
                record(side, m[0] == 'E' ? o->price : be32(m + 32), shares, ts - meta.ts, static_cast<std::uint32_t>(level - o->shares), meta.ahead, false);
                parent_last_shares_ = shares;
                finish_touch();
            } else {
                on_cancel(o->side, o->price, o->seq, shares);
            }
            book_.reduce(o->ref, shares);
            break;
        }
        case 'X': {
            const auto* o = book_.find(be64(m + 11));
            if (!o) break;
            const std::uint32_t shares = std::min(be32(m + 19), o->shares);
            on_cancel(o->side, o->price, o->seq, shares);
            book_.reduce(o->ref, shares);
            break;
        }
        case 'D': {
            const auto* o = book_.find(be64(m + 11));
            if (!o) break;
            on_cancel(o->side, o->price, o->seq, o->shares);
            book_.remove(o->ref);
            break;
        }
        case 'U': {
            const auto u = tickwire::itch::decode_replace(m);
            const auto* o = book_.find(u.orig_ref);
            if (!o) break;
            const int k = o->side;
            on_cancel(k, o->price, o->seq, o->shares);
            book_.remove(u.orig_ref);
            add(u.new_ref, k, u.shares, u.price, ts);
            break;
        }
        case 'P': {  // trade against a hidden order; the side field is not informative
            const auto p = tickwire::itch::decode_trade(m);
            const Bbo b = parent_open_ ? parent_bbo_ : ok(bbo()) ? bbo() : valid_;
            const std::uint64_t twice = 2ull * p.price, mid2 = std::uint64_t(b.bid) + b.ask;
            const int side = twice < mid2 ? 1 : twice > mid2 ? -1 : 0;
            touch_parent(side, p.price, p.shares);
            if (side) on_trade(side > 0 ? 0 : 1, p.price, 0xFFFFFFFFu, p.shares, true);
            record(side, p.price, p.shares, 0, 0, 0, true);
            parent_last_shares_ = p.shares;
            finish_touch();
            break;
        }
        default: break;
        }
    }

    void add(std::uint64_t ref, int k, std::uint32_t shares, std::uint32_t price, std::uint64_t ts) {
        on_new_order(k, price, shares);
        if (!book_.add(ref, locate_, k == 0, shares, price)) return;
        const auto* o = book_.find(ref);
        const auto& b = book_.book(locate_);
        std::uint64_t level = 0;
        auto look = [&](const auto& l) { if (l.price == price) level = l.shares; return l.price != price; };
        if (k == 0) b.bids.for_each_best_first(look);
        else b.asks.for_each_best_first(look);
        const std::size_t i = slot(o);
        if (i >= meta_.size()) meta_.resize(i + 1024);
        meta_[i] = {ts, static_cast<std::uint32_t>(level - shares)};
    }

    struct Meta { std::uint64_t ts; std::uint32_t ahead; };
    std::size_t slot(const tickwire::l3::OrderNode* o) const { return static_cast<std::size_t>(o - &book_.node(0)); }

    Book book_;
    Model model_;
    std::uint64_t record_from_, end_, max_latency_ = 0;
    Plant plant_;
    std::uint16_t locate_ = 0;
    std::uint32_t msg_ = 0;
    std::uint64_t now_ = 0;
    std::vector<Meta> meta_;

    Bbo cur_, prev_, valid_;
    std::int64_t mid2_ = 0;
    float micro_ = 0;

    bool parent_open_ = false;
    int parent_side_ = 0;
    std::uint32_t parent_ = 0, parent_total_ = 0, parent_levels_ = 0, parent_price_ = 0, level_before_ = 0, parent_last_shares_ = 0;
    Bbo parent_bbo_;
    std::size_t parent_first_ = 0, parent_first_fill_ = 0;

    double batch_flow_ = 0, flow100_ = 0, flow1_ = 0, ofi100_ = 0, ofi1_ = 0, ema_ = 0, last_mid_ = 0, var_ = 0;
    std::uint64_t state_ts_ = 0;
    std::deque<std::pair<std::uint64_t, Feat>> states_;
    std::size_t exec_cursor_[kHorizons] = {}, fill_cursor_[kHorizons] = {};
    std::size_t planted_exec_ = 0, planted_fill_ = 0;
};

}  // namespace maker
