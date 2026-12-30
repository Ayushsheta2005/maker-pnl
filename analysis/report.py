"""Every table and chart. Numbers go to results/*/tables.md and results/*/numbers.json."""
import json
from collections import defaultdict
from pathlib import Path
import numpy as np
from . import predict, charts
from .data import *
from .stats import BLOCKS, difference, draws, holm, ratio, summarise, table

OPEN, SPLIT, CLOSE = 36000 * SEC, 46800 * SEC, 57300 * SEC
BASE = "queue_100000"
RULES, LATENCIES = ["front", "postonly", "queue", "through"], [0, 10**3, 10**4, 10**5, 10**6, 10**7]
LAT_NAME = {0: "0", 10**3: "1 us", 10**4: "10 us", 10**5: "100 us", 10**6: "1 ms", 10**7: "10 ms"}
H_NAME = ["0", "10 us", "100 us", "1 ms", "10 ms", "100 ms", "1 s", "10 s", "1 min", "5 min"]
HI_REBATE = 58  # $0.0029


H_RULES = ["front", "queue", "through"]       # the three rules fixed in PLAN.md


class Cells:
    """symbol x block sums of value*shares and shares, for many named cuts."""

    def __init__(self, syms, blocks=BLOCKS):
        self.i = {s: k for k, s in enumerate(syms)}
        self.n = blocks
        self.c = defaultdict(lambda: (np.zeros((len(self.i), blocks)), np.zeros((len(self.i), blocks))))

    def add(self, key, sym, values, weights, blocks):
        a, b = table(values, weights, blocks, self.n)
        num, den = self.c[key]
        num[self.i[sym]] += a
        den[self.i[sym]] += b

    def get(self, key, group=None, groups=None):
        num, den = self.c[key]
        if group in (None, "all"):
            return num, den
        rows = [self.i[s] for s in groups[group]]
        return num[rows], den[rows]


def own_share(r):
    own = np.where(r["side"] > 0, r["bid_size"], r["ask_size"]).astype(float)
    return own / (r["bid_size"].astype(float) + r["ask_size"])


def third(x):
    return np.digitize(x, [1 / 3, 2 / 3], right=True)  # 0: up to 1/3, 2: above 2/3


SIZE_BINS = ["1-99", "100", "101-500", "501-2,000", "over 2,000"]
AGE_BINS = ["under 1 ms", "1-100 ms", "0.1-1 s", "1-10 s", "over 10 s"]


def cuts(r):
    """Named cuts of real executions -> bin number per row."""
    ps = r["parent_shares"]
    gap = np.full(len(r), 10**18, dtype=np.int64)     # time since the previous incoming order on the same side
    for s in (1, -1):
        m = np.flatnonzero(r["side"] == s)
        if len(m) < 2:
            continue
        ts, par = i64(r["ts"][m]), r["parent"][m]
        new = np.r_[True, par[1:] != par[:-1]]
        first = ts[new]
        g = np.r_[10**18, np.diff(first)]
        gap[m] = g[np.cumsum(new) - 1]
    clears = np.where(r["side"] > 0, r["bid_size"], r["ask_size"]) <= ps
    return {
        "queue": third(r["behind"] / np.maximum(r["level_before"], 1)),
        "own": third(own_share(r)),
        "size": np.digitize(ps, [100, 101, 501, 2001]),
        "age": np.digitize(r["age"], [10**6, 10**8, 10**9, 10**10]),
        "run": np.digitize(gap, [10**6, 10**8, 10**9]),
        "taker": np.where(clears, 2, np.where(gap < 10**8, 1, 0)),
        "halfhour": ((i64(r["ts"]) // SEC - 34200) // 1800).astype(int),
    }


CUT_NAMES = {
    "queue": ["behind us: up to 1/3 of the queue", "1/3 to 2/3", "above 2/3"],
    "own": ["our side is thin (up to 1/3)", "balanced", "our side is thick (above 2/3)"],
    "size": [b + " shares" for b in SIZE_BINS],
    "age": AGE_BINS,
    "run": ["previous same-side order under 1 ms ago", "1-100 ms", "0.1-1 s", "over 1 s"],
    "taker": ["alone, does not clear the best price", "follows one within 100 ms, does not clear", "clears the best price"],
}


FED_DAYS = {"2019-01-30", "2019-10-30"}     # 14:00 announcements
FUNDS = {"QQQ", "TQQQ", "SQQQ", "TVIX"}      # the funds among the 42 names of 2019-01-30


def build(out, results, date="2019-01-30", synthetic=False):
    out, results = Path(out), Path(results)
    info = symbols(out)
    syms = [r["symbol"] for r in info]
    groups = {g: [r["symbol"] for r in info if r["group"] == g] for g in GROUPS}
    groups = {g: v for g, v in groups.items() if v}
    scopes = list(groups) + ["all"]
    R = {"data": "synthetic" if synthetic else f"NASDAQ ITCH {date}", "symbols": info}
    A, day, fed = Cells(syms), {}, Cells(syms, 24)
    dollars = defaultdict(lambda: np.zeros(4))   # group, taker type -> shares, spread $, adverse $, rebate $
    hidden = defaultdict(lambda: np.zeros(3))
    quoted, checks = {}, dict(instances=0, exact=0)
    B, P = Cells(syms), Cells(syms)
    parts = np.zeros((len(syms), 24, 5))          # spread, adverse, inventory, rebate, shares
    names = None
    why = np.zeros((len(syms), 4, 3))             # fill reason -> shares, spread, edge at 1 s

    for si, s in enumerate(syms):
        g = info[si]["group"]
        # ---------------------------------------------- A: real makers
        e = execs(out, s)
        e = e[(e["ts"] >= OPEN - 1500 * SEC) & (e["ts"] < CLOSE)]
        study = e["ts"] >= OPEN
        for k, m in (("displayed", (e["hidden"] == 0) & study), ("hidden, side known", (e["hidden"] == 1) & (e["side"] != 0) & study),
                     ("hidden, at the mid", (e["hidden"] == 1) & (e["side"] == 0) & study)):
            x = e[m]
            hidden[g, k] += [x["shares"].sum(), (spread_earned(x) * i64(x["shares"])).sum(), (markout(x) * i64(x["shares"])).sum()]
        x = e[(e["hidden"] == 1) & (e["side"] != 0) & study]
        A.add("hidden_net", s, markout(x), i64(x["shares"]), block(x["ts"]))
        e = e[e["hidden"] == 0]
        d = e[e["ts"] >= OPEN]
        q, b = i64(d["shares"]), block(d["ts"])
        half, m1 = spread_earned(d), markout(d)
        bp = 1e4 / mid0(d)      # units -> basis points of the mid (1 unit = half of 1e-4; mid0 = 2 * mid)
        A.add("spread", s, half, q, b)
        A.add("spread_bp", s, half * bp, q, b)
        for h in range(len(HORIZONS)):
            ok = known(d, h)
            A.add(("mo", h), s, markout(d, h)[ok], q[ok], b[ok])
            A.add(("micro", h), s, micro_markout(d, h)[ok], q[ok], b[ok])
        A.add("mo_bp", s, m1 * bp, q, b)
        for key, m in (("until 13:00", b < 36), ("after 13:00", b >= 36), ("without 14:00-15:00", (b < 48) | (b >= 60)),
                       ("incoming orders weighted equally", None)):
            if m is None:
                per = 1 / d["parent_shares"]
                A.add(("rob", key), s, m1, q * per, b)
            else:
                A.add(("rob", key), s, m1[m], q[m], b[m])
        c = cuts(d)
        for name, bins in CUT_NAMES.items():
            for k in range(len(bins)):
                m = c[name] == k
                for h in (5, 6, 7):
                    A.add((name, k, h), s, markout(d, h)[m], q[m], b[m])
                A.add((name, k, "spread"), s, half[m], q[m], b[m])
        for h in (5, 6, 7):
            v = markout(d, h)
            big, small = d["parent_shares"] > 500, d["parent_shares"] <= 100
            A.add(("big", h), s, v[big], q[big], b[big])
            A.add(("small", h), s, v[small], q[small], b[small])
        for k in range(3):
            m = c["taker"] == k
            dollars[g, k] += [q[m].sum(), (half * q)[m].sum(), ((m1 - half) * q)[m].sum(), REBATE * q[m].sum()]
        hh = cuts(e)["halfhour"]
        for k in range(13):
            m = hh == k
            day.setdefault(k, Cells(syms, 1))
            day[k].add("spread", s, spread_earned(e)[m], i64(e["shares"])[m], np.zeros(m.sum(), int))
            day[k].add("mo", s, markout(e)[m], i64(e["shares"])[m], np.zeros(m.sum(), int))
        fb = block(e["ts"], 300, 13 * 3600)
        fed.add("mo", s, markout(e), i64(e["shares"]), fb)
        fed.add("spread", s, spread_earned(e), i64(e["shares"]), fb)
        bl = np.genfromtxt(out / "runs" / f"{s}.blocks.csv", delimiter=",", skip_header=1)
        w = bl[:, 1]
        quoted[s] = (bl[6:77, 2] * w[6:77]).sum() / max(w[6:77].sum(), 1e-9)  # 1e-4 $
        fed.c["quoted"][0][si] = bl[42:66, 2] * w[42:66]
        fed.c["quoted"][1][si] = w[42:66]

        # ---------------------------------------------- B: simulated maker
        f, summ = fills(out, s), summary(out, s)
        names, gr = [r["name"] for r in summ], grid(out, s)
        for i, r in enumerate(summ):
            x = f[f["inst"] == i]
            q, side = i64(x["qty"]), i64(x["side"])
            mT = int(r["final_mid2"])
            sp, mh = spread_earned(x) * q, i64(x["mid2"][:, H1S])
            ad, inv = side * (mh - mid0(x)) * q, side * (mT - mh) * q
            total = int(sp.sum() + ad.sum() + inv.sum())
            checks["instances"] += 1
            checks["exact"] += total == int(r["pnl_cash"]) == int(r["pnl_parts"])
            parts[si, i] = [sp.sum(), ad.sum(), inv.sum(), REBATE * q.sum(), q.sum()]
            bb = block(x["ts"])
            ones = np.ones(len(x))
            by = lambda v: table(v, ones, bb)[0]
            equity = equity_by_block(x, gr, mT)           # real change in wealth in each block
            for key, v in (("spread", by(sp)), ("adverse", by(ad)), ("inventory", equity - by(sp) - by(ad)), ("total", equity + REBATE * by(q))):
                num, den = B.c[key, r["name"]]
                num[si] += v
                den[si] += by(q)
            if r["name"] == BASE:
                for k in range(4):
                    m = x["reason"] == k
                    why[si, k] = [q[m].sum(), sp[m].sum(), (sp + ad)[m].sum()]
            for h in (5, 6, 7):
                B.add(("mo", h, r["name"]), s, markout(x, h) + REBATE, q, bb)

        # ---------------------------------------------- C: afternoon policies
        f, summ = fills(out, s, "policy"), summary(out, s, "policy")
        for i, r in enumerate(summ):
            x = f[f["inst"] == i]
            q, side = i64(x["qty"]), i64(x["side"])
            v = (side * (int(r["final_mid2"]) - 2 * i64(x["price"])) + REBATE) * q
            checks["instances"] += 1
            checks["exact"] += int(v.sum()) - REBATE * int(q.sum()) == int(r["pnl_cash"]) == int(r["pnl_parts"])
            num, den = P.c["total", r["name"]]
            num[si] += equity_by_block(x, gr, int(r["final_mid2"]), 36) + REBATE * table(q, np.ones(len(x)), block(x["ts"]))[0]
            den[si] += table(q, np.ones(len(x)), block(x["ts"]))[0]
            P.add(("edge", r["name"]), s, markout(x) + REBATE, q, block(x["ts"]))
            P.c["pulled", r["name"]][0][si, 0] = int(r["pulled_ns"])
            P.c["pulled", r["name"]][1][si, 0] = max(int(r["quoted_ns"]), 1)

    def cents(cells, key, g="all"):
        x = ratio(*cells.get(key, g, groups))
        return {k: (v * CENT if k != "p" else v) for k, v in x.items()}

    def diff(cells, a, b, g="all"):
        x = difference(cells.get(a, g, groups), cells.get(b, g, groups))
        return {k: (v * CENT if k != "p" else v) for k, v in x.items()}

    # ------------------------------------------------- view A tables
    R["checks"] = checks
    R["split"] = {}
    for g in scopes:
        inside = groups[g] if g != "all" else syms
        R["split"][g] = {
            "symbols": len(inside), "quoted_cents": float(np.mean([quoted[s] for s in inside]) / 100),
            "spread": cents(A, "spread", g), "markout": cents(A, ("mo", H1S), g), "micro": cents(A, ("micro", H1S), g),
            "adverse": diff(A, ("mo", H1S), "spread", g),
            "spread_bp": ratio(*A.get("spread_bp", g, groups))["est"], "markout_bp": ratio(*A.get("mo_bp", g, groups)),
            "hidden": cents(A, "hidden_net", g)}
    rows = {g: [A.i[s] for s in (groups[g] if g != "all" else syms)] for g in scopes}
    per_sym = A.c["mo", H1S][0].sum(1) / np.maximum(A.c["mo", H1S][1].sum(1), 1) * CENT
    R["robust"] = {k: {g: cents(A, ("rob", k), g) for g in scopes} for k in
                   ("until 13:00", "after 13:00", "without 14:00-15:00", "incoming orders weighted equally")}
    for g in scopes if synthetic or date == "2019-01-30" else []:
        keep = [i for i in rows[g] if syms[i] not in FUNDS]
        z = ratio(A.c["mo", H1S][0][keep], A.c["mo", H1S][1][keep])
        R["robust"].setdefault("without the 4 funds", {})[g] = {k: v * CENT if k != "p" else v for k, v in z.items()}
    R["losing_symbols"] = {g: [int((per_sym[rows[g]] < 0).sum()), int((per_sym[rows[g]] + REBATE * CENT < 0).sum()), len(rows[g])] for g in scopes}
    R["curve"] = {g: [cents(A, ("mo", h), g) for h in range(len(HORIZONS))] for g in scopes}
    R["curve_micro"] = {g: [cents(A, ("micro", h), g) for h in range(len(HORIZONS))] for g in scopes}
    R["cuts"] = {n: {g: [{"spread": cents(A, (n, k, "spread"), g)["est"], **cents(A, (n, k, H1S), g),
                          "shares": float(A.get((n, k, H1S), g, groups)[1].sum())} for k in range(len(bins))] for g in scopes}
                 for n, bins in CUT_NAMES.items()}
    R["who"] = {g: [dict(zip(["shares", "spread", "adverse", "rebate"],
                             [float(v[0])] + [float(x * UNIT) for x in v[1:]])) for v in (dollars[g, k] for k in range(3))] for g in groups}
    R["volume"] = {g: {k: {"shares": float(v[0]), "spread_usd": float(v[1] * UNIT), "markout_usd": float(v[2] * UNIT)}
                       for (gg, k), v in hidden.items() if gg == g} for g in groups}
    R["halfhour"] = {g: [{k: ratio(*day[h].get(k, g, groups))["est"] * CENT for k in ("spread", "mo")} for h in range(13)] for g in groups}

    def fed_series(key, g):
        n, d = fed.get(key, g, groups)
        with np.errstate(invalid="ignore", divide="ignore"):
            base = n[:, :12].sum(1) / d[:, :12].sum(1)
            return n / d, base
    R["fed"] = {}
    for g in groups:
        qv, qb = fed_series("quoted", g)
        mv, _ = fed_series("mo", g)
        sv, _ = fed_series("spread", g)
        R["fed"][g] = {"quoted_vs_1pm_hour": np.nanmean(qv / qb[:, None], 0).tolist(),
                       "markout": (np.nanmean(mv, 0) * CENT).tolist(), "spread": (np.nanmean(sv, 0) * CENT).tolist()}

    # ------------------------------------------------- view B tables
    R["sim"] = {}
    for i, n in enumerate(names):
        rec = {"fills_shares": float(parts[:, i, 4].sum()), "usd": dict(zip(["spread", "adverse", "inventory", "rebate"], (parts[:, i, :4].sum(0) * UNIT).tolist()))}
        rec["usd"]["total"] = sum(rec["usd"].values())
        for g in scopes:
            rec[g] = {k: cents(B, (k, n), g) for k in ("spread", "adverse", "inventory", "total")}
            rec[g]["edge_1s"] = cents(B, ("mo", H1S, n), g)
            rec[g]["breakeven_rebate_cents"] = REBATE * CENT - rec[g]["total"]["est"]
            rec[g]["total_high_rebate"] = rec[g]["total"]["est"] + (HI_REBATE - REBATE) * CENT
        R["sim"][n] = rec
    R["reasons"] = {n: dict(shares=float(why[:, k, 0].sum()), spread_usd=float(why[:, k, 1].sum() * UNIT), markout_usd=float(why[:, k, 2].sum() * UNIT))
                    for k, n in enumerate(["traded in queue order", "traded through our price", "opposite order arrived at our price", "hidden trade"])}
    price = np.array([fills_price(out, s) for s in syms])
    R["base_bp"] = {}
    for g in scopes:
        num, den = B.c["total", BASE]
        R["base_bp"][g] = ratio(num[rows[g]] / price[rows[g]][:, None] * 1e4, den[rows[g]])
    R["per_symbol"] = {s: {"group": info[k]["group"], "usd_total": float(parts[k, names.index(BASE), :4].sum() * UNIT),
                           "shares": float(parts[k, names.index(BASE), 4]),
                           "real_spread": float(A.c["spread"][0][k].sum() / max(A.c["spread"][1][k].sum(), 1) * CENT),
                           "real_markout": float(A.c["mo", H1S][0][k].sum() / max(A.c["mo", H1S][1][k].sum(), 1) * CENT)} for k, s in enumerate(syms)}

    # ------------------------------------------------- prediction
    W = {"decision": predict.weights(out), "before": predict.weights(out, "weights_before.csv")}
    w = W["decision"]
    parts_auc, C = {}, Cells(syms)
    for s in syms:
        f = predict.base_fills(out, s)
        f = f[(f["ts"] >= SPLIT) & (f["ts"] < CLOSE)]
        if not np.any(w[s][1:]) or len(f) < 30:
            continue
        net = predict.net_edge(f)
        for which in ("decision", "before"):
            sc = predict.score(f, W[which][s], which)
            bad = net < 0
            if bad.all() or not bad.any():
                continue
            psi = predict.auc_parts(sc, bad)
            bb = block(f["ts"])
            C.add((which, "bad"), s, psi[bad], np.ones(bad.sum()), bb[bad])
            C.add((which, "good"), s, psi[~bad], np.ones((~bad).sum()), bb[~bad])
            if which == "decision":
                qs = np.digitize(sc, np.quantile(sc, [.2, .4, .6, .8]))
                for k in range(5):
                    C.add(("quintile", k), s, net[qs == k], i64(f["qty"])[qs == k], bb[qs == k])
                for k, m in ((0, sc < 0), (1, sc >= 0)):
                    C.add(("sign", k), s, net[m], i64(f["qty"])[m], bb[m])
    R["beta"] = {g: {r[0]: float(r[1]) for r in (l.strip().split(",") for l in open(out / f"beta_{g}.csv").readlines()[1:])}
                 if (out / f"beta_{g}.csv").exists() else {} for g in groups}
    R["auc"] = {}
    for which in ("decision", "before"):
        for g in scopes:
            keep = C.get((which, "bad"), g, groups)[1].sum(1) > 0
            sel = lambda k: tuple(x[keep] for x in C.get((which, k), g, groups))
            if not keep.any():
                continue
            (e1, d1), (e0, d0) = draws(*sel("bad")), draws(*sel("good"))
            R["auc"].setdefault(which, {})[g] = {**summarise(e1 - 0.5, d1 + d0 - e0 - 0.5, int(keep.sum())), "auc": float(e1)}
    R["quintiles"] = {g: [cents(C, ("quintile", k), g) for k in range(5)] for g in scopes}
    R["sign"] = {g: [cents(C, ("sign", k), g) for k in range(2)] for g in scopes}
    R["policy"] = {}
    afternoon = slice(36, BLOCKS)
    usd = lambda n, g: P.get(("total", n), g, groups)[0][:, afternoon] * UNIT
    for rl in ["queue_100000", "queue_10000", "queue_1000000", "front_100000", "through_100000", "postonly_100000"]:
        R["policy"][rl] = {}
        for g in scopes:
            z = {}
            for n in ("always", "signal", "placebo"):
                key = f"{n}_{rl}"
                z[n] = {"usd_per_symbol": ratio_total(usd(key, g)), "shares": float(P.get(("total", key), g, groups)[1].sum()),
                        "edge": cents(P, ("edge", key), g), "total_usd": float(usd(key, g).sum()),
                        "pulled": float(np.mean(np.divide(*[x[:, 0] for x in P.get(("pulled", key), g, groups)]))) if n != "always" else 0.0}
            z["signal_minus_always"] = ratio_total(usd(f"signal_{rl}", g) - usd(f"always_{rl}", g))
            z["signal_minus_placebo"] = ratio_total(usd(f"signal_{rl}", g) - usd(f"placebo_{rl}", g))
            R["policy"][rl][g] = z

    # ------------------------------------------------- hypotheses
    def rob(fn):
        return [fn(h)["est"] for h in (5, 6, 7)]
    a = lambda g: (lambda h: cents(A, ("mo", h), g))
    pol = R["policy"]["queue_100000"]["all"]
    H = []
    for g, lab in zip(GROUPS, ("H1", "H2", "H3")):
        if g in groups:
            H.append((lab, f"Real displayed fills, {g} names: markout before rebate", "c/share", a(g)(H1S), rob(a(g))))
    H.append(("H4", "Little queue behind minus a lot behind", "c/share", diff(A, ("queue", 0, H1S), ("queue", 2, H1S)), rob(lambda h: diff(A, ("queue", 0, h), ("queue", 2, h)))))
    H.append(("H5", "Our side thin minus thick", "c/share", diff(A, ("own", 0, H1S), ("own", 2, H1S)), rob(lambda h: diff(A, ("own", 0, h), ("own", 2, h)))))
    H.append(("H6", "Incoming over 500 shares minus 100 or fewer", "c/share", diff(A, ("big", H1S), ("small", H1S)), rob(lambda h: diff(A, ("big", h), ("small", h)))))
    H.append(("H7", "Simulated maker, base case, total P&L", "c/share", cents(B, ("total", BASE)), [R["sim"][f"{r}_100000"]["all"]["total"]["est"] for r in H_RULES]))
    H.append(("H8", "10 ms minus 0 latency, total P&L", "c/share", diff(B, ("total", "queue_10000000"), ("total", "queue_0")),
              [diff(B, ("total", f"{r}_10000000"), ("total", f"{r}_0"))["est"] for r in H_RULES]))
    H.append(("H9", "Score ranks bad fills out of sample (AUC - 0.5)", "", R["auc"]["decision"]["all"], []))
    H.append(("H10", "Pulling on the score minus always quoting", "$/symbol", pol["signal_minus_always"], [R["policy"][f"{r}_100000"]["all"]["signal_minus_always"]["est"] for r in H_RULES]))
    H.append(("H11", "Pulling on the score minus placebo", "$/symbol", pol["signal_minus_placebo"], [R["policy"][f"{r}_100000"]["all"]["signal_minus_placebo"]["est"] for r in H_RULES]))
    adj = holm([h[3]["p"] for h in H])
    R["hypotheses"] = [dict(id=i, what=wh, unit=u, **{k: v for k, v in x.items()}, p_holm=float(p), robust=r) for (i, wh, u, x, r), p in zip(H, adj)]

    json.dump(R, open(results / "numbers.json", "w"), indent=1, default=float)
    write_tables(R, results / "tables.md", groups)
    charts.build(R, results, fed_day=synthetic or date in FED_DAYS)
    print(f"  accounting exact in {checks['exact']} of {checks['instances']} runs")
    assert checks["exact"] == checks["instances"]


def fills_price(out, sym):
    """Average mid of the day in money units per share."""
    g = grid(out, sym)[1800:23100, :2].sum(1)
    return float(g[g > 0].mean())


def ratio_total(num):
    return summarise(*draws(num), len(num))


def iv(x, d=3):
    return f"{x['est']:+.{d}f} [{x['lo']:+.{d}f}, {x['hi']:+.{d}f}]"


def write_tables(R, path, groups):
    L = [f"# Results: {R['data']}", "",
         "All **Measured** by `run.py`; raw values in `numbers.json` beside this file. Cents per share unless stated. "
         "Brackets are 95% intervals (two-way bootstrap over symbols and 5-minute blocks). One day of data.", ""]
    add = L.append

    def tab(head, rows):
        add("| " + " | ".join(head) + " |")
        add("|" + "---|" * len(head))
        L.extend("| " + " | ".join(str(c) for c in r) + " |" for r in rows)
        add("")
    scopes = list(groups) + ["all"]
    add("## 1. Real displayed fills, 1 second after the trade\n")
    tab(["Group", "Symbols", "Quoted spread", "Spread earned", "Adverse selection", "Left before rebate", "Left with $0.0020 rebate", "Micro-price version", "Left, basis points"],
        [[g, x["symbols"], f"{x['quoted_cents']:.2f}", iv(x["spread"]), iv(x["adverse"]), iv(x["markout"]), f"{x['markout']['est'] + REBATE * CENT:+.3f}",
          iv(x["micro"]), iv(x["markout_bp"], 2)] for g, x in R["split"].items()])
    add("## 2. Markout by horizon, before rebate\n")
    tab(["Horizon"] + scopes, [[H_NAME[h]] + [iv(R["curve"][g][h]) for g in scopes] for h in range(len(H_NAME))])
    add("## 3. Who is on the other side: dollars over the study window\n")
    for g, v in R["who"].items():
        tot = sum(x["shares"] for x in v)
        tab([f"{g}: incoming order", "Share of volume", "Spread earned $", "Adverse selection $", "Before rebate $", "Rebate $", "After rebate $"],
            [[CUT_NAMES["taker"][k], f"{x['shares'] / tot:.0%}", f"{x['spread']:,.0f}", f"{x['adverse']:,.0f}", f"{x['spread'] + x['adverse']:,.0f}",
              f"{x['rebate']:,.0f}", f"{x['spread'] + x['adverse'] + x['rebate']:,.0f}"] for k, x in enumerate(v)])
    add("## 4. Markout before rebate at 1 s, by what the fill looked like\n")
    for n, bins in CUT_NAMES.items():
        tab([n] + scopes, [[bins[k]] + [iv(R["cuts"][n][g][k]) for g in scopes] for k in range(len(bins))])
    add("## Robustness of section 1 (markout before rebate at 1 s)\n")
    tab(["Version"] + scopes, [["base"] + [iv(R["split"][g]["markout"]) for g in scopes]] + [[k] + [iv(v[g]) for g in scopes] for k, v in R["robust"].items()])
    tab(["Symbols that lose at 1 s"] + scopes, [["before rebate"] + [f"{R['losing_symbols'][g][0]} of {R['losing_symbols'][g][2]}" for g in scopes],
                                                 ["after $0.0020 rebate"] + [f"{R['losing_symbols'][g][1]} of {R['losing_symbols'][g][2]}" for g in scopes]])
    add("## 5. Hidden and displayed volume\n")
    tab(["Group", "Kind", "Shares", "Spread earned $", "Markout 1 s $"],
        [[g, k, f"{x['shares']:,.0f}", f"{x['spread_usd']:,.0f}", f"{x['markout_usd']:,.0f}"] for g, v in R["volume"].items() for k, x in v.items()])
    add("## 6. Simulated maker: total P&L in cents per share, $0.0020 rebate included\n")
    for g in scopes:
        tab([f"{g}: latency"] + RULES, [[LAT_NAME[l]] + [iv(R["sim"][f"{r}_{l}"][g]["total"]) for r in RULES] for l in LATENCIES])
    add("Dollars, all symbols together:\n")
    tab(["Run", "Shares", "Spread", "Adverse selection", "Inventory", "Rebate", "Total", "Total at $0.0029"],
        [[n, f"{x['fills_shares']:,.0f}"] + [f"{x['usd'][k]:,.0f}" for k in ("spread", "adverse", "inventory", "rebate", "total")] +
         [f"{x['usd']['total'] + x['fills_shares'] * (HI_REBATE - REBATE) * UNIT:,.0f}"] for n, x in R["sim"].items()])
    add(f"Base case ({BASE}) split, cents per share:\n")
    b = R["sim"][BASE]
    tab(["Group", "Spread", "Adverse selection", "Inventory", "Rebate", "Total", "Break-even rebate", "Edge at 1 s with rebate"],
        [[g] + [iv(b[g][k]) for k in ("spread", "adverse", "inventory")] + [f"{REBATE * CENT:+.3f}", iv(b[g]["total"]), f"{b[g]['breakeven_rebate_cents']:.3f}", iv(b[g]["edge_1s"])] for g in scopes])
    add("Base case total in basis points of price: " + "; ".join(f"{g} {iv(x, 2)}" for g, x in R["base_bp"].items()) + "\n")
    tab(["How the base-case maker was filled", "Shares", "Spread $", "Left at 1 s before rebate $"],
        [[k, f"{x['shares']:,.0f}", f"{x['spread_usd']:,.0f}", f"{x['markout_usd']:,.0f}"] for k, x in R["reasons"].items()])
    add("## 7. Can bad fills be seen coming? Trained 10:00-13:00, tested 13:00-15:55\n")
    tab(["Group", "AUC, acting 100 us early", "95% interval", "AUC, just before the fill (too late to act)"],
        [[g, f"{x['auc']:.3f}", f"[{x['lo'] + .5:.3f}, {x['hi'] + .5:.3f}]", f"{R['auc']['before'][g]['auc']:.3f}"] for g, x in R["auc"]["decision"].items()])
    tab(["Score fifth (1 = worst)"] + scopes, [[k + 1] + [iv(R["quintiles"][g][k]) for g in scopes] for k in range(5)])
    tab(["Weight per standard deviation (half-spreads)"] + list(groups), [[n] + [f"{R['beta'][g].get(n, 0):+.3f}" for g in groups] for n in ["intercept"] + FEATURE_NAMES])
    add("Pulling a quote when the score is below zero, afternoon P&L in dollars per symbol:\n")
    for rl, v in R["policy"].items():
        tab([rl, "Always quote", "Pull on score", "Placebo", "Score - always", "Score - placebo", "Time pulled", "Shares kept"],
            [[g, iv(z["always"]["usd_per_symbol"], 1), iv(z["signal"]["usd_per_symbol"], 1), iv(z["placebo"]["usd_per_symbol"], 1), iv(z["signal_minus_always"], 1),
              iv(z["signal_minus_placebo"], 1), f"{z['signal']['pulled']:.0%}", f"{z['signal']['shares'] / max(z['always']['shares'], 1):.0%}"] for g, z in v.items()])
    add("## 8. The 11 fixed hypotheses\n")
    add("H1-H6 robustness: 100 ms, 1 s, 10 s. H7, H8, H10, H11: `front`, `queue`, `through` fills.\n")
    tab(["", "Hypothesis", "Estimate", "p", "p (Holm)", "Robustness"],
        [[h["id"], h["what"], f"{iv(h, 3)} {h['unit']}", f"{h['p']:.2g}", f"{h['p_holm']:.2g}", ", ".join(f"{v:+.3f}" for v in h["robust"])] for h in R["hypotheses"]])
    add(f"P&L parts matched the engine's two totals exactly in {R['checks']['exact']} of {R['checks']['instances']} runs.\n")
    Path(path).write_text("\n".join(L))
