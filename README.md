# Who pays the market maker?

**In NASDAQ stocks with spreads up to 5 cents, nobody paid enough: resting orders earned 0.50 to 0.59 cents a share from the spread, lost 0.78 to 0.98 cents within one second as the price moved against them, and stayed slightly below zero even with a $0.0020 rebate.** I found this on one day, fixed the test, and then it held on all nine further days; a score built from what a maker can see beforehand ranks bad fills (AUC 0.64), but I could not show that pulling quotes on it makes money.

Data: every order on NASDAQ on ten days from 2019 to 2021 (3.46 billion messages), 42 stocks and funds a day, 155 different names in all.

![Ten days](results/days/days.png)

## What was found

All numbers are **Measured**. Unless marked "first day", they are means over the nine new days with one number per day, in cents per share, with 95% intervals over days. Every table: [`results/days/summary.md`](results/days/summary.md). The first day (2019-01-30) is where the questions came from, so it is shown but not counted; its tables are in [`results/full/tables.md`](results/full/tables.md).

**1. The spread is lost in about 10 milliseconds.** Real displayed orders, one second after the trade:

| Average quoted spread when chosen | Spread earned | Lost to price move | Left | Left with $0.0020 rebate | Days with a loss before rebate |
|---|---|---|---|---|---|
| up to 1.2c (14 names a day) | +0.50 | -0.78 | **-0.28** [-0.32, -0.24] | -0.08 | 9 of 9 |
| 1.2 to 5c (14 names a day) | +0.59 | -0.98 | **-0.39** [-0.42, -0.36] | -0.19 | 9 of 9 |
| above 5c (14 names a day) | +3.68 | -4.11 | -0.43 [-0.61, -0.25] | -0.23 | 9 of 9 |

In the first two groups, at least 90% of the one-second price move had already happened after 10 ms, on every one of the ten days.

**Wide spreads are less clear.** The first day suggested they pay for themselves (+0.04). The nine new days say they do not after one second, so that reading was wrong. But the loss is not there at 100 ms (+0.19 [-0.02, +0.41]), and it disappears when every incoming order counts the same (0.00 [-0.14, +0.15]).

![Markout by horizon](results/days/markout.png)

**2. The loss comes from orders that clear the best price.** In the first group they are 49% of volume. After the rebate, makers lost $33K a day to them [$22K, $44K] and made $7K from lone orders that did not clear the price [$5K, $10K]. Clearing a price moves the mid by itself, but one second later the price has not come back.

![Which fills are bad](results/days/who.png)

**3. A simulated maker breaks even at best.** 100 shares on each side, real queue position, 100 microseconds of delay, rebate included: -0.01 cents a share [-0.04, +0.02] in the tightest names, -0.16 [-0.21, -0.10] in the middle group, -1.49 [-2.25, -0.72] in wide ones. On an average day it made $83K from spreads and $20K from rebates, and lost $121K to price moves and $16K on inventory: **-$34K** [-$42K, -$26K]. It lost on all nine days.

![Where the money goes](results/days/split.png)

**4. The answer depends on the fill assumption as much as on speed.** In the tightest names, four fill rules give -0.13 to +0.09 cents at the same speed; only "always first in the queue" is clearly above zero. Going from no delay to 10 ms costs 0.06 cents there [0.03, 0.09] and 0.14 in the middle group [0.10, 0.18] ([chart](results/days/latency.png)).

**5. Bad fills can be ranked in advance, but the money is not proven.** Trained 10:00-13:00, tested 13:00-15:55 the same day, using only what was known 100 microseconds before the fill: AUC 0.636 [0.627, 0.645]. Pulling quotes on that score beat always quoting by $274 per stock [197, 351], but mostly by not trading: it kept 3% to 10% of the shares. Against a placebo, the same signal 30 seconds late, the gain is $49 [-12, 110]. That is not a result ([chart](results/days/policy.png)).

## The 11 hypotheses

Fixed before the first real run. The rule for the nine new days was written and committed before any of them was read ([`PLAN.md`](PLAN.md), "More days"): the mean must have the first day's sign and p below 0.05 after Holm's correction.

| | Hypothesis | First day | Nine new days | p after Holm | Same sign | Holds |
|---|---|---|---|---|---|---|
| H1 | Real fills lose before rebate, spread up to 1.2c | -0.27c | -0.28c [-0.32, -0.24] | 0.000001 | 9 of 9 | **yes** |
| H2 | Same, 1.2 to 5c | -0.34c | -0.39c [-0.42, -0.36] | 0.00000005 | 9 of 9 | **yes** |
| H3 | Same, above 5c | +0.04c | -0.43c [-0.61, -0.25] | 0.004 | 0 of 9 | **no, the sign flipped** |
| H4 | Orders with little queue behind them do worse, all names | -0.25c | -0.14c [-0.29, +0.01] | 0.12 | 7 of 9 | no |
| H5 | Fills on the thin side minus the thick side of the book | +0.03c | +0.16c [+0.09, +0.23] | 0.005 | 9 of 9 | yes: the thick side does worse |
| H6 | Incoming orders above 500 shares hurt more than 100 or fewer | -0.72c | -0.81c [-1.09, -0.53] | 0.001 | 9 of 9 | yes |
| H7 | Simulated maker, all names | -0.53c | -0.55c [-0.80, -0.30] | 0.005 | 9 of 9 | yes, it loses |
| H8 | 10 ms is worse than no delay, per share | -0.26c | -0.44c [-0.64, -0.24] | 0.005 | 9 of 9 | yes |
| H9 | Score ranks bad fills out of sample | AUC 0.616 | AUC 0.636 [0.627, 0.645] | 0.000000006 | 9 of 9 | **yes** |
| H10 | Pulling on the score beats always quoting | +$489 | +$274 [197, 351] | 0.0003 | 9 of 9 | yes, mostly by trading less |
| H11 | It beats the placebo | +$262 | +$49 [-12, 110] | 0.12 | 7 of 9 | no |

Two of these hide differences between groups (description only). H4: in the first two groups, orders with little queue behind them clearly did worse, by 0.25 and 0.21 cents; wide names add only noise. H5: the thick side does worse in the two wider groups; in the tightest one there is no clear difference.

## How it works

1. `extract` streams the file (NASDAQ's `.gz` works as it is) with a fixed 8 MB buffer, picks 42 symbols **using 09:30-10:00 only**, and saves one small file per symbol.
2. `maker_run` rebuilds each order book order by order. It records every real fill with what was visible before it and the mid price at ten horizons from 0 to 5 minutes. On the same pass it runs 24 simulated makers (4 fill rules, 6 delays).
3. Python does the statistics.

- **P&L is integer money and splits exactly** into spread, adverse selection, inventory and rebate. Two other ways of computing the total must match to the last unit. They did in all 17,640 runs.
- **Fill rules from generous to harsh:** always first in the queue; real queue position from the order data; only when the level is used up. A fourth rule was added after the first run: on the first day, 35% of the shares filled in the base case came from assuming that an opposite order arriving at our price trades with us, so one version leaves those out.
- **Intervals over days** are t-intervals on one number per day, because stocks move together within a day. Inside a single day, stocks and 5-minute blocks are resampled separately, because fills close in time share the same price move.
- Definitions, reasoning and the critique of the first draft: [`PLAN.md`](PLAN.md).

## Why believe it

| Check | Result |
|---|---|
| A separate, simple Python order book on every tape of all ten days | 7,980,709 executions compared (price, size, side, queue ahead and behind, best prices): 0 differences |
| The first day run again on a GitHub Linux machine | Same numbers as on the laptop |
| Same orders sent to hftbacktest's queue model, 8 stocks, first day | All 24,239 of its fills are ours too, 99.6% at the same nanosecond. We fill 1,538 more orders, all from two rules it lacks: hidden trades (979) and trades through our price (559) |
| Synthetic market with known price impact | Recovered in all six symbols (0.30 put in, 0.30 out; 3.00 in, 2.93 out) |
| Replace the future, keep the past | No recorded number moved. Two look-ahead bugs planted on purpose were both caught |
| Hand-worked and random markets | 681,986 checks, also with address and undefined-behaviour sanitizers |
| Break the engine on purpose, 11 ways | 11 of 11 caught (`tests/mutants.py`) |

Other versions of finding 1 (left at one second, before rebate, mean of the nine new days):

| Version | Up to 1.2c | 1.2 to 5c | Above 5c |
|---|---|---|---|
| Base | -0.28 [-0.32, -0.24] | -0.39 [-0.42, -0.36] | -0.43 [-0.61, -0.25] |
| Micro-price instead of mid | -0.32 [-0.35, -0.29] | -0.39 [-0.43, -0.36] | -0.46 [-0.71, -0.21] |
| Until 13:00 | -0.31 [-0.35, -0.27] | -0.41 [-0.45, -0.37] | -0.47 [-0.65, -0.28] |
| After 13:00 | -0.25 [-0.29, -0.22] | -0.36 [-0.40, -0.33] | -0.35 [-0.56, -0.14] |
| Without 14:00-15:00 | -0.29 [-0.33, -0.24] | -0.39 [-0.43, -0.36] | -0.43 [-0.61, -0.24] |
| Every incoming order counts the same | -0.12 [-0.16, -0.08] | -0.25 [-0.28, -0.22] | 0.00 [-0.14, +0.15] |

The loss is broad: over the nine days, 248 of 252 name-days in the first two groups lose before the rebate, and 222 still lose after $0.0020. It is smaller when a 100-share order counts as much as a 10,000-share one, because the large orders do the damage.

## Limits

- **Ten days, 2019 to 2021.** They are the full days NASDAQ offers as samples, not a random draw: six of the nine new ones fall on the 27th to 30th of a month. Some names appear on several days.
- "Real makers" means every displayed resting order. Some belong to investors, not market makers.
- NASDAQ's book only. The mid is NASDAQ's, not the national best price.
- Which orders clear the best price is known only as they arrive. It explains the loss; it is not a signal to trade on.
- The simulated maker does not move the market and does not shift its quotes when it holds stock.
- The $0.0020 rebate is an assumption, kept the same for all years. Larger firms got more: [filing SR-NASDAQ-2018-001](https://www.govinfo.gov/link/fr/83/2860) lists a $0.0029 tier. At that rate the first group is at +0.01 cents after one second [-0.03, +0.05] and the second at -0.10 [-0.13, -0.07].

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
`quick` builds a small synthetic market and needs no data. Another day: `run.py full FILE.gz --day 2019-07-30`, then `run.py days` for the summary. The GitHub job [`more-days.yml`](.github/workflows/more-days.yml) downloads and runs all ten days by itself, so no 4 GB file has to touch your machine. `run.py checks` repeats the two outside comparisons. Measured on an Apple M5 laptop with the unpacked first day: `full` took 28 seconds on an idle machine and 73 on a busy one, with no process above 0.55 GB of memory and 2.6 GB of working files in `out/`.

Tools: C++20, Python, NumPy, SciPy, Matplotlib, [hftbacktest](https://github.com/nkaz001/hftbacktest) (MIT) for the fill check. The decoder and order book headers come from Tickwire (MIT). Data: NASDAQ TotalView-ITCH 5.0 [sample files](https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/).
