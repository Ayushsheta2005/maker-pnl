# Who pays the market maker?

**In NASDAQ stocks with spreads up to 5 cents, nobody paid enough: resting orders earned 0.52 to 0.60 cents a share from the spread, lost 0.79 to 0.95 cents within one second as the price moved against them, and needed the exchange's rebate to get close to even.** The damage came from incoming orders that used up the whole best price; a score built from what a maker can see beforehand did spot bad fills (AUC 0.62), but I could not show that pulling quotes on it makes money.

Data: every order on NASDAQ for one day, 2019-01-30 (368 million messages), 42 stocks and funds. **One day only**, and a Federal Reserve day. Treat it as a careful measurement of that day, not a law.

![Markout by horizon](results/full/markout.png)

## What was found

All numbers are **Measured** (raw file: [`results/full/numbers.json`](results/full/numbers.json), every table: [`results/full/tables.md`](results/full/tables.md)). Cents per share, 95% intervals in brackets.

**1. The spread is lost in about 10 milliseconds.** Real displayed orders, one second after the trade:

| Average quoted spread when chosen | Spread earned | Lost to price move | Left | Left with $0.0020 rebate |
|---|---|---|---|---|
| up to 1.2c (14 names) | +0.52 | -0.79 | **-0.27** [-0.34, -0.18] | -0.07 |
| 1.2 to 5c (14 names) | +0.60 | -0.95 | **-0.34** [-0.42, -0.28] | -0.14 |
| above 5c (14 names) | +4.43 | -4.39 | +0.04 [-0.32, +0.47] | +0.24 |

In the first two groups the loss is there at 100 ms, 1 s and 10 s. In wide names the sign changes with the horizon, so nothing is claimed.

**2. The loss comes from orders that clear the best price.** In the first group they are 54% of volume. After the rebate, makers lost $84K to them and made $20K from lone orders that did not clear the price. Clearing a price moves the mid by itself, but one second later the price has not come back.

![Which fills are bad](results/full/who.png)

**3. A simulated maker does no better than break-even.** 100 shares on each side, real queue position, 100 microseconds of delay, rebate included: +0.01 cents a share [-0.10, +0.12] in the tightest names, -0.11 [-0.20, -0.01] in the middle group. In total it made $117K from spreads and $28K from rebates, and lost $154K to price moves and $22K on inventory: **-$31K**.

![Where the money goes](results/full/split.png)

**4. The answer depends on the fill assumption as much as on speed.** In the tightest names, four fill rules give -0.10 to +0.12 cents at the same speed; only "always first in the queue" is clearly above zero. Going from no delay to 10 ms costs 0.06 cents there and 0.13 in the middle group under the base rule. Total dollars fall steadily (-$14K to -$50K), but the per-share effect of speed is inside the noise.

![Fill rules and speed](results/full/latency.png)

**5. Bad fills can be ranked in advance, but the money is not proven.** Trained 10:00-13:00, tested 13:00-15:55, using only what was known 100 microseconds before the fill: AUC 0.616 [0.575, 0.659]. Pulling quotes on that score beat always quoting by $489 per stock [41, 1,110], mostly by trading 82% less. Against a placebo that pulls just as often at the wrong time, the gain is $262 [-104, 796]. That is not a result.

## The 11 hypotheses, fixed before the run

| | Hypothesis | Estimate | p after Holm | Verdict |
|---|---|---|---|---|
| H1 | Real fills lose before rebate, spread up to 1.2c | -0.27c | 0.0002 | **yes** |
| H2 | Same, 1.2 to 5c | -0.34c | 0.000003 | **yes** |
| H3 | Same, above 5c | +0.04c | 1 | no |
| H4 | Orders with little queue behind them do worse | -0.25c | 0.43 | same sign in every group, not proven |
| H5 | Fills on the thin side of the book do worse | +0.03c | 1 | no |
| H6 | Incoming orders above 500 shares hurt more than 100 or fewer | -0.72c | 0.07 | likely, just misses |
| H7 | Simulated maker differs from zero, all names | -0.53c | 0.76 | not proven |
| H8 | 10 ms is worse than no delay, per share | -0.26c | 1 | not proven |
| H9 | Score ranks bad fills out of sample | AUC 0.616 | 0.00003 | **yes** |
| H10 | Pulling on the score beats always quoting | +$489 | 0.50 | not proven |
| H11 | It beats the placebo | +$262 | 1 | not proven |

## How it works

1. `extract` streams the 11 GB file with a fixed 8 MB buffer, picks 42 symbols **using 09:30-10:00 only**, and saves one small file per symbol.
2. `maker_run` rebuilds each order book order by order. It records every real fill with what was visible before it and the mid price at ten horizons from 0 to 5 minutes. On the same pass it runs 24 simulated makers (4 fill rules, 6 delays).
3. Python does the statistics.

- **P&L is integer money and splits exactly** into spread, adverse selection, inventory and rebate. Two other ways of computing the total must match to the last unit. They did in all 1,764 runs.
- **Fill rules from generous to harsh:** always first in the queue; real queue position from the order data; only when the level is used up. A fourth rule was added after the first run: 35% of the shares filled in the base case come from assuming that an opposite order arriving at our price trades with us, so one version leaves those out.
- **Intervals** resample stocks and 5-minute blocks separately, because fills close in time share the same price move.
- Definitions, reasoning and the critique of the first draft: [`PLAN.md`](PLAN.md).

## Why believe it

| Check | Result |
|---|---|
| A separate, simple Python order book on all 42 tapes | 989,213 executions compared (price, size, side, queue ahead and behind, best prices): 0 differences |
| Same orders sent to hftbacktest's queue model, 8 stocks | All 24,239 of its fills are ours too, 99.6% at the same nanosecond. We fill 1,538 more orders, all from two rules it lacks: hidden trades (979) and trades through our price (559) |
| Synthetic market with known price impact | Recovered in all six symbols (0.30 put in, 0.30 out; 3.00 in, 2.93 out) |
| Replace the future, keep the past | No recorded number moved. Two look-ahead bugs planted on purpose were both caught |
| Hand-worked and random markets | 681,986 checks, also with address and undefined-behaviour sanitizers |
| Break the engine on purpose, 11 ways | 11 of 11 caught (`tests/mutants.py`) |

Robustness of finding 1 (left at one second, before rebate):

| Version | Up to 1.2c | 1.2 to 5c | Above 5c |
|---|---|---|---|
| Base | -0.27 [-0.34, -0.18] | -0.34 [-0.42, -0.28] | +0.04 [-0.32, +0.47] |
| Micro-price instead of mid | -0.29 [-0.36, -0.21] | -0.35 [-0.41, -0.28] | +0.01 [-0.39, +0.46] |
| Until 13:00 | -0.28 [-0.38, -0.19] | -0.36 [-0.45, -0.29] | +0.10 [-0.40, +0.68] |
| After 13:00 | -0.26 [-0.34, -0.16] | -0.33 [-0.42, -0.25] | -0.02 [-0.35, +0.41] |
| Without 14:00-15:00 | -0.27 [-0.35, -0.19] | -0.34 [-0.41, -0.27] | +0.06 [-0.34, +0.54] |
| Without the 4 funds | -0.25 [-0.34, -0.15] | -0.32 [-0.38, -0.26] | same |
| Every incoming order counts the same | -0.13 [-0.21, -0.03] | -0.22 [-0.27, -0.17] | +0.36 [-0.02, +0.81] |

The loss is broad: 27 of the 28 names in the first two groups lose before the rebate, and 24 still lose after $0.0020. It is smaller when a 100-share order counts as much as a 10,000-share one, because the large orders do the damage.

![Prediction and P&L](results/full/policy.png)
![Fed decision](results/full/fed.png)

At the 14:00 Fed decision spreads widened for a few minutes. It is one event, so the chart is a case study and no claim is made.

## Limits

- **One day.** No interval here covers how days differ from each other.
- "Real makers" means every displayed resting order. Some belong to investors, not market makers.
- NASDAQ's book only. The mid is NASDAQ's, not the national best price.
- Which orders clear the best price is known only as they arrive. It explains the loss; it is not a signal to trade on.
- The simulated maker does not move the market and does not shift its quotes when it holds stock.
- The $0.0020 rebate is an assumption. Larger firms got more: [filing SR-NASDAQ-2018-001](https://www.govinfo.gov/link/fr/83/2860) lists a $0.0029 tier. At that rate the first group is about +0.02 cents after one second and the second about -0.05.

## Run it

```bash
uv venv --python 3.12 && uv pip install -r requirements.txt
```
```bash
.venv/bin/python run.py full /path/to/01302019.NASDAQ_ITCH50
```
```bash
.venv/bin/python run.py quick
```
```bash
ctest --test-dir build && .venv/bin/python -m pytest -q tests
```
`quick` builds a small synthetic market and needs no data. `run.py checks` repeats the two outside comparisons. Measured on an Apple M5 laptop: `full` took 28 seconds on an idle machine and 73 on a busy one, with no process above 0.55 GB of memory and 2.6 GB of working files in `out/`.

Tools: C++20, Python, NumPy, SciPy, Matplotlib, [hftbacktest](https://github.com/nkaz001/hftbacktest) (MIT) for the fill check. The decoder and order book headers come from Tickwire (MIT). Data: NASDAQ TotalView-ITCH 5.0 sample file.
