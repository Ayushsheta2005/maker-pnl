# maker-pnl: state at pause (25 Dec 2026, ~03:50)

Project: quant/projects/maker-pnl. Paused for the usage limit; resume at 05:30.

Done
- PLAN.md written, critiqued, cut points fixed before any real result was seen.
- C++: src/extract.cpp, src/maker_run.cpp, src/itch_gen.cpp, include/maker/{Engine,Account,Records}.hpp. Unit tests pass (525,150 checks, also under ASan/UBSan). Synthetic day generated and extracted.
- Python written but NOT run yet: run.py, analysis/{data,stats,predict}.py.

Running
- Full-day extraction (background, was still waiting for the heavy.py lock). Output: out/full/symbols.csv, out/full/tapes/.

Next
1. Check out/full/symbols.csv has 14/14/14 and tapes look complete.
2. Write analysis/report.py (run.py imports report.build(out, results, synthetic)): tables, H1-H11 with Holm, charts (read the dataviz skill first).
3. python run.py quick, fix; then heavy.py ... run.py full --skip-extract.
4. Tests: pytest for scrambled future + planted leaks (--plant same_event|future_mid), naive Python book, synthetic known answer; hftbacktest L3 FIFO cross-check using out/*/runs/SYM.orders.csv.
5. README, 2-page note, _profile/learn/maker-pnl.md, one row in projects-index.md, commit.

Assumption to state: $0.0020 rebate is assumed; a 2018 Nasdaq filing quotes $0.0029 for volume tiers.

Decisions made
- 42 NASDAQ-listed symbols chosen from 09:30-10:00 only; results use 10:00-15:55; train 10:00-13:00, test 13:00-15:55.
- Base case: `queue` fill rule, 100 us latency, 100 shares, 500-share cap, 1 s markout, $0.0020 rebate.
- Old simulator's fill logic changed: no reaction inside one timestamp, fills when an opposite order reaches our price, hidden trades count.
- Errors: two-way bootstrap (symbols and 5-minute blocks); Holm over 11 fixed hypotheses; placebo is the same signal 30 s late.

Restart: a one-shot timer in this session is set for 05:33; the PROJECTS session will also message. Whichever comes second should be ignored if work has already resumed.
