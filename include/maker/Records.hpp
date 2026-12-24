#pragma once
// Output records. Written as raw structs; `maker_run --dtypes` prints the
// layout so Python never has to guess an offset.

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace maker {

inline constexpr std::uint64_t kUs = 1'000, kMs = 1'000'000, kSec = 1'000'000'000;
inline constexpr int kHorizons = 10;
inline constexpr std::uint64_t kHorizonNs[kHorizons] = {0,          10 * kUs,  100 * kUs, 1 * kMs,  10 * kMs,
                                                        100 * kMs,  1 * kSec,  10 * kSec, 60 * kSec, 300 * kSec};

// What the maker could see. Positive always means "pressure upwards".
enum Feature { kImb1, kImb5, kMicro, kFlow100ms, kFlow1s, kOfi100ms, kOfi1s, kRet1s, kVol10s, kSpread, kFeatures };
inline constexpr const char* kFeatureName[kFeatures] = {"imb1",     "imb5",  "micro", "flow100ms", "flow1s",
                                                        "ofi100ms", "ofi1s", "ret1s", "vol10s",    "spread"};
struct Feat {
    float v[kFeatures] = {};
};

inline constexpr std::uint32_t kNoParent = 0xFFFFFFFFu;

// One execution of a real resting order.
struct Exec {
    std::uint64_t ts;
    std::uint64_t age;            // ns the order had been resting
    std::uint32_t msg;            // message number in the tape
    std::uint32_t price, shares;
    std::uint32_t parent;         // incoming-order number
    std::uint32_t parent_shares;  // its total size (known only afterwards)
    std::uint32_t parent_levels;  // price levels it traded at
    std::uint32_t bid, ask, bid_size, ask_size;  // just before the parent
    std::uint32_t level_before;   // shares at this price before the parent
    std::uint32_t behind;         // shares queued behind this order when it was hit
    std::uint32_t ahead_arrival;  // shares ahead of it when it joined
    std::int32_t side;            // +1 resting buy, -1 resting sell, 0 unknown (hidden at mid)
    std::uint32_t hidden;
    std::uint32_t pad;
    Feat before;                  // state strictly before `ts`
    std::uint32_t mid2[kHorizons];  // bid+ask at ts+h (0 = past the close)
    float micro[kHorizons];         // micro-price minus mid at ts+h, 1e-4 $
};

enum Reason : std::uint32_t { kQueueFill, kThroughFill, kLockFill, kHiddenFill };

// One fill of a simulated order.
struct Fill {
    std::uint64_t ts;
    std::uint64_t age;            // ns since our order arrived
    std::uint32_t msg;
    std::uint32_t inst;
    std::int32_t side;
    std::uint32_t reason;
    std::uint32_t price, qty;
    std::uint32_t parent, parent_shares;
    std::uint32_t bid, ask, bid_size, ask_size;
    std::uint32_t ahead_arrival;
    std::int32_t position;        // after the fill
    float queue_frac;             // share of the queue ahead of us, at decision time
    std::uint32_t pad;
    std::uint64_t decision_ts;    // time of the state in `decision`
    Feat before;                  // strictly before the fill (too late to act on)
    Feat decision;                // last state we could still have acted on
    std::uint32_t mid2[kHorizons];
    float micro[kHorizons];
};

inline void print_dtypes(std::FILE* f) {
    bool first = true;
    auto field = [&](const char* name, const char* type, std::size_t off, int n = 1) {
        std::fprintf(f, "%s[\"%s\",\"%s\",%zu,%d]", first ? "" : ",", name, type, off, n);
        first = false;
    };
#define F(S, m, t) field(#m, t, offsetof(S, m))
#define FA(S, m, t, n) field(#m, t, offsetof(S, m), n)
    std::fprintf(f, "{\"exec\":{\"size\":%zu,\"fields\":[", sizeof(Exec));
    F(Exec, ts, "<u8"); F(Exec, age, "<u8"); F(Exec, msg, "<u4"); F(Exec, price, "<u4"); F(Exec, shares, "<u4");
    F(Exec, parent, "<u4"); F(Exec, parent_shares, "<u4"); F(Exec, parent_levels, "<u4"); F(Exec, bid, "<u4");
    F(Exec, ask, "<u4"); F(Exec, bid_size, "<u4"); F(Exec, ask_size, "<u4"); F(Exec, level_before, "<u4");
    F(Exec, behind, "<u4"); F(Exec, ahead_arrival, "<u4"); F(Exec, side, "<i4"); F(Exec, hidden, "<u4");
    FA(Exec, before, "<f4", kFeatures); FA(Exec, mid2, "<u4", kHorizons); FA(Exec, micro, "<f4", kHorizons);
    first = true;
    std::fprintf(f, "]},\"fill\":{\"size\":%zu,\"fields\":[", sizeof(Fill));
    F(Fill, ts, "<u8"); F(Fill, age, "<u8"); F(Fill, msg, "<u4"); F(Fill, inst, "<u4"); F(Fill, side, "<i4");
    F(Fill, reason, "<u4"); F(Fill, price, "<u4"); F(Fill, qty, "<u4"); F(Fill, parent, "<u4");
    F(Fill, parent_shares, "<u4"); F(Fill, bid, "<u4"); F(Fill, ask, "<u4"); F(Fill, bid_size, "<u4");
    F(Fill, ask_size, "<u4"); F(Fill, ahead_arrival, "<u4"); F(Fill, position, "<i4"); F(Fill, queue_frac, "<f4");
    F(Fill, decision_ts, "<u8"); FA(Fill, before, "<f4", kFeatures); FA(Fill, decision, "<f4", kFeatures);
    FA(Fill, mid2, "<u4", kHorizons); FA(Fill, micro, "<f4", kHorizons);
    std::fprintf(f, "]},\"horizons_ns\":[");
    for (int i = 0; i < kHorizons; ++i) std::fprintf(f, "%s%llu", i ? "," : "", static_cast<unsigned long long>(kHorizonNs[i]));
    std::fprintf(f, "],\"features\":[");
    for (int i = 0; i < kFeatures; ++i) std::fprintf(f, "%s\"%s\"", i ? "," : "", kFeatureName[i]);
    std::fprintf(f, "]}\n");
#undef F
#undef FA
}

}  // namespace maker
