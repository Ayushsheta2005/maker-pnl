import subprocess, sys
from pathlib import Path
import pytest
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))


@pytest.fixture(scope="session")
def synth(tmp_path_factory):
    """A smaller synthetic day: tapes for six symbols with known price impact."""
    subprocess.run(["cmake", "-S", ROOT, "-B", ROOT / "build", "--log-level=ERROR"], check=True, capture_output=True)
    subprocess.run(["cmake", "--build", ROOT / "build", "-j4"], check=True, capture_output=True)
    d = tmp_path_factory.mktemp("synth")
    subprocess.run([ROOT / "build/itch_gen", d / "day.itch", "--seed", "11"], check=True)
    subprocess.run([ROOT / "build/extract", d / "day.itch", d, "--per-group", "2"], check=True)
    return d


HEAD = "name,rule,latency_ns,from_s,to_s,max_position,size,model,signal_delay_ns,log\n"


def run_engine(tape, prefix, instances, *extra):
    inst = Path(str(prefix) + ".inst.csv")
    inst.write_text(HEAD + "\n".join(instances) + "\n")
    subprocess.run([ROOT / "build/maker_run", tape, prefix, "--instances", inst, *map(str, extra)], check=True)
