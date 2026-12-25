"""Sends the simulator's own orders to hftbacktest's order-by-order (L3 FIFO) exchange
and compares which ones fill, and when.

    .venv/bin/python -m analysis.crosscheck OUTDIR SYMBOL [SYMBOL...]

Same tape, same order arrival and cancel times, so only the fill logic differs.
hftbacktest fills whole orders, so the first fill of each order is compared.
"""
import struct, sys
from pathlib import Path
import numpy as np
from hftbacktest import (ADD_ORDER_EVENT, BUY, BUY_EVENT, CANCEL_ORDER_EVENT, EXCH_EVENT, FILL_EVENT, FILLED, GTC, LIMIT, LOCAL_EVENT,
                         MODIFY_ORDER_EVENT, SELL_EVENT, BacktestAsset, HashMapMarketDepthBacktest)
from hftbacktest.types import event_dtype
from numba import njit
from .naive import messages

END = 57600 * 10**9


def convert(tape):
    rows, live = [], {}
    both = EXCH_EVENT | LOCAL_EVENT

    def put(ev, side, ts, px, qty, ref):
        rows.append((ev | both | (BUY_EVENT if side == b"B" else SELL_EVENT), ts, ts, px / 1e4, qty, ref, 0, 0.0))

    for m in messages(tape):
        t, ts = chr(m[0]), int.from_bytes(m[5:11], "big")
        if ts >= END:
            break
        if t in "AF":
            ref, side, sh = struct.unpack(">QcI", m[11:24])
            px = struct.unpack(">I", m[32:36])[0]
            live[ref] = [side, px, sh]
            put(ADD_ORDER_EVENT, side, ts, px, sh, ref)
        elif t in "ECXD":
            ref = struct.unpack(">Q", m[11:19])[0]
            if ref not in live:
                continue
            side, px, left = live[ref]
            sh = left if t == "D" else struct.unpack(">I", m[19:23])[0]
            if t == "E" or (t == "C" and m[31:32] == b"Y"):
                put(FILL_EVENT, side, ts, px, sh, ref)
            live[ref][2] = left - sh
            if left - sh > 0:
                put(MODIFY_ORDER_EVENT, side, ts, px, left - sh, ref)
            else:
                put(CANCEL_ORDER_EVENT, side, ts, px, 0, ref)
                del live[ref]
        elif t == "U":
            old, new, sh, px = struct.unpack(">QQII", m[11:35])
            if old not in live:
                continue
            side, opx, _ = live.pop(old)
            put(CANCEL_ORDER_EVENT, side, ts, opx, 0, old)
            live[new] = [side, px, sh]
            put(ADD_ORDER_EVENT, side, ts, px, sh, new)
    return np.array(rows, dtype=event_dtype)


@njit
def replay(hbt, when, kind, idx, side, price, n):
    filled = np.zeros(n, np.int64)          # 0 = never
    hbt.elapse(1)                           # the clock starts at the first event
    for j in range(len(when)):
        gap = when[j] - hbt.current_timestamp
        if gap > 0 and hbt.elapse(gap) != 0:
            break
        i = idx[j]
        oid = i + 1
        if kind[j] == 1:
            if side[i] == 1:
                hbt.submit_buy_order(0, oid, price[i], 1.0, GTC, LIMIT, False)
            else:
                hbt.submit_sell_order(0, oid, price[i], 1.0, GTC, LIMIT, False)
        else:
            o = hbt.orders(0).get(oid)
            if o is not None:
                if o.status == FILLED:
                    filled[i] = o.exch_timestamp
                else:
                    hbt.cancel(0, oid, False)
    return filled


def check(out, sym):
    data = convert(Path(out) / "tapes" / f"{sym}.itch")
    o = np.genfromtxt(Path(out) / "runs" / f"{sym}.orders.csv", delimiter=",", names=True, dtype=np.int64)
    n = len(o)
    # An order that filled completely ends at its fill; look 1 ns later so the fill is visible.
    ended = np.where(o["filled"] == o["size"], o["ended"] + 1, o["ended"])
    when = np.concatenate([o["arrived"], ended])
    kind = np.concatenate([np.ones(n, np.int64), np.zeros(n, np.int64)])
    idx = np.concatenate([np.arange(n), np.arange(n)])
    k = np.lexsort((kind, when))
    asset = (BacktestAsset().data(data).linear_asset(1.0).constant_order_latency(0, 0).l3_fifo_queue_model()
             .no_partial_fill_exchange().trading_value_fee_model(0, 0).tick_size(0.01).lot_size(1.0))
    hbt = HashMapMarketDepthBacktest([asset])
    theirs = replay(hbt, when[k], kind[k], idx[k], o["side"], o["price"] / 1e4, n)
    hbt.close()
    ours = o["first_fill"]
    both, us, them = (ours > 0) & (theirs > 0), (ours > 0) & (theirs == 0), (ours == 0) & (theirs > 0)
    same = both & (ours == theirs)
    from .data import FILL, summary
    base = next(int(r["inst"]) for r in summary(out, sym) if r["name"] == "queue_100000")
    f = np.fromfile(Path(out) / "runs" / f"{sym}.fill.bin", dtype=FILL)
    f = f[f["inst"] == base]
    why = {(int(t), int(s)): int(r) for t, s, r in zip(f["ts"][::-1], f["side"][::-1], f["reason"][::-1])}
    reason = np.array([why.get((int(t), int(s)), -1) for t, s in zip(ours, o["side"])])
    names = ["traded_behind_us", "traded_through_us", "opposite_order_at_our_price", "hidden_trade"]
    split = lambda m: {k: int((m & (reason == i)).sum()) for i, k in enumerate(names)}
    return dict(symbol=sym, orders=n, ours=int((ours > 0).sum()), theirs=int((theirs > 0).sum()), both=int(both.sum()), same_ns=int(same.sum()),
                only_theirs=int(them.sum()), only_ours=split(us), different_time=split(both & ~same))


if __name__ == "__main__":
    rows = []
    for s in sys.argv[2:]:
        rows.append(check(sys.argv[1], s))
        print(rows[-1], flush=True)
    import json
    dest = Path(__file__).resolve().parent.parent / "results" / Path(sys.argv[1]).name / "hftbacktest.json"
    if dest.parent.exists():
        json.dump(rows, open(dest, "w"), indent=1)
