"""Independent book, known-answer market, look-ahead trap."""
import random, struct
import numpy as np
import pytest
from conftest import run_engine
from analysis import naive
from analysis.data import EXEC, FILL, FEATURES, H1S, HORIZONS, i64, markout, spread_earned
from analysis.stats import holm

BASE = ["queue,queue,100000,36000,57300,500,100,0,0,0", "front,front,0,36000,57300,500,100,0,0,0"]
TRUTH = {"TICKA": (0.5, 0.30), "TICKB": (0.5, 0.70), "MEDA": (1.5, 0.60), "MEDB": (1.5, 1.80), "WIDEA": (4.0, 1.00), "WIDEB": (4.0, 3.00)}


@pytest.mark.parametrize("sym", ["TICKB", "MEDA"])
def test_book_matches_naive_python(synth, tmp_path, sym):
    tape = synth / "tapes" / f"{sym}.itch"
    run_engine(tape, tmp_path / "a", BASE)
    seen, bad = naive.compare(tape, np.fromfile(str(tmp_path / "a.exec.bin"), dtype=EXEC), stop=250_000)
    assert seen > 2000 and not bad, bad[:3]


@pytest.mark.parametrize("sym", list(TRUTH))
def test_known_price_impact(synth, tmp_path, sym):
    """Impact must equal alpha * jump, the number the generator was given."""
    run_engine(synth / "tapes" / f"{sym}.itch", tmp_path / "a", BASE)
    e = np.fromfile(str(tmp_path / "a.exec.bin"), dtype=EXEC)
    e = e[(e["hidden"] == 0) & (e["mid2"][:, H1S] > 0)]
    first = np.r_[True, np.diff(i64(e["parent"])) > 0]     # one value per incoming order
    half, impact = spread_earned(e)[first] * 0.005, (spread_earned(e) - markout(e))[first] * 0.005
    assert np.allclose(half, TRUTH[sym][0])
    se = impact.std() / np.sqrt(len(impact))
    assert abs(impact.mean() - TRUTH[sym][1]) < 4 * se


def test_no_informed_traders_no_adverse_selection(tmp_path):
    import subprocess
    from conftest import ROOT
    subprocess.run([ROOT / "build/itch_gen", tmp_path / "d.itch", "--alpha-scale", "0", "--seed", "3"], check=True)
    subprocess.run([ROOT / "build/extract", tmp_path / "d.itch", tmp_path, "--per-group", "2"], check=True)
    for sym in ("TICKB", "WIDEB"):
        run_engine(tmp_path / "tapes" / f"{sym}.itch", tmp_path / "a", BASE)
        e = np.fromfile(str(tmp_path / "a.exec.bin"), dtype=EXEC)
        e = e[(e["hidden"] == 0) & (e["mid2"][:, H1S] > 0)]
        e = e[np.r_[True, np.diff(i64(e["parent"])) > 0]]
        impact = (spread_earned(e) - markout(e)) * 0.005
        assert abs(impact.mean()) < 4 * impact.std() / np.sqrt(len(impact))


# ------------------------------------------------------------------ look-ahead
# Everything from message k on is replaced by a different future. Whatever was
# recorded up to and including the trade in message k must not move.

def scramble(raw, k, rng):
    out, i, n = bytearray(), 0, 0
    while i + 2 <= len(raw):
        size = int.from_bytes(raw[i:i + 2], "big")
        m = bytearray(raw[i + 2:i + 2 + size])
        if n >= k:
            t = chr(m[0])
            if n > k and rng.random() < 0.3 and t in "XDEU":
                m = None
            elif t in "AF":
                px = struct.unpack(">I", m[32:36])[0]
                m[32:36] = struct.pack(">I", max(100, px + 100 * rng.randint(-3, 3)))
            elif t in "EX":
                sh = struct.unpack(">I", m[19:23])[0]
                m[19:23] = struct.pack(">I", max(1, sh // 2))
        if m is not None:
            out += len(m).to_bytes(2, "big") + m
        i += 2 + size
        n += 1
    return bytes(out)


PAST = {"exec": ["ts", "age", "price", "bid", "ask", "bid_size", "ask_size", "level_before", "ahead_arrival", "side", "before"],
        "fill": ["ts", "age", "inst", "side", "price", "bid", "ask", "bid_size", "ask_size", "ahead_arrival", "queue_frac", "decision_ts", "before", "decision"]}


def leaks(tape, tmp, plant, cuts=6):
    """Names of recorded fields that changed when only the future changed."""
    raw, extra = tape.read_bytes()[:12_000_000], ["--plant", plant] if plant else []
    (tmp / "o.itch").write_bytes(raw)
    run_engine(tmp / "o.itch", tmp / "o", BASE, *extra)
    old = {k: np.fromfile(str(tmp / f"o.{k}.bin"), dtype=d) for k, d in (("exec", EXEC), ("fill", FILL))}
    rng, changed = random.Random(5), set()
    trades = old["exec"][(old["exec"]["hidden"] == 0) & (old["exec"]["shares"] > 1) & (old["exec"]["ts"] > 36100 * 10**9)]
    assert len(trades) > 200
    for c in range(cuts):
        k = int(trades["msg"][rng.randrange(len(trades) // 4, len(trades))])
        cut_ts = int(old["exec"]["ts"][old["exec"]["msg"] == k][0])
        (tmp / "n.itch").write_bytes(scramble(raw, k, rng))
        run_engine(tmp / "n.itch", tmp / "n", BASE, *extra)
        for kind, d in (("exec", EXEC), ("fill", FILL)):
            a, b = old[kind], np.fromfile(str(tmp / f"n.{kind}.bin"), dtype=d)
            a, b = a[a["msg"] <= k], b[b["msg"] <= k]
            if len(a) != len(b):
                changed.add(kind + ".count")
                continue
            changed |= {f"{kind}.{f}" for f in PAST[kind] if not np.array_equal(a[f], b[f])}
            for h, ns in enumerate(HORIZONS):           # markouts that were complete before the cut
                done = i64(a["ts"]) + ns < cut_ts
                if not np.array_equal(a["mid2"][done, h], b["mid2"][done, h]):
                    changed.add(f"{kind}.mid2")
    return changed


def test_the_future_cannot_change_the_past(synth, tmp_path):
    assert leaks(synth / "tapes" / "TICKB.itch", tmp_path, None) == set()


@pytest.mark.parametrize("plant", ["same_event", "future_mid"])
def test_planted_look_ahead_is_caught(synth, tmp_path, plant):
    assert "exec.before" in leaks(synth / "tapes" / "TICKB.itch", tmp_path, plant)


def test_holm():
    assert np.allclose(holm([0.01, 0.04, 0.03]), [0.03, 0.06, 0.06])


def test_python_score_matches_engine_feature_order():
    assert FEATURES == ["imb1", "imb5", "micro", "flow100ms", "flow1s", "ofi100ms", "ofi1s", "ret1s", "vol10s", "spread"]


# ------------------------------------------------------- compressed input, days

def test_compressed_file_gives_the_same_tapes(synth, tmp_path):
    import gzip, shutil, subprocess
    from conftest import ROOT
    with open(synth / "day.itch", "rb") as f, gzip.open(tmp_path / "day.gz", "wb", compresslevel=1) as g:
        shutil.copyfileobj(f, g)
    subprocess.run([ROOT / "build/extract", tmp_path / "day.gz", tmp_path, "--per-group", "2"], check=True)
    names = sorted(p.name for p in (synth / "tapes").iterdir())
    assert names == sorted(p.name for p in (tmp_path / "tapes").iterdir()) and len(names) == 6
    assert all((synth / "tapes" / n).read_bytes() == (tmp_path / "tapes" / n).read_bytes() for n in names)
    assert (synth / "symbols.csv").read_text() == (tmp_path / "symbols.csv").read_text()
    # a download that stopped early must be an error, not a short day
    whole = (tmp_path / "day.gz").read_bytes()
    (tmp_path / "cut.gz").write_bytes(whole[:len(whole) * 9 // 10])
    assert subprocess.run([ROOT / "build/extract", tmp_path / "cut.gz", tmp_path / "cut", "--per-group", "2"], capture_output=True).returncode == 1


def test_day_level_verdicts():
    from scipy import stats
    from analysis.days import over_days, verdicts
    x = [-0.3, -0.2, -0.4, -0.25, -0.35]
    r = over_days(x)
    assert np.isclose(r["p"], stats.ttest_1samp(x, 0).pvalue)
    assert np.allclose([r["lo"], r["hi"]], stats.t.interval(0.95, 4, np.mean(x), stats.sem(x)))
    v = {k["id"]: k for k in verdicts({"same": -0.3, "flipped": 0.3, "noise": 0.1}, {"same": x, "flipped": x, "noise": [1, -1, 0.5, -0.6, 0.2]})}
    assert [v[k]["holds"] for k in ("same", "flipped", "noise")] == [True, False, False]
    assert v["same"]["same_sign"] == 5 and v["flipped"]["same_sign"] == 0
    # with no real effect, "holds" must be rare: 11 hypotheses, 9 days, 5% for the whole family
    rng = np.random.default_rng(0)
    wrong = sum(any(r["holds"] for r in verdicts(dict.fromkeys(range(11), 1.0), dict(enumerate(rng.normal(size=(11, 9)))))) for _ in range(400))
    assert wrong / 400 < 0.05


def test_same_numbers_tool():
    from same_numbers import differences
    a = {"x": [1.0, 2.0], "s": "t"}
    assert not differences(a, {"x": [1.0, 2.0 + 1e-9], "s": "t"})
    assert differences(a, {"x": [1.0, 2.1], "s": "t"}) and differences(a, {"x": [1.0], "s": "t"}) and differences(a, {"x": [1.0, 2.0], "s": "u"})
