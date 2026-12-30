"""One number per day for each hypothesis, then a t-test over the days (rule in PLAN.md, "More days").

The first day is shown but never counted: the hypotheses were judged on it already.
"""
import json
from pathlib import Path
import numpy as np
from scipy import stats as sps
from .stats import holm

FIRST = "2019-01-30"
BASE = "queue_100000"


def over_days(x):
    """Mean, 95% t-interval and two-sided p of one estimate per day."""
    x = np.asarray(x, float)
    n, m, se = len(x), x.mean(), x.std(ddof=1) / np.sqrt(len(x))
    half = sps.t.ppf(0.975, n - 1) * se
    return dict(est=float(m), lo=float(m - half), hi=float(m + half), se=float(se), p=float(2 * sps.t.sf(abs(m) / se, n - 1)), days=n)


def verdicts(first, new):
    """first: {id: estimate}; new: {id: [estimate per new day]}."""
    rows = [dict(id=k, first_day=first[k], **over_days(v), same_sign=int(np.sum(np.sign(v) == np.sign(first[k]))), daily=list(map(float, v)))
            for k, v in new.items()]
    for r, p in zip(rows, holm([r["p"] for r in rows])):
        r["p_holm"] = float(p)
        r["holds"] = bool(p < 0.05 and np.sign(r["est"]) == np.sign(r["first_day"]))
    return rows


def day_facts(R):
    """Descriptive numbers for one day, all taken from its numbers.json."""
    f = {"symbols": len(R["symbols"]), "auc": R["auc"]["decision"]["all"]["auc"], "sim_usd": R["sim"][BASE]["usd"]["total"],
         "sim_postonly_usd": R["sim"]["postonly_100000"]["usd"]["total"]}
    for g, x in R["split"].items():
        lose, after, n = R["losing_symbols"][g]
        f[g] = {"names": n, "lose_before_rebate": lose, "lose_after_rebate": after, "sim_total": R["sim"][BASE][g]["total"],
                **{k: x[k] for k in ("spread", "adverse", "markout")}}
    who = [np.array([[v[k][c] for c in ("shares", "spread", "adverse", "rebate")] for v in R["who"].values()]).sum(0) for k in range(3)]
    f["who"] = [{"share": float(w[0] / sum(v[0] for v in who)), "after_rebate_usd": float(w[1:].sum())} for w in who]
    return f


def build(results):
    from . import charts
    from .report import CUT_NAMES, iv
    results = Path(results)
    raw = {FIRST: json.load(open(results / "full/numbers.json"))}
    raw |= {p.parent.name: json.load(open(p)) for p in sorted((results / "days").glob("20*/numbers.json"))}
    new = [d for d in raw if d != FIRST]
    if len(new) < 3:
        raise SystemExit(f"need at least 3 new days in results/days, found {len(new)}")
    hyp = {d: {h["id"]: h for h in R["hypotheses"]} for d, R in raw.items()}
    ids = list(hyp[FIRST])
    rows = verdicts({i: hyp[FIRST][i]["est"] for i in ids}, {i: [hyp[d][i]["est"] for d in new] for i in ids})
    for r in rows:
        r.update(what=hyp[FIRST][r["id"]]["what"], unit=hyp[FIRST][r["id"]]["unit"])
    facts = {d: day_facts(R) for d, R in raw.items()}
    groups = [g for g in raw[FIRST]["split"] if g != "all"]
    pooled = {g: {k: over_days([facts[d][g][k]["est"] for d in new]) for k in ("spread", "adverse", "markout", "sim_total")} for g in groups}
    pooled["sim_usd"] = over_days([facts[d]["sim_usd"] for d in new])
    S = {"new_days": new, "hypotheses": rows, "pooled": pooled, "by_day": facts}
    json.dump(S, open(results / "days/summary.json", "w"), indent=1)

    L = ["# Results over several days", "",
         f"All **Measured**. Same code and settings on every day. The {len(new)} new days are averaged with one number per day; "
         f"brackets are 95% t-intervals over days. {FIRST} is shown but not counted, because the hypotheses came from it.", ""]

    def tab(head, body):
        L.append("| " + " | ".join(head) + " |")
        L.append("|" + "---|" * len(head))
        L.extend("| " + " | ".join(str(c) for c in r) + " |" for r in body)
        L.append("")
    L.append("## 1. The 11 fixed hypotheses\n")
    tab(["", "Hypothesis", "First day", f"Mean of {len(new)} new days", "p", "p (Holm)", "Days with the first day's sign", "Holds"],
        [[r["id"], r["what"], f"{r['first_day']:+.3f}", f"{iv(r)} {r['unit']}", f"{r['p']:.2g}", f"{r['p_holm']:.2g}", f"{r['same_sign']} of {r['days']}",
          "yes" if r["holds"] else "no"] for r in rows])
    L.append("## 2. Real displayed fills one second after the trade, cents per share before rebate\n")
    tab(["Group", "Spread earned", "Adverse selection", "Left"], [[g] + [iv(pooled[g][k]) for k in ("spread", "adverse", "markout")] for g in groups])
    tab(["Day"] + groups + ["Names under 5c that lose", "after $0.0020 rebate"],
        [[d] + [iv(f[g]["markout"]) for g in groups] +
         [f"{sum(f[g][k] for g in ('tick', 'medium'))} of {sum(f[g]['names'] for g in ('tick', 'medium'))}" for k in ("lose_before_rebate", "lose_after_rebate")]
         for d, f in facts.items()])
    L.append("## 3. Simulated maker, base case, rebate included\n")
    tab(["Day"] + [f"{g}, c/share" for g in groups] + ["Total $", "Total $, opposite orders miss us"],
        [[d] + [iv(f[g]["sim_total"]) for g in groups] + [f"{f['sim_usd']:,.0f}", f"{f['sim_postonly_usd']:,.0f}"] for d, f in facts.items()])
    L.append(f"Mean of the new days: {pooled['sim_usd']['est']:,.0f} dollars [{pooled['sim_usd']['lo']:,.0f}, {pooled['sim_usd']['hi']:,.0f}].\n")
    L.append("## 4. Who is on the other side, and the score\n")
    tab(["Day"] + [f"{c}: volume, $ after rebate" for c in CUT_NAMES["taker"]] + ["AUC"],
        [[d] + [f"{w['share']:.0%}, {w['after_rebate_usd']:,.0f}" for w in f["who"]] + [f"{f['auc']:.3f}"] for d, f in facts.items()])
    (results / "days/summary.md").write_text("\n".join(L))
    charts.days(facts, pooled, groups, results / "days/days.png")
    for r in rows:
        print(f"  {r['id']:4}{'holds' if r['holds'] else 'not proven':11} {iv(r)} {r['unit']}, {r['same_sign']} of {r['days']} days with the first day's sign")
