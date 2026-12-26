from concurrent.futures import ThreadPoolExecutor
from difflib import unified_diff
from pathlib import Path
import shlex
import sys

sys.path.insert(0, str(Path.cwd() / "tests"))
from regression import load_test_cases, run_guarded

ADDRESS_ORDERED = {"comb_loop_union_fail", "comb_loop_vector_fail", "comb_loop_alias_instance_fail"}


def run(binary, name):
    folder = Path("tests", name).resolve()
    sources = sorted((folder / "rtl").glob("*.v")) + sorted((folder / "rtl").glob("*.sv"))
    domains = folder / "rtl" / (name + ".domains.yaml")
    args = folder / "custom-sim.args"
    command = [str(binary), "--top", name]
    if domains.exists():
        command += ["--domains", str(domains)]
    if args.exists():
        command += shlex.split(args.read_text())
    result = run_guarded(command + [str(source) for source in sources], cwd=folder)
    return result.returncode, result.stdout + result.stderr


def compare(case):
    name = case["name"]
    ref, work = (run(binary, name) for binary in binaries)
    expected = all(part in work[1] for part in case["expected_error"].split(" && "))
    if ref[0] == work[0] and work[0] > 0 and expected:
        if ref[1] == work[1]:
            return "identical"
        if name in ADDRESS_ORDERED and sorted(ref[1].splitlines()) == sorted(work[1].splitlines()):
            print(f"{name}: identical lines after sorting address-ordered output")
            return "sorted"
    change = "".join(unified_diff(ref[1].splitlines(keepends=True), work[1].splitlines(keepends=True),
                                  "reference", "work"))
    print(f"{name}: reference exit {ref[0]}, work exit {work[0]}\n{change}", flush=True)
    return "different"


binaries = [Path(arg).resolve() for arg in sys.argv[1:3]]
old_cases = {line.split()[0] for line in Path(sys.argv[3]).read_text().splitlines()
             if line.strip() and not line.lstrip().startswith("#")}
cases = [case for case in load_test_cases()
         if case["kind"] == "expected_failure" and case["name"] in old_cases]
if not cases or len(binaries) != 2:
    raise SystemExit("Need two binaries and at least one FAIL case")
with ThreadPoolExecutor(max_workers=8) as pool:
    results = list(pool.map(compare, cases))
print(f"{len(results)} FAIL outputs: {results.count('identical')} identical, "
      f"{results.count('sorted')} sorted, {results.count('different')} different")
raise SystemExit("different" in results)
