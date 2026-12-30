#!/usr/bin/env python3
"""Rebuilds everything.

    .venv/bin/python run.py quick              synthetic market, about a minute
    .venv/bin/python run.py full RAW_ITCH      the real day, every table and chart
    .venv/bin/python run.py checks             after `full`: naive Python book on every tape, hftbacktest on 8
    .venv/bin/python run.py days               the summary over every day in results/

RAW_ITCH may be the .gz file. Options: --day YYYY-MM-DD (another day, saved in results/days/),
--skip-extract (tapes already exist), --jobs N
"""
import argparse, csv, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor
from datetime import date
from pathlib import Path

ROOT = Path(__file__).resolve().parent
LATENCIES = [0, 1_000, 10_000, 100_000, 1_000_000, 10_000_000]
RULES = ["front", "queue", "through", "postonly"]
BASE = "queue_100000"
FIRST_DAY = "2019-01-30"
OPEN, SPLIT, CLOSE = 36000, 46800, 57300   # 10:00, 13:00, 15:55
HEAD = "name,rule,latency_ns,from_s,to_s,max_position,size,model,signal_delay_ns,log\n"


def sh(*a):
    subprocess.run([str(x) for x in a], check=True)


def compile_engine(jobs):
    sh("cmake", "-S", ROOT, "-B", ROOT / "build", "-DCMAKE_BUILD_TYPE=Release", "--log-level=ERROR")
    sh("cmake", "--build", ROOT / "build", "-j", jobs, "--", "-s")


def write_instances(out):
    with open(out / "baseline.csv", "w") as f:
        f.write(HEAD)
        for r in RULES:
            for l in LATENCIES:
                f.write(f"{r}_{l},{r},{l},{OPEN},{CLOSE},500,100,0,0,{int(f'{r}_{l}' == BASE)}\n")
    with open(out / "policy.csv", "w") as f:
        f.write(HEAD)
        for r, l in [("queue", 100_000), ("queue", 10_000), ("queue", 1_000_000), ("front", 100_000), ("through", 100_000), ("postonly", 100_000)]:
            for name, model, delay in [("always", 0, 0), ("signal", 1, 0), ("placebo", 1, 30 * 10**9)]:
                f.write(f"{name}_{r}_{l},{r},{l},{SPLIT},{CLOSE},500,100,{model},{delay},0\n")


def engine(out, run, instances, jobs, *extra):
    (out / run).mkdir(exist_ok=True)
    syms = [r["symbol"] for r in csv.DictReader(open(out / "symbols.csv"))]
    syms.sort(key=lambda s: -(out / "tapes" / f"{s}.itch").stat().st_size)
    with ThreadPoolExecutor(jobs) as pool:
        list(pool.map(lambda s: sh(ROOT / "build/maker_run", out / "tapes" / f"{s}.itch", out / run / s, "--instances",
                                   out / instances, "--symbol", s, *extra), syms))


def book_check(job):
    from analysis import naive
    from analysis.data import execs
    out, sym = job
    seen, bad = naive.compare(out / "tapes" / f"{sym}.itch", execs(out, sym))
    return {"symbol": sym, "executions": seen, "mismatches": len(bad)}


def checks(jobs, out, res, day):
    import json
    from concurrent.futures import ProcessPoolExecutor
    syms = [r["symbol"] for r in csv.DictReader(open(out / "symbols.csv"))]
    with ProcessPoolExecutor(jobs) as pool:
        rows = list(pool.map(book_check, [(out, s) for s in syms]))
    json.dump(rows, open(res / "book_check.json", "w"), indent=1)
    print(f"naive book: {sum(r['executions'] for r in rows):,} executions, {sum(r['mismatches'] for r in rows)} mismatches, {len(rows)} symbols")
    if any(r["mismatches"] for r in rows):
        sys.exit("the two books differ")
    if day == FIRST_DAY:
        sh(sys.executable, "-m", "analysis.crosscheck", out, *CROSSCHECK)


CROSSCHECK = ["INTC", "CSCO", "CMCSA", "EBAY", "QCOM", "AMGN", "TXN", "AVGO"]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["quick", "full", "checks", "days"])
    ap.add_argument("raw", nargs="?")
    ap.add_argument("--day", type=lambda s: date.fromisoformat(s).isoformat(), default=FIRST_DAY)
    ap.add_argument("--skip-extract", action="store_true")
    ap.add_argument("--jobs", type=int, default=5)
    a = ap.parse_args()
    if a.mode == "days":
        compile_engine(a.jobs)
        from analysis import days
        return days.build(ROOT / "results")
    where = ("synth", "synthetic") if a.mode == "quick" else ("full", "full") if a.day == FIRST_DAY else (a.day, f"days/{a.day}")
    out, results = ROOT / "out" / where[0], ROOT / "results" / where[1]
    if a.mode == "checks":
        return checks(a.jobs, out, results, a.day)
    out.mkdir(parents=True, exist_ok=True)
    results.mkdir(parents=True, exist_ok=True)
    t = time.time()

    def step(name):
        print(f"[{time.time() - t:6.1f} s] {name}", flush=True)

    step("build")
    compile_engine(a.jobs)
    if a.mode == "quick":
        step("generate the synthetic day")
        sh(ROOT / "build/itch_gen", out / "day.itch")
        sh(ROOT / "build/extract", out / "day.itch", out, "--per-group", 2)
    elif not a.skip_extract:
        if not a.raw:
            ap.error("full needs the path of the ITCH file")
        step("choose symbols and cut one tape per symbol")
        sh(ROOT / "build/extract", a.raw, out)
    write_instances(out)
    step("book, real executions, simulated makers")
    engine(out, "runs", "baseline.csv", a.jobs)
    sys.path.insert(0, str(ROOT))
    from analysis import predict, report
    step("fit the toxicity score on 10:00-13:00")
    predict.train(out)
    predict.train(out, "before", "weights_before.csv")   # upper bound: state just before the fill
    step("rerun the afternoon with the score inside the simulator")
    engine(out, "policy", "policy.csv", a.jobs, "--no-execs", "--weights", out / "weights.csv")
    step("tables and charts")
    report.build(out, results, a.day, synthetic=a.mode == "quick")
    step(f"done: {results}")


if __name__ == "__main__":
    main()
