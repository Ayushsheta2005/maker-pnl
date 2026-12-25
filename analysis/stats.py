"""Two-way block bootstrap: symbols and 5-minute blocks are resampled independently.

Everything is reduced to symbol x block tables of numerators and denominators
first, so a draw is a matrix product and never re-reads the fills.
"""
from functools import lru_cache
import numpy as np
from scipy import stats as sps

DRAWS = 2000
BLOCKS = 71  # 10:00-15:55


def table(values, weights, blocks, n=BLOCKS):
    ok = (blocks >= 0) & (blocks < n)
    v = np.bincount(blocks[ok], (values * weights)[ok].astype(float), n)
    return v, np.bincount(blocks[ok], weights[ok].astype(float), n)


@lru_cache(maxsize=None)
def resamples(s, t, seed, b):
    rng = np.random.default_rng(seed)
    wt = rng.multinomial(t, np.full(t, 1 / t), size=b).astype(float)      # draws x blocks
    ws = rng.multinomial(s, np.full(s, 1 / s), size=b).astype(float)      # draws x symbols
    return wt, ws


def draws(num, den=None, seed=1, b=DRAWS):
    """num, den: symbol x block. Statistic: mean over symbols of sum(num)/sum(den)
    (or of sum(num) when den is None). Returns (estimate, bootstrap draws)."""
    num = np.atleast_2d(num)
    s, t = num.shape
    wt, ws = resamples(s, t, seed, b)
    n = wt @ num.T
    with np.errstate(invalid="ignore", divide="ignore"):
        if den is None:
            est, r = num.sum(1), n
        else:
            est, r = num.sum(1) / den.sum(1), n / (wt @ den.T)
    est = np.nanmean(est) if np.isfinite(est).any() else np.nan
    ok = np.isfinite(r)
    return est, (np.where(ok, r, 0) * ws).sum(1) / np.maximum((ok * ws).sum(1), 1e-12)


def summarise(est, d, symbols):
    """Estimate, 95% percentile interval, and a two-sided t-test p-value using the bootstrap error."""
    lo, hi = np.percentile(d, [2.5, 97.5])
    se = d.std(ddof=1)
    p = 1.0 if not np.isfinite(est) else 2 * sps.t.sf(abs(est) / se, max(symbols - 1, 1)) if se > 0 else float(est == 0)
    return dict(est=float(est), lo=float(lo), hi=float(hi), se=float(se), p=float(p))


def ratio(num, den, **k):
    num = np.atleast_2d(num)
    return summarise(*draws(num, np.atleast_2d(den), **k), len(num))


def difference(a, b, **k):
    """a and b are (num, den); the same resamples are used for both."""
    ea, da = draws(*a, **k)
    eb, db = draws(*b, **k)
    return summarise(ea - eb, da - db, len(np.atleast_2d(a[0])))


def holm(p):
    p = np.asarray(p, float)
    order, m, out, top = np.argsort(p), len(p), np.empty(len(p)), 0.0
    for i, k in enumerate(order):
        top = max(top, min(1.0, (m - i) * p[k]))
        out[k] = top
    return out
