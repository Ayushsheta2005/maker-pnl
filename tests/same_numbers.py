"""usage: same_numbers.py A.json B.json   Fails unless both files hold the same numbers (to 1 part in a million)."""
import json, math, sys


def differences(a, b, path=""):
    if isinstance(a, dict) and isinstance(b, dict) and a.keys() == b.keys():
        return [d for k in a for d in differences(a[k], b[k], f"{path}/{k}")]
    if isinstance(a, list) and isinstance(b, list) and len(a) == len(b):
        return [d for k, (x, y) in enumerate(zip(a, b)) for d in differences(x, y, f"{path}/{k}")]
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        same = math.isclose(a, b, rel_tol=1e-6, abs_tol=1e-9) or (math.isnan(a) and math.isnan(b))
        return [] if same else [f"{path}: {a} and {b}"]
    return [] if a == b else [f"{path}: {str(a)[:60]} and {str(b)[:60]}"]


if __name__ == "__main__":
    d = differences(*(json.load(open(p)) for p in sys.argv[1:3]))
    print(*d[:40], f"{len(d)} differences", sep="\n")
    sys.exit(bool(d))
