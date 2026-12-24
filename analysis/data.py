"""Loads the engine's binary records. Money unit: 5e-5 dollars (see Account.hpp)."""
import csv, json, subprocess
from pathlib import Path
import numpy as np

ROOT = Path(__file__).resolve().parent.parent
BIN = ROOT / "build"
_layout = json.loads(subprocess.run([BIN / "maker_run", "--dtypes"], capture_output=True, text=True, check=True).stdout)
HORIZONS = np.array(_layout["horizons_ns"], dtype=np.int64)
FEATURES = _layout["features"]
H1S = int(np.where(HORIZONS == 10**9)[0][0])
SEC = 10**9
UNIT = 5e-5           # dollars
CENT = 0.005          # one unit in cents
GROUPS = ["tick", "medium", "wide"]
REBATE = 40           # units per share: $0.0020
DIRECTIONAL = 8       # features 0..7 flip sign with the side; volatility and spread do not


def _dtype(name):
    d = _layout[name]
    return np.dtype({"names": [f[0] for f in d["fields"]],
                     "formats": [(f[1], (f[3],)) if f[3] > 1 else f[1] for f in d["fields"]],
                     "offsets": [f[2] for f in d["fields"]], "itemsize": d["size"]})


EXEC, FILL = _dtype("exec"), _dtype("fill")


def symbols(out):
    """[{symbol, group, ...}] in the order chosen by the extractor."""
    return list(csv.DictReader(open(Path(out) / "symbols.csv")))


def execs(out, sym):
    return np.fromfile(Path(out) / "runs" / f"{sym}.exec.bin", dtype=EXEC)


def fills(out, sym, run="runs"):
    return np.fromfile(Path(out) / run / f"{sym}.fill.bin", dtype=FILL)


def summary(out, sym, run="runs"):
    return list(csv.DictReader(open(Path(out) / run / f"{sym}.summary.csv")))


def grid(out, sym):
    return np.fromfile(Path(out) / "runs" / f"{sym}.grid.bin", dtype="<u4").reshape(-1, 4).astype(np.int64)


def i64(a):
    return a.astype(np.int64)


def mid0(r):
    """bid + ask just before the incoming order (twice the mid)."""
    return i64(r["bid"]) + i64(r["ask"])


def spread_earned(r):
    return i64(r["side"]) * (mid0(r) - 2 * i64(r["price"]))


def markout(r, h=H1S):
    """Units per share, side * (mid at h - price). Rows past the close must be dropped with `known`."""
    return i64(r["side"]) * (i64(r["mid2"][:, h]) - 2 * i64(r["price"]))


def micro_markout(r, h=H1S):
    return markout(r, h) + 2 * r["side"] * r["micro"][:, h].astype(float)


def known(r, h):
    return r["mid2"][:, h] > 0


def block(ts, seconds=300, start=36000):
    return (i64(ts) // SEC - start) // seconds


def features(f, which="decision"):
    """Side-adjusted design matrix, same order as Model::score."""
    x = f[which].astype(float).copy()
    x[:, :DIRECTIONAL] *= f["side"][:, None]
    return np.column_stack([x, f["queue_frac"]])


FEATURE_NAMES = FEATURES + ["queue_frac"]
