"""A second, deliberately simple reading of a tape in plain Python: the file format, the
book (dictionaries) and the real executions, sharing no code with the C++ engine."""
import struct
from collections import defaultdict


def messages(path, stop=None):
    data = open(path, "rb").read()
    i = n = 0
    while i + 2 <= len(data) and (stop is None or n < stop):
        k = int.from_bytes(data[i:i + 2], "big")
        yield data[i + 2:i + 2 + k]
        i += 2 + k
        n += 1


def executions(path, end=57600 * 10**9, stop=None):
    """Yields (msg, ts, side, price, shares, behind, ahead_on_arrival, bid, bid_size, ask, ask_size) for displayed fills.

    bid..ask_size are the book just before the first execution with that timestamp and side."""
    orders, queue = {}, {"B": defaultdict(dict), "S": defaultdict(dict)}   # price -> {ref: shares}, insertion order = priority
    parent = None

    def best():
        b, a = max(queue["B"], default=0), min(queue["S"], default=0)
        return b, sum(queue["B"][b].values()) if b else 0, a, sum(queue["S"][a].values()) if a else 0

    def drop(ref, shares=None):
        side, px, _ = orders[ref]
        q = queue[side][px]
        q[ref] -= q[ref] if shares is None else shares
        if q[ref] <= 0:
            del q[ref], orders[ref]
            if not q:
                del queue[side][px]

    def add(ref, side, shares, px):
        orders[ref] = (side, px, sum(queue[side][px].values()))
        queue[side][px][ref] = shares

    for n, m in enumerate(messages(path, stop)):
        t = chr(m[0])
        ts = int.from_bytes(m[5:11], "big")
        if ts >= end:
            break
        if t in "AF":
            ref, side, shares = struct.unpack(">QcI", m[11:24])
            add(ref, side.decode(), shares, struct.unpack(">I", m[32:36])[0])
        elif t == "P":                       # hidden trade: may start a new incoming order
            px = struct.unpack(">I", m[32:36])[0]
            b = parent[1] if parent and parent[0][0] == ts else best()
            mid2 = b[0] + b[2]
            side = "B" if 2 * px < mid2 else "S" if 2 * px > mid2 else "?"
            if parent is None or parent[0] != (ts, side):
                parent = ((ts, side), best())
        elif t in "EC":
            ref, shares = struct.unpack(">QI", m[11:23])
            if ref not in orders:
                continue
            side, px, ahead = orders[ref]
            if t == "E" or m[31:32] == b"Y":
                if parent is None or parent[0] != (ts, side):
                    parent = ((ts, side), best())
                price = px if t == "E" else struct.unpack(">I", m[32:36])[0]
                q = queue[side][px]
                yield (n, ts, 1 if side == "B" else -1, price, shares, sum(q.values()) - q[ref], ahead, *parent[1])
            drop(ref, shares)
        elif t == "X":
            ref, shares = struct.unpack(">QI", m[11:23])
            if ref in orders:
                drop(ref, shares)
        elif t == "D":
            ref = struct.unpack(">Q", m[11:19])[0]
            if ref in orders:
                drop(ref)
        elif t == "U":
            old, new, shares, px = struct.unpack(">QQII", m[11:35])
            if old in orders:
                side = orders[old][0]
                drop(old)
                add(new, side, shares, px)


def compare(tape, records, stop=None):
    """Compares with the engine's Exec records. Returns (rows compared, list of mismatches)."""
    rec = {int(r["msg"]): r for r in records if not r["hidden"]}
    seen, bad = 0, []
    for x in executions(tape, stop=stop):
        r = rec.get(x[0])
        if r is None:
            if x[1] >= 34500 * 10**9:
                bad.append(("missing", x))
            continue
        seen += 1
        got = tuple(int(r[k]) for k in ("msg", "ts", "side", "price", "shares", "behind", "ahead_arrival", "bid", "bid_size", "ask", "ask_size"))
        if got != x:
            bad.append((got, x))
    return seen, bad
