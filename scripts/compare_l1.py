#!/usr/bin/env python3
"""Repeat a release L1 comparison without choosing a favorable run.

Supply executables built with matching compiler, options and bench fixture.
Use dedicated idle logical CPUs. Runs are serial; the A/B order alternates.
The original bench reports nearest-rank percentiles, parsed without recomputing
or confusing per-run ranges with percentiles pooled over frames.
"""
import argparse
from datetime import datetime, timezone
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys


def run(exe, frames, cpu):
    def use_cpu():
        os.sched_setaffinity(0, {cpu})

    result = subprocess.run([str(exe), str(frames)], stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, timeout=180,
                            preexec_fn=use_cpu, check=False)
    def props(line):
        return {k: float(v) for k, v in re.findall(r"([a-z0-9_]+)=([-+]?[0-9]+(?:\.[0-9]+)?)", line)}
    metrics = {}
    for line in result.stdout.splitlines():
        if line.startswith("synthetic map="):
            metrics["header"] = line
            metrics["loss"] = props(line)
        if line.startswith(("local_processing_ms ", "global_processing_ms ", "local_position_error_px ")):
            metrics[line.split()[0]] = props(line)
    local = metrics.get("local_processing_ms", {})
    if not {"p50","p95","p99","max","n"} <= local.keys() or local["n"] != frames:
        raise RuntimeError(f"Invalid benchmark output for {exe}:\n{result.stdout}")
    if not all(math.isfinite(v) for v in local.values()):
        raise RuntimeError("Nonfinite benchmark output")
    return dict(cpu=cpu, returncode=result.returncode, metrics=metrics, stdout=result.stdout)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--r0", type=Path, required=True, help="R0 gtrack-bench executable")
    p.add_argument("--r1", type=Path, required=True, help="R1 gtrack-bench executable")
    p.add_argument("--cpu", type=int, nargs="+", required=True, help="one pair of trials for each listed CPU in each iteration")
    p.add_argument("--repeat", type=int, default=3)
    p.add_argument("--frames", type=int, default=500)
    p.add_argument("--json", type=Path, required=True)
    args = p.parse_args()
    if not hasattr(os, "sched_getaffinity"):
        p.error("requires Linux sched_getaffinity")
    if not 1 <= args.repeat <= 10 or not 20 <= args.frames <= 5000:
        p.error("repeat must be 1..10 and frames 20..5000")
    if not set(args.cpu) <= os.sched_getaffinity(0):
        p.error("every CPU must be in the process's allowed affinity set")
    variants = {"R0": args.r0.resolve(strict=True), "R1": args.r1.resolve(strict=True)}
    results = {name: [] for name in variants}
    notes = []
    started = datetime.now(timezone.utc).isoformat()
    for i in range(args.repeat):
        for j, cpu in enumerate(args.cpu):
            order = list(variants)
            if (i+j) & 1:
                order.reverse()
            notes.append({"iteration": i, "cpu": cpu, "order": order})
            for name in order:
                outcome = run(variants[name], args.frames, cpu)
                results[name].append(outcome)
                m = outcome["metrics"]["local_processing_ms"]
                print(f"{name} CPU={cpu} run={i+1} p50={m['p50']} p95={m['p95']} p99={m['p99']} rc={outcome['returncode']}", flush=True)
    summary = {}
    for name, values in results.items():
        series = [x["metrics"]["local_processing_ms"] for x in values]
        summary[name] = {key: {label: agg(x[key] for x in series) for label, agg in
                       (("min",min),("median",statistics.median),("max",max))}
                       for key in ("p50","p95","p99","max")}
        summary[name]["frames_total"] = sum(int(s["n"]) for s in series)
        summary[name]["p95_lt_1ms_runs"] = sum(s["p95"] < 1.0 for s in series)
        summary[name]["p99_lt_1p3ms_runs"] = sum(s["p99"] < 1.3 for s in series)
    doc = {"start_utc": started, "platform": {"system": os.uname().sysname, "machine": os.uname().machine, "release": os.uname().release}, "frames_per_run": args.frames,
           "order": notes, "summary": summary, "runs": results}
    args.json.write_text(json.dumps(doc, indent=2)+"\n", encoding="utf-8")
    print(json.dumps(summary, indent=2))
    return 1 if any(x["returncode"] for values in results.values() for x in values) else 0


if __name__ == "__main__":
    sys.exit(main())
