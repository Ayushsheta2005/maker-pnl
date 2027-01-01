# Plan: who pays the market maker?

Written before any result of this project was seen. (An older simulation on 8 symbols had been seen: near zero P&L at zero latency, about -$9,100 at 10 ms.) Changes made later are listed at the end with the reason.

## Question

When a passive order is filled, how much does it earn from the spread, how much does it lose because the price then moves against it, who is on the other side, and can the bad fills be seen coming?

## Definitions

Prices are integers in 1e-4 dollars. Money is an integer in units of 5e-5 dollars (half of 1e-4), so a mid price and a rebate of $0.00295 are both exact.

For one maker fill: side `s` (+1 bought, -1 sold), shares `q`, price `p`, mid just before the incoming order `m0`, mid `h` later `m(h)`, mid at the end of the run `mT`, rebate `r` per share.

| Name | Formula (per share) |
|---|---|
| Quoted spread | `ask - bid`, averaged over time |
| Effective spread (taker pays) | `2 s (m0 - p)` |
| Realised spread at `h` (maker keeps) | `2 s (m(h) - p)` |
| Price impact at `h` | effective - realised = `-2 s (m(h) - m0)` |
| Markout at `h` | `s (m(h) - p)`, half the realised spread |

**P&L split of a fill.** The four parts telescope, so they add up exactly:

```
s q (mT - p) + r q  =  s q (m0 - p)       spread earned
                     + s q (m(h) - m0)    adverse selection (negative = loss)
                     + s q (mT - m(h))    inventory: holding the position after h
                     + r q                rebate
```

Second route to the same total, computed separately: `cash + position * mT + rebates`, and `spread earned + sum(position * change in mid) + rebates`. All three must match to the last unit.

Headline horizon `h` = **1 second**. Also 0 (right after the incoming order), 10 us, 100 us, 1 ms, 10 ms, 100 ms, 10 s, 1 min, 5 min.

**Incoming order ("parent").** One aggressive order can hit many resting orders. Consecutive executions with the same symbol, nanosecond and side are one parent. `m0` is the mid before its first execution.

## Data and samples

- NASDAQ ITCH 5.0, 2019-01-30, one full day, NASDAQ's own book only.
- **Choosing symbols, using only 09:30-10:00:** NASDAQ-listed (so the book we see is the main one), price $5 or more, two-sided book for at least 95% of the half hour, trading normally. Sort into groups by time-weighted quoted spread: **tick** (up to 1.2 cents), **medium** (1.2 to 5 cents), **wide** (above 5 cents). Take the 14 with the most executions in each group: 42 symbols.
- **Study window:** 10:00-15:55. The half hour that chose the symbols is not used for results. The tape is read to 16:00 so 5-minute markouts exist.
- **Prediction:** train 10:00-13:00, test 13:00-15:55. The Fed decision at 14:00 is inside the test.

## Two views

**A. Real liquidity providers.** Every execution against a displayed resting order. We know its side, price, age, how much was ahead of it when it arrived, how much was behind it when it was hit, and the incoming order. Hidden executions are reported separately.

**B. Simulated maker.** 100 shares at the best bid and the best ask, moves when the best price moves, stops a side at 500 shares. An action takes effect `L` after the event that caused it. Latencies 0, 1 us, 10 us, 100 us (**base**), 1 ms, 10 ms.

Fill rules, from generous to harsh:

| Rule | Filled when |
|---|---|
| `front` (optimistic) | anything trades at our price or worse: we are always first in the queue |
| `queue` (base) | everything that was ahead of us has traded or cancelled, then the next trade is ours; or the price trades through us; or an opposite order arrives at our price |
| `through` (pessimistic) | only when the level is used up: a trade at a worse price, or an opposite order at our price |

Rebate: $0.0020 per share as the base (assumption), plus $0.0029 (a volume-tier rate in a 2018 Nasdaq filing), and the break-even rebate.

## Statistics

- Main number per group: per-share value for each symbol, then the plain average over symbols, so one busy symbol does not decide the answer.
- Errors: two-way block bootstrap. Resample symbols and, independently, 5-minute blocks of the day (the same blocks for all symbols, because the market moves together). 2,000 draws, 95% percentile intervals.
- The hypotheses below are fixed now. Holm correction over this list. Every other cut is description, shown with intervals and no significance claims.

| # | Hypothesis |
|---|---|
| H1 | Real displayed fills lose money before rebates at 1 s, in tick names |
| H2 | The same in medium names |
| H3 | The same in wide names |
| H4 | Fills with little queue behind them do worse than fills with a lot behind them |
| H5 | Fills when the maker's own side of the book is thin do worse |
| H6 | Fills against larger incoming orders do worse |
| H7 | The simulated maker (`queue`, 100 us, base rebate) has non-zero P&L per share, all symbols |
| H8 | 10 ms latency is worse per share than 0 |
| H9 | A score from features known before the fill ranks test-sample fills better than chance |
| H10 | Pulling quotes on that score improves test P&L per symbol against always quoting |
| H11 | It also beats a placebo that pulls equally often but at the wrong time |

Exact cuts, fixed before the first run on real data:

- H4: shares behind the order divided by shares at that price before the trade; bottom third (up to 1/3) against top third (above 2/3).
- H5: maker's side share of the size at the two best prices; up to 1/3 against above 2/3.
- H6: incoming order above 500 shares against 100 or fewer.
- H7, H8: cents per share. H9: area under the ROC curve for "markout at 1 s plus rebate is negative", per symbol, minus 0.5. H10, H11: dollars per symbol for the afternoon.
- Ridge penalty 0.01 per observation on scaled features; targets clipped at 10 half-spreads. Not tuned.

**What counts as a finding:** the corrected test passes, the sign holds in the `front` and `through` versions where that applies, and it holds at 100 ms and 10 s as well as 1 s. Otherwise it is reported as mixed or as nothing found.

## The prediction test

- Target: markout at 1 s plus rebate, per share, divided by the symbol's average half-spread in training.
- Features as they were `L` before the fill, the last moment we could have acted: queue imbalance at the best price and over 5 levels, micro-price, signed trade flow (100 ms, 1 s), order-flow imbalance (100 ms, 1 s), recent mid move, volatility, spread, share of the queue ahead of us.
- Model: ridge regression, one per spread group, features scaled per symbol with training data only. Pull a side when predicted net edge is below zero. Zero is the natural threshold, so nothing is tuned on it.
- P&L test: rerun the simulator on the afternoon with the rule inside it, so lost fills, lost queue position and the delay of the cancel are all paid for.

## Critique of the first draft, and what changed

| Problem | Fix |
|---|---|
| **Look-ahead in features.** State read after the trade already contains it. | State is stored before the parent's first message, with its message number. A test scrambles the future and requires the past to stay the same; planted leaks must fail it. |
| **Look-ahead in the signal.** State just before a fill is too late to act on. | Prediction uses state `L` before the fill. "Just before" is reported only as an upper bound. |
| **Look-ahead in choosing symbols** by whole-day volume. | Chosen from 09:30-10:00 only, results start at 10:00. |
| **Optimistic fills in the old simulator.** (1) With zero latency it could react in the middle of one incoming order. (2) If the level emptied and an opposite order arrived at our price, it gave no fill, though that is the most toxic fill there is. (3) It ignored hidden trades at or through our price. | (1) Actions apply only after all messages with the same timestamp. (2), (3) Now fills. Three fill rules give a range. |
| **Queue position.** | Exact in the data: each cancel and execution is known to be ahead of or behind us. New orders and replaced orders go to the back. |
| **Overlapping markouts** make naive errors far too small. | Two-way block bootstrap. 5-minute blocks cover all horizons up to 1 minute; the 5-minute markout spans blocks, so its interval is a lower bound on the uncertainty. |
| **Mid or micro-price.** When a trade empties a level the mid moves mechanically. | Mid is the base. Repeat with micro-price as the reference; the mechanical part shows up in the horizon 0 markout. |
| **One day**, a Fed day with a rally, during earnings season. | Said in the README and beside the results. The Fed cut is a case study of one event, with no test. |
| **Many comparisons.** | 11 fixed hypotheses with Holm. |
| **"Not trading" beats a losing strategy**, so any signal that trades less looks good. | Placebo H11 uses the same signal 30 s late: same amount of pulling, little information. P&L per share is shown too. |
| **One market.** NASDAQ is one of about 13 venues; its mid is not the national one. | NASDAQ-listed names only. Listed as a limit. |
| **Our orders do not move the market.** | Cannot be fixed with historical data. Size kept at 100 shares; stated. |

## Checks before trusting any number

1. A separate slow Python book agrees with the C++ one at every execution.
2. The three P&L routes match exactly on hand-worked, random and real runs.
3. The scrambled-future test passes, and fails when a leak is planted.
4. The same orders sent to hftbacktest's order-by-order queue model get the same fills, or the differences are explained.
5. Synthetic market with no informed traders shows adverse selection near zero; adding informed traders makes it appear.

## More days (written before any of them was read)

Added on 31 December 2026, after the first day was published. The first day is where the finding came from, so it cannot also confirm it.

- **Days:** every full trading day from 2019 to 2021 on NASDAQ's sample page: 2019-03-27, 07-30, 08-30, 10-18, 10-30, 12-30, 2020-01-30, 2021-07-13, 08-13. That is all nine, none left out. Not used: 2025-11-28 (the market closes at 13:00) and the 2026 files (13 to 18 GB each, too big for the free machine).
- **Nothing is re-tuned.** Same symbol rule (so each day picks its own 42 names), cuts, horizons, fill rules, rebate and 11 hypotheses. The score is refitted each morning and tested the same afternoon, as on the first day.
- **One number per day.** A hypothesis is judged on its nine daily estimates: their mean, a 95% t-interval with 8 degrees of freedom, and Holm over the 11. Stocks move together within a day, so days are the honest sample size. The first day is shown but not counted.
- **"Holds"** means the mean has the first day's sign and its Holm p is below 0.05. **"Does not hold"** means the interval includes zero or the sign flips. The number of days with the same sign is printed either way.
- **What I expect:** H1, H2 and H9 hold. The other eight were not proven on the first day, and I expect most to stay that way. The rebate stays at $0.0020 although fees changed over these years.
- **Checks:** the simple Python book is compared on every day. The first day is also rerun on the online machine and must give the published numbers.

## Changes after results were seen

Before any real result (found on synthetic data):

- P&L per 5-minute block is the actual change in `cash + position * mid` in that block. The first version gave each fill its own share of the inventory term up to 15:55; those shares are huge, cancel between buys and sells, and made the intervals meaningless. Totals are unchanged.
- The placebo stays out during its first 30 seconds, instead of quoting with no signal.

After the first real run (hypotheses, cuts and main numbers unchanged):

- The "just before the fill" score was using weights fitted on the earlier state, which made it look worse than acting early. It now has its own fit.
- Added for description only: robustness versions of the main table, basis-point version of the simulated total, how the maker was filled, score weights.
- Added a fourth fill rule, `postonly`: like `queue`, but an opposite order arriving at our price does not trade with us. 35% of base-case shares came from that one assumption. The hypotheses still use the original three rules.
- H4 and H6 were stated for all names together in cents, which lets wide-spread names dominate the noise. Left as planned, not re-tested on a better scale.

After the nine new days (31 December 2026; code, cuts and rule unchanged):

- H1, H2, H5, H6, H7, H8, H9 and H10 hold. H4 and H11 do not. H3 flipped sign: wide names lost after one second on all nine days. My forecast (only H1, H2 and H9) was too cautious.
- Sections 5 to 9 of `results/days/summary.md` were added afterwards to describe the new days the way the first day was described. They test nothing.
- The README now leads with the ten days. The first day's tables stay in `results/full/`.
