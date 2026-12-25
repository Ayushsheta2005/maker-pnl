"""Breaks the engine in 11 ways, one at a time, and checks that test_engine notices each.

    python3 tests/mutants.py
"""
import concurrent.futures as cf, pathlib, shutil, subprocess, sys, tempfile

P = pathlib.Path(__file__).resolve().parent.parent
S = pathlib.Path(tempfile.mkdtemp())
M = [
    ("late action beats same-time event","s.flight[k].front().arrival < ts","s.flight[k].front().arrival <= ts"),
    ("cancel behind us moves us up","q.price == price && seq < q.seq)","q.price == price)"),
    ("lock fill dropped","fill(s, o, shares, kLockFill","if (false) fill(s, o, shares, kLockFill"),
    ("decision state too late","const std::uint64_t cut = now_ > s.cfg.latency ? now_ - s.cfg.latency : 0;","const std::uint64_t cut = now_;"),
    ("mid after the trade starts","parent_bbo_ = bbo();\n","parent_bbo_ = valid_ = bbo(); parent_bbo_.bid -= 100;\n"),
    ("no batches","if (ts <= now_) return;","if (ts < now_) return;"),
    ("post-only ignored","++s.rejected;  // post-only: it would have taken liquidity\n                    continue;","++s.rejected;"),
    ("hidden jumps the queue","if (hidden) hit = q.ahead == 0;","if (hidden) hit = true;"),
    ("join at the front","static_cast<std::uint32_t>(there), there,","static_cast<std::uint32_t>(there), 0,"),
    ("behind counts own rest","static_cast<std::uint32_t>(level - o->shares)","static_cast<std::uint32_t>(level)"),
    ("markout one step late","v[c].ts + kHorizonNs[h] < ts;","v[c].ts + kHorizonNs[h] + 1000000000 < ts;"),
]
src = (P/'include/maker/Engine.hpp').read_text()


def go(i):
    n, a, b = M[i]; assert src.count(a)==1,(n,src.count(a))
    d=S/str(i); shutil.rmtree(d,ignore_errors=True); shutil.copytree(P/'include',d/'include'); shutil.copytree(P/'tests',d/'tests')
    (d/'include/maker/Engine.hpp').write_text(src.replace(a,b))
    c=subprocess.run(['clang++','-std=c++20','-O1','-I'+str(d/'include'),str(d/'tests/test_engine.cpp'),'-o',str(d/'t')],capture_output=True,text=True)
    if c.returncode: return n,'BUILD',c.stderr[:300]
    r=subprocess.run([d/'t'],capture_output=True,text=True,timeout=100)
    return n,'caught' if r.returncode else 'SURVIVED',r.stdout.split('\n')[0][-90:]
with cf.ThreadPoolExecutor(3) as p:
    rows = list(p.map(go, range(len(M))))
for r in rows:
    print(f"{r[1]:9} {r[0]}")
shutil.rmtree(S)
sys.exit(any(r[1] != "caught" for r in rows))
