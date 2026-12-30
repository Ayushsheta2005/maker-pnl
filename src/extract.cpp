// Streams the raw ITCH day and writes one small ITCH file ("tape") per chosen
// symbol. Two steps, both with a fixed read buffer (the file is never loaded):
//   1. read up to 10:00, build every NASDAQ-listed book, and choose symbols
//      using 09:30-10:00 only (rule in PLAN.md);
//   2. read the day once and copy the chosen symbols' messages.
//
// FILE may be the .gz as NASDAQ publishes it; it is unpacked while streaming.
//
// usage: extract FILE OUTDIR [--per-group 14] [--symbols A,B,...] [--min-coverage 0.95]

#include "itch/Itch.hpp"
#include "l3/L3Book.hpp"

#include <algorithm>
#include <zlib.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace tickwire;

constexpr std::uint64_t kSec = 1'000'000'000ull;
constexpr std::uint64_t kSelFrom = (9 * 3600 + 30 * 60) * kSec, kSelTo = 10 * 3600 * kSec, kEnd = 16 * 3600 * kSec;

// Frame-by-frame reader with an 8 MB buffer. gzread also reads plain files.
class Stream {
public:
    explicit Stream(const std::string& path) : f_(gzopen(path.c_str(), "rb")), buf_(8u << 20) {
        if (!f_) { std::perror(path.c_str()); std::exit(1); }
        gzbuffer(f_, 1u << 20);
    }
    ~Stream() { gzclose(f_); }
    // Returns the frame (2-byte length included) or nullptr at the end.
    const std::uint8_t* next(std::size_t& len) {
        while (true) {
            if (end_ - pos_ < 2 && !fill(2)) return nullptr;
            len = itch::be16(&buf_[pos_]);
            if (end_ - pos_ < 2 + len && !fill(2 + len)) return nullptr;
            const std::uint8_t* p = &buf_[pos_];
            pos_ += 2 + len;
            ++messages;
            if (len && itch::kMessageLength[p[2]] == len) return p;
            ++malformed;
        }
    }
    std::uint64_t messages = 0, malformed = 0;

private:
    bool fill(std::size_t need) {
        std::memmove(buf_.data(), &buf_[pos_], end_ - pos_);
        end_ -= pos_;
        pos_ = 0;
        while (end_ < buf_.size()) {
            const int n = gzread(f_, &buf_[end_], static_cast<unsigned>(buf_.size() - end_));
            int err = Z_OK;
            const char* why = gzerror(f_, &err);
            if (n < 0 || err != Z_OK) { std::fprintf(stderr, "damaged or cut-off input: %s\n", why); std::exit(1); }
            if (n == 0) break;
            end_ += static_cast<std::size_t>(n);
        }
        return end_ >= need;
    }
    gzFile f_;
    std::vector<std::uint8_t> buf_;
    std::size_t pos_ = 0, end_ = 0;
};

struct Stat {
    std::string sym;
    bool listed = false;   // NASDAQ-listed (market category Q, G or S)
    bool trading = false;
    std::uint64_t last = kSelFrom, covered = 0, execs = 0;
    std::uint32_t bid = 0, ask = 0;
    double spread_time = 0;  // 1e-4 $ x ns
};

int main(int argc, char** argv) {
    std::vector<std::string> pos;
    std::set<std::string> forced;
    std::size_t per_group = 14;
    double min_cov = 0.95;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--per-group") per_group = std::strtoul(argv[++i], nullptr, 10);
        else if (a == "--min-coverage") min_cov = std::atof(argv[++i]);
        else if (a == "--symbols") {
            std::stringstream ss(argv[++i]);
            for (std::string s; std::getline(ss, s, ',');) forced.insert(s);
        } else pos.push_back(a);
    }
    if (pos.size() != 2) { std::fprintf(stderr, "usage: extract FILE OUTDIR [--per-group N] [--symbols A,B]\n"); return 2; }
    const std::string out = pos[1];
    std::filesystem::create_directories(out + "/tapes");

    std::vector<Stat> st(1u << 16);
    {
        auto book = std::make_unique<l3::FastBook>(1u << 21);
        Stream in(pos[0]);
        std::size_t len;
        while (const std::uint8_t* f = in.next(len)) {
            const std::uint8_t* m = f + 2;
            const std::uint16_t loc = itch::be16(m + 1);
            const std::uint64_t ts = itch::be48(m + 5);
            if (ts >= kSelTo) break;
            Stat& s = st[loc];
            const char t = static_cast<char>(m[0]);
            if (t == 'R') {
                const auto d = itch::decode_stock_directory(m);
                s.sym = std::string(itch::symbol_view(d.stock));
                s.listed = std::strchr("QGS", d.market_category) != nullptr;
                continue;
            }
            if (t == 'H') { s.trading = itch::decode_trading_action(m).state == 'T'; continue; }
            if (!s.listed || !std::strchr("AFECXDU", t)) continue;
            switch (t) {
            case 'A': case 'F': { const auto a = itch::decode_add(m); book->add(a.ref, loc, a.side == 'B', a.shares, a.price); break; }
            case 'E': case 'C': {
                const bool counts = t == 'E' || m[31] == 'Y';
                book->reduce(itch::be64(m + 11), itch::be32(m + 19));
                if (ts >= kSelFrom && counts) ++s.execs;
                break;
            }
            case 'X': book->reduce(itch::be64(m + 11), itch::be32(m + 19)); break;
            case 'D': book->remove(itch::be64(m + 11)); break;
            case 'U': { const auto u = itch::decode_replace(m); book->replace(u.orig_ref, u.new_ref, u.shares, u.price); break; }
            }
            const auto& b = book->book(loc);
            const std::uint32_t nb = b.bids.best() ? b.bids.best()->price : 0, na = b.asks.best() ? b.asks.best()->price : 0;
            if (nb != s.bid || na != s.ask) {
                if (ts > s.last) {
                    if (s.bid && s.ask > s.bid) { s.covered += ts - s.last; s.spread_time += double(s.ask - s.bid) * double(ts - s.last); }
                    s.last = ts;
                }
                s.bid = nb;
                s.ask = na;
            }
        }
    }
    struct Pick { double spread, cov, mid; std::uint64_t execs; std::uint16_t loc; int group; bool chosen; };
    std::vector<Pick> picks;
    for (std::uint32_t l = 0; l < st.size(); ++l) {
        Stat& s = st[l];
        if (!s.listed || !s.trading || !s.bid || s.ask <= s.bid) continue;
        s.covered += kSelTo - s.last;
        s.spread_time += double(s.ask - s.bid) * double(kSelTo - s.last);
        const double cov = double(s.covered) / double(kSelTo - kSelFrom), mid = (s.bid + s.ask) / 2e4;
        const double sp = s.spread_time / double(s.covered) / 100.0;  // cents
        if (mid < 5 || cov < min_cov) continue;
        picks.push_back({sp, cov, mid, s.execs, std::uint16_t(l), sp <= 1.2 ? 0 : sp <= 5 ? 1 : 2, false});
    }
    std::sort(picks.begin(), picks.end(), [](const Pick& a, const Pick& b) {
        return a.group != b.group ? a.group < b.group : a.execs != b.execs ? a.execs > b.execs : a.loc < b.loc;
    });
    std::size_t taken[3] = {0, 0, 0};
    for (auto& p : picks) {
        p.chosen = forced.empty() ? taken[p.group] < per_group : forced.count(st[p.loc].sym) > 0;
        taken[p.group] += p.chosen;
    }
    static const char* kGroup[] = {"tick", "medium", "wide"};
    std::FILE* sel = std::fopen((out + "/symbols.csv").c_str(), "w");
    std::fprintf(sel, "symbol,locate,group,mid,avg_spread_cents,executions,coverage\n");
    std::vector<std::FILE*> file(1u << 16, nullptr);
    for (const auto& p : picks) {
        if (!p.chosen) continue;
        const Stat& s = st[p.loc];
        std::fprintf(sel, "%s,%u,%s,%.2f,%.3f,%llu,%.4f\n", s.sym.c_str(), p.loc, kGroup[p.group], p.mid, p.spread,
                     static_cast<unsigned long long>(p.execs), p.cov);
        file[p.loc] = std::fopen((out + "/tapes/" + s.sym + ".itch").c_str(), "wb");
        std::setvbuf(file[p.loc], nullptr, _IOFBF, 1u << 20);
    }
    std::fclose(sel);
    std::printf("eligible %zu, chosen %zu tick / %zu medium / %zu wide\n", picks.size(), taken[0], taken[1], taken[2]);

    std::uint64_t kept = 0, bytes = 0;
    Stream in(pos[0]);
    std::size_t len;
    while (const std::uint8_t* f = in.next(len)) {
        const std::uint8_t* m = f + 2;
        if (itch::be48(m + 5) >= kEnd) break;
        std::FILE* o = file[itch::be16(m + 1)];
        if (!o || !std::strchr("RHAFECXDUPQB", m[0])) continue;
        std::fwrite(f, 1, len + 2, o);
        ++kept;
        bytes += len + 2;
    }
    for (auto* o : file) if (o) std::fclose(o);
    std::printf("read %llu messages (%llu malformed) to 16:00, kept %llu (%.0f MB)\n", static_cast<unsigned long long>(in.messages),
                static_cast<unsigned long long>(in.malformed), static_cast<unsigned long long>(kept), double(bytes) / 1e6);
    return 0;
}
