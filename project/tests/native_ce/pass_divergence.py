"""Export the two archived R1 guest draw streams to ce_divergence JSONL, not matched frames."""
import argparse
import hashlib
import json
from pathlib import Path

import pass_gate
from parity_gate import REFERENCE


def events(lines):
    header = dict(field.split("=") for field in lines[0].split())
    common = dict(backend="ce-vulkan", checkpoint="r1:level40:2", matched=False,
                  frame=-1, source_frame=int(header["frame"]))
    yield dict(common, kind="frame", draw=-1)
    ordinal = 0
    for index, line in enumerate(lines):
        if not line.startswith("guest "):
            continue
        location, offset, target = map(int, line.split()[1:])
        fp, tex, enabled = map(int, lines[index+1].split()[1:])
        outcome = lines[index+2].split()[0]
        event = dict(common, kind="draw", draw=ordinal, location=location, offset=offset,
                     target=target, fp=fp, texture0=tex, enabled=enabled, outcome=outcome)
        if lines[index-1].startswith("immediate "):
            event["method"], event["snapshots"], event["vertices"] = map(int, lines[index-1].split()[1:])
        yield event
        ordinal += 1
    yield dict(common, kind="end", draw=-1, attempts=ordinal, issued=int(header["draws"]))


def export(stage, output):
    logs = stage / "logs"
    log = (logs / "run.log").read_bytes()
    trace = (logs / "r1-pass.txt").read_bytes()
    pass_gate.verify_pair(logs, log, require_guest=True)
    pass_gate.require(b"trace=" + hashlib.sha256(trace).hexdigest().encode() + b" " in log,
                      "Changed trace")
    rows = list(events(trace.decode("ascii").splitlines()))
    with output.open("x", encoding="utf-8") as stream:
        for row in rows:
            print(json.dumps(row, separators=(",", ":")), file=stream)
    scene = [row for row in rows if row.get("fp") == 0x1643041 and row["offset"] == 0x3a0000
             and row["texture0"] == 0x740000]
    print(rows[-1], "scene:", scene[:1])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir()
    for stage in (pass_gate.ARCHIVE_03, REFERENCE):
        export(stage, args.output / (stage.name + ".jsonl"))
