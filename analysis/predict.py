"""The toxicity score: ridge regression on what the maker knew before the fill."""
import csv
import numpy as np
from .data import *

SPLIT = 46800 * SEC
BASE_NAME = "queue_100000"
PENALTY, CLIP = 0.01, 10.0


def base_fills(out, sym):
    idx = next(int(r["inst"]) for r in summary(out, sym) if r["name"] == BASE_NAME)
    f = fills(out, sym)
    return f[f["inst"] == idx]


def net_edge(f, rebate=REBATE):
    return markout(f, H1S) + rebate


def train(out, which="decision", name="weights.csv"):
    """One ridge per spread group; scaling per symbol; training fills only (10 s gap before the split)."""
    rows = []
    for g in GROUPS:
        xs, ys, ws, scale = [], [], [], {}
        for s in (r["symbol"] for r in symbols(out) if r["group"] == g):
            f = base_fills(out, s)
            f = f[f["ts"] < SPLIT - 10 * SEC]
            if len(f) < 50:
                which == "decision" and print(f"  {s}: only {len(f)} training fills, never pulls")
                rows.append([s, 1.0] + [0.0] * len(FEATURE_NAMES))
                continue
            x = features(f, which)
            half = f["decision"][:, FEATURES.index("spread")].mean()  # 1e-4 $ spread = units of half spread
            mu, sd = x.mean(0), x.std(0)
            sd[sd == 0] = 1.0
            scale[s] = (mu, sd)
            xs.append((x - mu) / sd)
            ys.append(np.clip(net_edge(f) / half, -CLIP, CLIP))
            ws.append(np.full(len(f), 1 / len(f)))        # every symbol counts the same
        if not xs:
            continue
        x, y, w = np.vstack(xs), np.concatenate(ys), np.concatenate(ws)
        w = w / w.sum()
        ybar = (w * y).sum()
        beta = np.linalg.solve((x * w[:, None]).T @ x + PENALTY * np.eye(x.shape[1]), (x * w[:, None]).T @ (y - ybar))
        for s, (mu, sd) in scale.items():
            rows.append([s, ybar - (beta * mu / sd).sum()] + list(beta / sd))
        if which == "decision":
            lines = [f"{n},{v:.6f}\n" for n, v in zip(["intercept"] + FEATURE_NAMES, [ybar, *beta])]
            (out / f"beta_{g}.csv").write_text("feature,beta_per_sd\n" + "".join(lines))
    with open(out / name, "w", newline="") as fh:
        csv.writer(fh).writerow(["symbol", "b0"] + FEATURE_NAMES)
        csv.writer(fh).writerows([r[0]] + [repr(float(v)) for v in r[1:]] for r in rows)


def weights(out, name="weights.csv"):
    return {r["symbol"]: np.array([float(r[k]) for k in ["b0"] + FEATURE_NAMES]) for r in csv.DictReader(open(out / name))}


def score(f, w, which="decision"):
    return w[0] + features(f, which) @ w[1:]


def auc_parts(s, bad):
    """AUC that a low score marks a bad fill, written as two averages so it can be block-bootstrapped."""
    pos, neg = np.sort(s[bad]), np.sort(s[~bad])
    frac = lambda ref, x: (np.searchsorted(ref, x, "left") + np.searchsorted(ref, x, "right")) / 2 / max(len(ref), 1)
    out = np.empty(len(s))
    out[bad] = 1 - frac(neg, s[bad])   # share of good fills scored above this bad one
    out[~bad] = frac(pos, s[~bad])     # share of bad fills scored below this good one
    return out
