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
ROBUST = ["until 13:00", "after 13:00", "without 14:00-15:00", "incoming orders weighted equally"]
H10MS, H1S = 4, 6       # positions in the horizon list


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


def average(items):
    """Same nested shape as the inputs, with every {est, lo, hi} replaced by its mean and interval over days."""
    a = items[0]
    if isinstance(a, dict):
        return over_days([i["est"] for i in items]) if "est" in a else {k: average([i[k] for i in items]) for k in a if isinstance(a[k], (dict, list))}
    return [average([i[k] for i in items]) for k in range(len(a))]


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
    from .report import CUT_NAMES, H_NAME, LAT_NAME, LATENCIES, RULES, iv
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
    # Everything below is description, added after the result of the 11 hypotheses was known.
    mean = {k: average([raw[d][k] for d in new]) for k in ("split", "curve", "cuts", "sim", "policy", "quintiles")}
    mean["robust"] = average([{k: raw[d]["robust"][k] for k in ROBUST} for d in new])
    mean["slower"] = {g: {r: over_days([raw[d]["sim"][f"{r}_10000000"][g]["total"]["est"] - raw[d]["sim"][f"{r}_0"][g]["total"]["est"] for d in new])
                          for r in RULES} for g in groups}
    mean["first_minus_last"] = {n: {g: over_days([raw[d]["cuts"][n][g][0]["est"] - raw[d]["cuts"][n][g][2]["est"] for d in new]) for g in groups}
                                for n in ("queue", "own")}
    mean["sim_usd"] = {n: {k: over_days([raw[d]["sim"][n]["usd"][k] for d in new]) for k in ("spread", "adverse", "inventory", "rebate", "total")}
                       for n in raw[FIRST]["sim"]}
    mean["who"] = {g: [{"share": over_days([raw[d]["who"][g][k]["shares"] / sum(w["shares"] for w in raw[d]["who"][g]) for d in new]),
                        "after_rebate_usd": over_days([sum(raw[d]["who"][g][k][c] for c in ("spread", "adverse", "rebate")) for d in new])} for k in range(3)]
                   for g in groups}
    mean["lost_by_10ms"] = {g: [(x["split"][g]["spread"]["est"] - x["curve"][g][H10MS]["est"]) / -x["split"][g]["adverse"]["est"] for x in raw.values()]
                            for g in groups}
    mean["auc"] = over_days([facts[d]["auc"] for d in new])
    mean["kept"] = [raw[d]["policy"][BASE]["all"]["signal"]["shares"] / raw[d]["policy"][BASE]["all"]["always"]["shares"] for d in new]
    S = {"new_days": new, "hypotheses": rows, "pooled": pooled, "by_day": facts, "mean_of_new_days": mean}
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
    L.append("# Description only: averages of the new days\n")
    L.append("Added after section 1 was known. No test is claimed for these.\n")
    L.append("## 5. What is left at each horizon, before rebate\n")
    tab(["Horizon"] + groups, [[n] + [iv(mean["curve"][g][h]) for g in groups] for h, n in enumerate(H_NAME)])
    tab(["Share of the 1 s price loss already there at 10 ms, all days"] + groups, [["lowest to highest day"] + [f"{min(v):.0%} to {max(v):.0%}" for v in mean["lost_by_10ms"].values()]])
    L.append("## 6. Other versions of the 1 s result\n")
    tab(["Version"] + groups, [["base"] + [iv(mean["split"][g]["markout"]) for g in groups], ["micro-price"] + [iv(mean["split"][g]["micro"]) for g in groups]] +
        [[k] + [iv(v[g]) for g in groups] for k, v in mean["robust"].items()])
    L.append("## 7. Incoming orders, by group\n")
    for g in groups:
        tab([g, "Share of volume", "$ per day after rebate"], [[c, f"{w['share']['est']:.0%}", "{est:,.0f} [{lo:,.0f}, {hi:,.0f}]".format(**w["after_rebate_usd"])]
                                                              for c, w in zip(CUT_NAMES["taker"], mean["who"][g])])
    tab(["Left at 1 s before rebate"] + groups, [[t] + [iv(mean["first_minus_last"][n][g]) for g in groups]
                                                 for n, t in (("queue", "little queue behind minus a lot"), ("own", "our side thin minus thick"))])
    L.append("## 8. Simulated maker by fill rule and delay, cents per share with rebate\n")
    for g in groups:
        tab([f"{g}: delay"] + RULES, [[LAT_NAME[l]] + [iv(mean["sim"][f"{r}_{l}"][g]["total"]) for r in RULES] for l in LATENCIES] +
            [["10 ms minus 0"] + [iv(mean["slower"][g][r]) for r in RULES]])
    tab(["$ per day, all names", "Spread", "Adverse selection", "Inventory", "Rebate", "Total"],
        [[n] + [f"{v[k]['est']:,.0f}" for k in ("spread", "adverse", "inventory", "rebate")] + ["{est:,.0f} [{lo:,.0f}, {hi:,.0f}]".format(**v["total"])]
         for n, v in mean["sim_usd"].items()])
    L.append("## 9. The score\n")
    L.append(f"AUC {iv(mean['auc'])}. Shares kept when pulling on the score: {min(mean['kept']):.0%} to {max(mean['kept']):.0%}.\n")
    tab(["Score fifth (1 = worst), with rebate"] + groups + ["all"], [[k + 1] + [iv(mean["quintiles"][g][k]) for g in groups + ["all"]] for k in range(5)])
    (results / "days/summary.md").write_text("\n".join(L))
    charts.days(facts, pooled, groups, results / "days/days.png")
    M = {**mean, "note": f"Mean of {len(new)} new days. "}
    charts.markouts(M, results / "days/markout.png")
    charts.split(M, results / "days/split.png", BASE)
    charts.who(M, results / "days/who.png")
    charts.latency(M, results / "days/latency.png")
    charts.policy(M, results / "days/policy.png")
    for r in rows:
        print(f"  {r['id']:4}{'holds' if r['holds'] else 'not proven':11} {iv(r)} {r['unit']}, {r['same_sign']} of {r['days']} days with the first day's sign")
