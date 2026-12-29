"""Read-only level40 review. Benchmark completion alone never establishes player control."""
import argparse
import csv
from decimal import Decimal
from pathlib import Path
import re

import image_quality
import pass_gate as evidence
from pass_gate import gate, regular, require


BUILD = gate.ROOT / "parity-host-01"
REFERENCE = gate.ROOT / "ce-control-0kost12q"
CONTROL_PINS = [
    "5A75DAA8DF008661093D9E3C296603DEE74CA05F4D89D645703F0F492CBC863E",
    "09D76A98F8FA805DAD3800C0B8EE4AB9CB7944E868D563396A3BECC93CBA697A",
    "C1D5397A4FAA0184DFCEBE614C5731E41184B543755D08D23A4ED4C0C4EBDFC5",
]
INPUTS = {
    **gate.INPUTS,
    evidence.images.HOST: (BUILD / "r1_native_ce_game.exe", "897948236848D9B8A3ED2AB69E59B81E0B427A25866AEBD4F4DDE5BA3A3C6BBB"),
    "game.map": (BUILD / "game.map", "FB1F3149B2C019FCC6C7F4E260A683CB2A56E18A343C2E5B277DC00B67902EC9"),
}


def preflight(stage=None):
    evidence.images.check_helpers()
    for name, (source, pin) in INPUTS.items():
        path = stage / name if stage else source
        # The worktree's game directory is the title checkout's existing junction.
        expected = Path(r"D:\Games\ResistancePort\game\game.elf") if not stage and name == r"game\game.elf" else path
        require(regular(path) and path.resolve() == expected and gate.digest(path).upper() == pin,
                f"Unverified parity input: {name}")
    flags = (BUILD / "CMakeCache.txt").read_text().splitlines()
    for key in ("IMMEDIATE", "D24_ROUND", "PASS_TRACE", "CONTROL_IMAGES", "CONSTANT_BARRIER"):
        value = "ON" if key in ("IMMEDIATE", "D24_ROUND") else "OFF"
        require(f"R1_CE_{key}:BOOL={value}" in flags, f"Unexpected {key}")
    require((gate.VFS / r"PS3_GAME\USRDIR\packed\levels\level40").is_dir(), "Missing level40")
    gate.verify_saves(gate.ORIGINAL)


def progression(log, summary, frames):
    require(re.search(r'(?m)^\[ppu\] argv\[2\] @0x\w+ = "-checkpoint"\n'
                      r'\[ppu\] argv\[3\] @0x\w+ = "2"$', log), "Wrong checkpoint")
    start = "[rfx] benchmark: measuring for 6 s"
    end = "[rfx] benchmark (scripted):"
    level = "[rfx] level: level40"
    require(log.count(start) == log.count(end) == 1 and log.find(start) < log.find(end)
            and 0 <= log.find(level) < log.find(end) and "still running, measuring anyway" not in log,
            "Missing level or completed measurement")
    require(re.search(r"(?m)^mode +scripted$", summary) and
            re.search(r"(?m)^level +Playing \(level40\).*?$", summary), "Wrong benchmark")
    seconds = re.search(r"(?m)^seconds +(\d+\.\d+)$", summary)
    count = re.search(r"(?m)^frames +(\d+)$", summary)
    require(seconds and Decimal(seconds[1]) >= 6 and count, "Incomplete benchmark")
    rows = csv.reader(frames.splitlines())
    require(next(rows, None) == ["frame", "t_ms", "frame_ms"], "Invalid timeline header")
    previous = Decimal(0)
    total = 0
    for row in rows:
        require(len(row) == 3 and row[0] == str(total) and
                all(re.fullmatch(r"\d+\.\d{3}", v) for v in row[1:]), "Malformed frame sequence")
        at, delta = map(Decimal, row[1:])
        require(at > previous and delta > 0 and abs(at - previous - delta) <= Decimal("0.002"),
                "Discontinuous frame time")
        previous = at
        total += 1
    require(total == int(count[1]) and total > 1 and previous >= 6000, "Short frame sequence")
    return total


def verify_bench(stage):
    logs = stage / "logs"
    for folder in ("backup", "saves"):
        gate.verify_saves(stage / folder)
    log = (logs / "run.log").read_text(errors="replace")
    bench = logs / "bench"
    reports = list(bench.glob("RFOM_bench_*.txt"))
    require(len(reports) == 1, "Missing or ambiguous report")
    report = reports[0]
    frames = report.with_suffix(".csv")
    require(regular(report) and regular(frames) and report.resolve() == report and frames.resolve() == frames,
            "Redirected benchmark")
    summary = report.read_text()
    require(f" -> logs\\bench\\{report.name}\n" in log and
            summary.rstrip().endswith(f"logs\\bench\\{frames.name}"), "Mismatched benchmark files")
    return progression(log, summary, frames.read_text())


def immediate_chain(lines):
    groups = []
    for i, line in enumerate(lines):
        if not line.startswith("immediate "):
            continue
        require(line == "immediate 6276 4 4" and i + 3 < len(lines), "Unexpected position completion")
        guest, program, outcome = (s.split() for s in lines[i+1:i+4])
        require(guest == ["guest", "0", str(0x3a0000), "1"] and program[0] == "program"
                and program[3] == "1" and outcome[0] == "issued", "Unissued or unrelated quad")
        groups.append((int(program[1]), int(program[2])))
    require(len(groups) == 69 and groups[0] == (0x1643041, 0x740000)
            and all(fp == 0x1640001 for fp, _ in groups[1:]), "Reference chain mismatch")


def reference():
    logs = REFERENCE / "logs"
    evidence.verify_stage(REFERENCE)
    require(gate.digest(logs / "run.log").upper() ==
            "4EB57DF25ADDEA90AEC5C49911003EA24EB9CD638224FABCC0394A421574EFA8", "Changed reference log")
    immediate_chain((logs / "r1-pass.txt").read_text().splitlines())
    controls = [logs / f"control-{n}.ppm" for n in (1, 2, 3)]
    require([gate.digest(p).upper() for p in controls] == CONTROL_PINS and
            all(image_quality.classify(p.read_bytes())["verdict"] == "review" for p in controls),
            "Changed or dark control images")
    print(f"Host 04 only: {verify_bench(REFERENCE)} frame records, 3 control proxies, 69 DATA2F quads.")


def parity(stage):
    require(stage.parent == gate.ROOT and stage.resolve() == stage and stage != REFERENCE,
            "Expected an isolated parity stage")
    preflight(stage)
    logs = stage / "logs"
    require(logs.resolve() == logs and regular(logs / "run.log") and not any(logs.glob("control*"))
            and not any(logs.glob("r1-pass*")), "Unexpected probe evidence")
    gate.verify_capture(stage)
    print(f"Parity host: {verify_bench(stage)} frame records. Player control and visual parity NOT established.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--reference", action="store_true")
    mode.add_argument("--verify-stage", type=Path)
    args = parser.parse_args()
    if args.reference:
        reference()
    elif args.verify_stage:
        parity(args.verify_stage)
    else:
        preflight()
        print("Parity preflight passed. No launch.")
