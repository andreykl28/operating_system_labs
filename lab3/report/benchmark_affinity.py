import csv
import os
import random
import statistics
import subprocess
from pathlib import Path


def cpu_groups():
    allowed = os.sched_getaffinity(0)
    groups = set()
    for cpu in allowed:
        topology = Path(f"/sys/devices/system/cpu/cpu{cpu}/topology")
        siblings = (topology / "thread_siblings_list").read_text().strip()
        group = set()
        for field in siblings.split(","):
            first, _, last = field.partition("-")
            group.update(range(int(first), int(last or first) + 1))
        groups.add(tuple(sorted(group & allowed)))
    groups = sorted(groups)
    if len(groups) != 8 or any(len(group) != 2 for group in groups):
        raise SystemExit("This comparison requires 8 visible physical cores with 2 CPUs each")
    return sorted(allowed), groups


def run(binary, threads, mask):
    output = subprocess.check_output(
        ["taskset", "-c", mask, str(binary), "--threads", str(threads),
         "--seed", "42", "100", "1", "0", "0", "1000000"],
        text=True,
    )
    result = dict(line.split("=", 1) for line in output.splitlines())
    counts = tuple(int(result[field]) for field in ("wins1", "wins2", "draws"))
    return float(result["seconds"]), counts


def main():
    report = Path(__file__).resolve().parent
    binary = report.parent / "dice"
    allowed, groups = cpu_groups()
    one_per_core = [group[0] for group in groups]
    profiles = [
        ("one_core", 1, one_per_core[:1]),
        ("four_cores", 4, one_per_core[:4]),
        ("eight_unrestricted", 8, allowed),
        ("eight_cores", 8, one_per_core),
        ("eight_smt_four_cores", 8, sorted(cpu for group in groups[:4] for cpu in group)),
        ("sixteen_unrestricted", 16, allowed),
    ]
    samples = {name: [] for name, _, _ in profiles}
    cases = [(name, threads, ",".join(map(str, cpus))) for name, threads, cpus in profiles]
    _, expected = run(binary, *cases[0][1:])
    if sum(expected) != 1000000:
        raise SystemExit("Unexpected total number of outcomes")
    for _, threads, mask in cases[1:]:
        _, counts = run(binary, threads, mask)
        if counts != expected:
            raise SystemExit("Outcome counts differ at warm-up")

    rng = random.Random(42)
    rows = []
    for repeat in range(1, 8):
        order = cases.copy()
        rng.shuffle(order)
        for name, threads, mask in order:
            seconds, counts = run(binary, threads, mask)
            if counts != expected:
                raise SystemExit(f"Outcome counts differ for {name}, run {repeat}")
            samples[name].append(seconds)
            rows.append((name, threads, mask, repeat, seconds, *counts))

    baseline = statistics.median(samples["one_core"])
    with (report / "affinity_measurements.csv").open("w", newline="") as output:
        writer = csv.writer(output, lineterminator="\n")
        writer.writerow(("profile", "threads", "cpus", "repeat", "seconds",
                         "wins1", "wins2", "draws"))
        writer.writerows(rows)
    with (report / "affinity_summary.csv").open("w", newline="") as output:
        writer = csv.writer(output, lineterminator="\n")
        writer.writerow(("profile", "threads", "cpus", "median", "minimum",
                         "maximum", "speedup", "efficiency"))
        for name, threads, mask in cases:
            times = samples[name]
            median = statistics.median(times)
            speedup = baseline / median
            writer.writerow((name, threads, mask, median, min(times), max(times),
                             speedup, speedup / threads))
            print(f"{name}: {median:.6f} s, S={speedup:.3f}")


if __name__ == "__main__":
    main()
