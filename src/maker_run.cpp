// Runs the engine over one tape.
//
// usage: maker_run TAPE OUTPREFIX --instances FILE.csv [--weights FILE.csv --symbol S]
//                  [--record-from SECONDS] [--no-execs] [--plant same_event|future_mid]
//        maker_run --dtypes

#include "maker/Engine.hpp"

#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>

using namespace maker;

static std::vector<std::vector<std::string>> read_csv(const std::string& path) {
    std::ifstream in(path);
    if (!in) { std::cerr << "cannot open " << path << "\n"; std::exit(1); }
    std::vector<std::vector<std::string>> rows;
    std::string line;
    std::getline(in, line);  // header
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::vector<std::string> r;
        std::stringstream ss(line);
        for (std::string f; std::getline(ss, f, ',');) r.push_back(f);
        rows.push_back(r);
    }
    return rows;
}

template <class T>
static void dump(const std::string& path, const std::vector<T>& v) {
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size() * sizeof(T)));
}

int main(int argc, char** argv) {
    if (argc == 2 && !std::strcmp(argv[1], "--dtypes")) { print_dtypes(stdout); return 0; }
    if (argc < 3) { std::cerr << "usage: maker_run TAPE OUTPREFIX --instances FILE ...\n"; return 2; }
    const std::string tape = argv[1], out = argv[2];
    std::string inst_file, weight_file, symbol;
    std::uint64_t record_from = (9 * 3600 + 35 * 60) * kSec;
    bool write_execs = true;
    Plant plant = Plant::None;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--instances") inst_file = argv[++i];
        else if (a == "--weights") weight_file = argv[++i];
        else if (a == "--symbol") symbol = argv[++i];
        else if (a == "--record-from") record_from = std::stoull(argv[++i]) * kSec;
        else if (a == "--no-execs") write_execs = false;
        else if (a == "--plant") plant = std::string(argv[++i]) == "same_event" ? Plant::SameEvent : Plant::FutureMid;
        else { std::cerr << "unknown option " << a << "\n"; return 2; }
    }
    // name,rule,latency_ns,from_s,to_s,max_position,size,model,signal_delay_ns,log
    std::vector<InstanceConfig> cfg;
    for (const auto& r : read_csv(inst_file)) {
        InstanceConfig c;
        c.name = r.at(0);
        c.rule = r.at(1) == "front" ? FillRule::Front : r.at(1) == "through" ? FillRule::Through : r.at(1) == "postonly" ? FillRule::PostOnly : FillRule::Queue;
        c.latency = std::stoull(r.at(2));
        c.from = std::stoull(r.at(3)) * kSec;
        c.to = std::stoull(r.at(4)) * kSec;
        c.max_position = std::stoll(r.at(5));
        c.size = static_cast<std::uint32_t>(std::stoul(r.at(6)));
        c.use_model = r.at(7) == "1";
        c.signal_delay = std::stoull(r.at(8));
        c.log_orders = r.at(9) == "1";
        cfg.push_back(c);
    }
    Model model;
    if (!weight_file.empty()) {
        bool found = false;
        for (const auto& r : read_csv(weight_file)) {
            if (r.at(0) != symbol) continue;
            found = true;
            model.b0 = std::stod(r.at(1));
            for (int i = 0; i < kWeights; ++i) model.w[i] = std::stod(r.at(std::size_t(i) + 2));
        }
        if (!found) { std::cerr << "no weights for " << symbol << "\n"; return 1; }
    }
    std::ifstream in(tape, std::ios::binary);
    const std::vector<char> data((std::istreambuf_iterator<char>(in)), {});
    Engine e(cfg, model, record_from, 16 * 3600 * kSec, plant);
    e.run(reinterpret_cast<const std::uint8_t*>(data.data()), data.size());

    if (write_execs) {
        dump(out + ".exec.bin", e.execs);
        dump(out + ".grid.bin", e.grid);
        std::ofstream b(out + ".blocks.csv");
        b << "block,seconds,avg_spread_1e4,avg_depth\n";
        for (std::size_t i = 0; i < e.blocks.size(); ++i) {
            const auto& x = e.blocks[i];
            b << i << "," << x.dt / 1e9 << "," << (x.dt ? x.spread / x.dt : 0) << "," << (x.dt ? x.depth / x.dt : 0) << "\n";
        }
    }
    dump(out + ".fill.bin", e.fills);
    if (!e.orders.empty()) {
        std::ofstream o(out + ".orders.csv");
        o << "arrived,ended,side,price,size,ahead,filled,first_fill\n";
        for (const auto& x : e.orders)
            o << x.arrived << "," << x.ended << "," << x.side << "," << x.price << "," << x.size << "," << x.ahead << "," << x.filled << "," << x.first_fill << "\n";
    }
    std::ofstream s(out + ".summary.csv");
    s << "inst,name,fills,shares,position,final_mid2,cash,spread,pnl_cash,pnl_parts,max_abs_position,sent,rejected,quoted_ns,pulled_ns\n";
    for (std::size_t i = 0; i < e.inst.size(); ++i) {
        const auto& x = e.inst[i];
        s << i << "," << x.cfg.name << "," << x.acc.fills << "," << x.acc.shares << "," << x.acc.position << "," << x.final_mid2 << ","
          << x.acc.cash << "," << x.acc.spread << "," << x.acc.pnl_from_cash(x.final_mid2) << "," << x.acc.pnl_from_parts(x.final_mid2) << ","
          << x.acc.max_abs_position << "," << x.sent << "," << x.rejected << "," << x.quoted_ns << "," << x.pulled_ns << "\n";
    }
    return 0;
}
