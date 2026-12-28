# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Extract a plan from a trusted result journal, without starting a test."""

import argparse
import json
import time
from pathlib import Path


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("file", type=Path)
    p.add_argument(
        "--minutes", type=int, default=90, help="safety deadline relative to now"
    )
    p.add_argument("--limit", type=int, help="first N cases only")
    p.add_argument(
        "--seconds", type=int, help="override each fill measurement duration (1…30)"
    )
    a = p.parse_args()
    with a.file.open(encoding="utf-8") as f:
        header = json.loads(next(f))
    if header.get("event") != "begin" or not 1 <= a.minutes <= 720:
        p.error("expected a begin record and a deadline of 1…720 minutes")
    cfg = header["config"]
    cfg["deadline"] = int(time.time()) + 60 * a.minutes
    if a.limit is not None:
        if a.limit < 1:
            p.error("limit must be positive")
        cfg["cases"] = cfg["cases"][: a.limit]
    if a.seconds is not None:
        if not 1 <= a.seconds <= 30 or any(
            len(c) < 7
            or c[0] not in ("window", "rgba8", "rgb565", "rgb5a1", "rgba4", "single")
            for c in cfg["cases"]
        ):
            p.error("seconds only applies to fill plans")
        for c in cfg["cases"]:
            c[5] = a.seconds * 1000
    if header["exe"].startswith("e2d73b497af19a7c"):
        cfg["binary"] = "fill"
    print(json.dumps(cfg, separators=(",", ":")))


if __name__ == "__main__":
    main()
