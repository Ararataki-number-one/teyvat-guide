#!/usr/bin/env python3
"""Check reviewer.html CSP seals. Pass --write only after auditing an intentional edit."""
import argparse
import base64
import hashlib
from pathlib import Path
import re

FILE = Path(__file__).resolve().parents[1] / "learner" / "groute_learner" / "reviewer.html"


def sealed(html: str) -> str:
    for tag, expected in (("script", 2), ("style", 1)):
        blocks = re.findall(fr"<{tag}(?: [^>]*)?>(.*?)</{tag}>", html, re.S)
        if len(blocks) != expected:
            raise ValueError(f"Expected {expected} {tag} blocks; audit added dependencies first")
        hashes = [base64.b64encode(hashlib.sha256(b.encode("utf-8")).digest()).decode("ascii") for b in blocks]
        replacement = f"{tag}-src " + " ".join(f"'sha256-{h}'" for h in hashes)
        html, n = re.subn(fr"(?<=; ){tag}-src [^;]+;", replacement + ";", html, count=1)
        if not n:
            raise ValueError(f"Missing {tag}-src directive")
    return html


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--write", action="store_true")
    args = p.parse_args()
    template = FILE.read_text(encoding="utf-8")
    new = sealed(template)
    if args.write:
        FILE.write_text(new, encoding="utf-8", newline="\n")
    elif new != template:
        raise SystemExit("Reviewer CSP hash mismatch; audit the change before running --write")
    print("PASS: two inline scripts and one style block sealed with SHA-256")
