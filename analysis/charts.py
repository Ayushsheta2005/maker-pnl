"""Charts for the README. Static PNGs, one light theme, validated palette."""
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib import font_manager
import numpy as np

# Helvetica Neue on a Mac, Liberation Sans (same widths) on Linux.
FONT = next((f for f in ("Helvetica Neue", "Liberation Sans") if f in font_manager.get_font_names()), "DejaVu Sans")
INK, INK2, GRID, AXIS = "#191919", "#666666", "#e7e7e7", "#c2c2c2"
COLOR = {"tick": "#257de0", "medium": "#f47230", "wide": "#00b894"}
NAME = {"tick": "Spread up to 1.2c", "medium": "1.2 to 5c", "wide": "Above 5c"}
plt.rcParams.update({"font.family": FONT, "font.size": 10, "axes.edgecolor": AXIS, "axes.labelcolor": INK2,
                     "xtick.color": INK2, "ytick.color": INK2, "text.color": INK, "axes.spines.top": False, "axes.spines.right": False,
                     "axes.spines.left": False, "axes.grid": True, "axes.grid.axis": "y", "grid.color": GRID, "grid.linewidth": 0.8,
                     "axes.axisbelow": True, "ytick.major.size": 0, "xtick.major.size": 0, "legend.frameon": False, "savefig.dpi": 170,
                     "axes.titlesize": 10.5, "axes.titlelocation": "left", "axes.titleweight": "bold", "lines.solid_capstyle": "round"})


def finish(fig, title, sub, path, top=0.84):
    fig.text(0.012, 0.985, title, fontsize=13, fontweight="bold", va="top")
    fig.text(0.012, 0.93, sub, fontsize=9.5, color=INK2, va="top")
    fig.tight_layout(rect=(0, 0, 1, top))
    fig.savefig(path)
    plt.close(fig)


def zero(ax):
    ax.axhline(0, color=INK2, lw=1)


def points(ax, x, items, color, **k):
    e = np.array([[i["est"], i["lo"], i["hi"]] for i in items])
    ax.vlines(x, e[:, 1], e[:, 2], color=color, lw=2, alpha=0.45)
    ax.plot(x, e[:, 0], "o", ms=8, color=color, mec="white", mew=1.5, **k)


def markouts(R, path):
    from .report import H_NAME
    gs = [g for g in R["curve"] if g != "all"]
    fig, axes = plt.subplots(1, len(gs), figsize=(11, 4.1))
    x = np.arange(1, len(H_NAME) + 1)
    for ax, g in zip(np.atleast_1d(axes), gs):
        c = R["curve"][g]
        e = np.array([[i["est"], i["lo"], i["hi"]] for i in c])
        zero(ax)
        ax.fill_between(x, e[:, 1], e[:, 2], color=COLOR[g], alpha=0.12, lw=0)
        ax.plot(x, e[:, 0], color=COLOR[g], lw=2)
        sp = R["split"][g]["spread"]["est"]
        ax.plot([0, 1], [sp, e[0, 0]], color=COLOR[g], lw=2, alpha=0.4)
        ax.plot([0], [sp], "o", ms=8, color=COLOR[g], mec="white", mew=1.5)
        ax.annotate(f"{sp:.2f}c earned", (0, sp), xytext=(8, 0), textcoords="offset points", va="center", fontsize=9)
        ax.set_xticks([0, 1, 3, 5, 7, 8, 9, 10], ["trade", "0", "100 us", "10 ms", "1 s", "10 s", "1 min", "5 min"], rotation=40, ha="right", fontsize=8.5)
        ax.set_title(NAME[g])
    np.atleast_1d(axes)[0].set_ylabel("cents per share, before rebate")
    finish(fig, "What a resting order keeps after the trade", R.get("note", "") + "Real displayed fills. Start: spread earned. Line: what is left as the price moves. Band: 95% interval. Vertical scales differ.", path)


def split(R, path, base):
    gs = [g for g in R["curve"] if g != "all"]
    fig, axes = plt.subplots(1, len(gs), figsize=(11, 4.1))
    parts = [("Spread", "spread"), ("Adverse\nselection", "adverse"), ("Inventory", "inventory"), ("Rebate", None), ("Total", "total")]
    for ax, g in zip(np.atleast_1d(axes), gs):
        b, level, seen = R["sim"][base][g], 0.0, [0.0]
        for i, (_, k) in enumerate(parts):
            v = 0.2 if k is None else b[k]["est"]
            lo = 0.0 if k == "total" else level
            col = "#257de0" if v >= 0 else "#ec4647"
            ax.bar(i, v, bottom=lo, width=0.55, color=INK2 if k == "total" else col)
            if k == "total":
                ax.vlines(i, b[k]["lo"], b[k]["hi"], color=INK, lw=1.5)
            top = max(lo, lo + v) if k != "total" else max(0, b[k]["hi"])
            ax.annotate(f"{v:+.2f}", (i, top), xytext=(0, 4), textcoords="offset points", ha="center", fontsize=9)
            level = lo + v
            seen += [lo, lo + v] + ([b[k]["lo"], b[k]["hi"]] if k == "total" else [])
        zero(ax)
        pad = 0.12 * (max(seen) - min(seen))
        ax.set_ylim(min(seen) - pad / 2, max(seen) + pad)
        ax.set_xticks(range(5), [p[0] for p in parts], fontsize=8.5)
        ax.set_title(NAME[g])
    np.atleast_1d(axes)[0].set_ylabel("cents per share")
    finish(fig, "Where the simulated maker's money comes from and goes", R.get("note", "") + "Base case: real queue position, 100 us latency, $0.0020 rebate. Blue adds, red takes away. Line on Total: 95% interval.", path)


def who(R, path):
    from .report import CUT_NAMES
    gs = [g for g in R["curve"] if g != "all"]
    fig, axes = plt.subplots(1, 3, figsize=(11, 4.3))
    labels = {"queue": ("Queue behind the order", ["up to 1/3", "middle", "above 2/3"]),
              "own": ("Maker's side of the book", ["thin", "balanced", "thick"]),
              "taker": ("Incoming order", ["alone", "follows\nanother", "clears\nthe price"])}
    for ax, (n, (title, ticks)) in zip(axes, labels.items()):
        zero(ax)
        for j, g in enumerate(gs):
            sc = R["split"][g]["spread"]["est"]
            items = [{k: i[k] / sc for k in ("est", "lo", "hi")} for i in R["cuts"][n][g]]
            points(ax, np.arange(3) + (j - 1) * 0.2, items, COLOR[g], label=NAME[g])
        ax.set_xticks(range(3), ticks)
        ax.set_title(title)
    axes[0].set_ylabel("markout at 1 s / average spread earned")
    fig.legend(*axes[0].get_legend_handles_labels(), fontsize=9, loc="upper right", bbox_to_anchor=(0.99, 0.9 if "note" in R else 0.985), ncols=3)
    finish(fig, "Which fills are bad", R.get("note", "") + "Real displayed fills, before rebate. 1 = keeps the whole half spread, 0 = keeps nothing. Bars: 95% intervals.", path)


def latency(R, path):
    from .report import LATENCIES, RULES, LAT_NAME
    col = {"front": "#257de0", "postonly": "#f47230", "queue": "#00b894", "through": "#6a4ce2"}
    nm = {"front": "always first in the queue", "postonly": "real queue, opposite orders miss us", "queue": "real queue position (base)", "through": "only when the level is used up"}
    gs = [g for g in R["curve"] if g != "all"]
    fig, axes = plt.subplots(1, len(gs), figsize=(11, 4.3))
    for ax, g in zip(np.atleast_1d(axes), gs):
        zero(ax)
        for j, r in enumerate(RULES):
            pick = [k for k, l in enumerate(LATENCIES) if r != "through" or l >= 100_000]   # fewer than 1.2M shares below that
            items = [R["sim"][f"{r}_{LATENCIES[k]}"][g]["total"] for k in pick]
            x = np.array(pick) + (j - 1.5) * 0.15
            ax.plot(x, [i["est"] for i in items], color=col[r], lw=2)
            points(ax, x, items, col[r], label=nm[r])
        ax.set_xticks(range(6), [LAT_NAME[l] for l in LATENCIES], fontsize=8.5)
        ax.set_title(NAME[g])
    axes = np.atleast_1d(axes)
    axes[0].set_ylabel("total P&L, cents per share")
    fig.legend(*axes[0].get_legend_handles_labels(), fontsize=9, loc="upper left", bbox_to_anchor=(0.005, 0.9), ncols=4)
    finish(fig, "The answer depends on the fill assumption as much as on speed",
           R.get("note", "") + "Simulated maker, rebate included, by delay. Bars: 95% intervals. The harshest rule is not drawn below 100 us, where it has too few fills.", path, top=0.82)


def fed(R, path):
    gs = [g for g in R["curve"] if g != "all"]
    fig, axes = plt.subplots(1, 2, figsize=(11, 4.1))
    x = 13 + (np.arange(24) + 0.5) / 12
    for ax, key, title in ((axes[0], "quoted_vs_1pm_hour", "Quoted spread, 1 = average of 13:00-14:00"), (axes[1], "ratio", "Markout at 1 s / spread earned")):
        for g in gs:
            f = R["fed"][g]
            y = np.array(f[key]) if key != "ratio" else np.array(f["markout"]) / np.array(f["spread"])
            ax.plot(x, y, color=COLOR[g], lw=2, label=NAME[g])
        ax.axvline(14, color=INK2, lw=1.5, ls=(0, (6, 4)))
        ax.set_xticks([13, 13.5, 14, 14.5, 15], ["13:00", "13:30", "14:00", "14:30", "15:00"])
        ax.set_title(title)
    zero(axes[1])
    axes[0].legend(fontsize=8.5)
    finish(fig, "Around the 14:00 Fed decision", "Real displayed fills, 5-minute averages. One event, so this is a case study and not a test.", path)


def policy(R, path):
    gs = list(R["policy"]["queue_100000"])
    fig, axes = plt.subplots(1, 2, figsize=(11, 4.1), gridspec_kw={"width_ratios": [1, 1.3]})
    ax = axes[0]
    zero(ax)
    points(ax, np.arange(1, 6), R["quintiles"]["all"], "#257de0")
    ax.set_xticks(range(1, 6), ["1\nworst", "2", "3", "4", "5\nbest"])
    ax.set_title("Edge at 1 s with rebate, by score fifth (c/share)")
    ax = axes[1]
    zero(ax)
    for j, (n, c, lab) in enumerate((("always", "#257de0", "always quote"), ("signal", "#f47230", "pull on the score"), ("placebo", "#00b894", "placebo: score 30 s late"))):
        points(ax, np.arange(len(gs)) + (j - 1) * 0.2, [R["policy"]["queue_100000"][g][n]["usd_per_symbol"] for g in gs], c, label=lab)
    ax.set_xticks(range(len(gs)), [NAME.get(g, "All") for g in gs])
    ax.set_title("Afternoon P&L, dollars per symbol")
    fig.legend(*ax.get_legend_handles_labels(), fontsize=9, loc="upper right", bbox_to_anchor=(0.99, 0.9 if "note" in R else 0.955), ncols=3)
    finish(fig, "Seeing bad fills coming, and acting on it", R.get("note", "") + "Score fitted 10:00-13:00, used 13:00-15:55 inside the simulator with 100 us latency. Bars: 95% intervals.", path)


def build(R, results, fed_day=True):
    markouts(R, results / "markout.png")
    split(R, results / "split.png", "queue_100000")
    who(R, results / "who.png")
    latency(R, results / "latency.png")
    if fed_day:
        fed(R, results / "fed.png")
    policy(R, results / "policy.png")


def days(facts, pooled, groups, path):
    """One panel per group: each day's estimate, the first day hollow, the mean of the new days as a band."""
    names = list(facts)
    fig, axes = plt.subplots(1, len(groups), figsize=(11, 4.6))
    x = np.arange(len(names))
    for ax, g in zip(np.atleast_1d(axes), groups):
        zero(ax)
        m = pooled[g]["markout"]
        ax.axhspan(m["lo"], m["hi"], color=COLOR[g], alpha=0.12, lw=0)
        ax.axhline(m["est"], color=COLOR[g], lw=1.5, ls=(0, (6, 4)))
        points(ax, x, [f[g]["markout"] for f in facts.values()], COLOR[g])
        ax.plot(x[:1], [facts[names[0]][g]["markout"]["est"]], "o", ms=8, color="white", mec=COLOR[g], mew=2)
        ax.set_xticks(x, names, rotation=55, ha="right", fontsize=8.5)
        ax.set_title(f"{NAME[g]}: mean {m['est']:+.2f}c")
    np.atleast_1d(axes)[0].set_ylabel("cents per share, before rebate")
    finish(fig, "What a resting order has left after one second, day by day",
           "Dots: each day, with 95% intervals. Hollow: the first day, not counted. Dashed line and band: mean of the new days and its 95% interval. Scales differ.", path)
