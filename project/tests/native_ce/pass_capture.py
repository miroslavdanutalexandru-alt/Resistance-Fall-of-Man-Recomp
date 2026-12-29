"""Private pass-host-04 adapter. Default invocation only verifies inputs."""
import argparse
import hashlib
import importlib.util
from pathlib import Path


HERE = Path(__file__).resolve().parent
PINS = {
    "pass_gate.py": "B96ABD7DCF6A5A39F2DA77A2EA0A0CCEEE0433439311919EF1A0C36C51C49867",
    "control_capture.py": "179AC0F1938282B8DADD1AEC643F8D420CBE9AD14F479EDE2E7F1AEABBAAEC2C",
    "capture.py": "991FC03DCBF2BF5100B456AE2E2D876C3A348863E1014AB1213A0DFD25BF2757",
    "desktop.py": "34EA3E962AE346C3FD444DB9F680D4FABC0D0944CE59E13FB795404C4445F2F8",
}


def check_sources():
    for name, expected in PINS.items():
        path = HERE / name
        if path.resolve() != path or hashlib.sha256(path.read_bytes()).hexdigest().upper() != expected:
            raise RuntimeError(f"Changed pass dependency: {name}")


check_sources()
import pass_gate as evidence


def adapter():
    check_sources()
    if Path(evidence.__file__).resolve() != HERE / "pass_gate.py":
        raise RuntimeError("Unexpected pass gate")
    # Give the pinned runner private bindings. Leave both original gates untouched.
    spec = importlib.util.spec_from_file_location("_r1_pass_control", HERE / "control_capture.py")
    runner = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(runner)
    if runner.gate is not evidence.gate:
        raise RuntimeError("Unexpected containment module")
    runner.INPUTS = evidence.INPUTS.copy()
    original_preflight = runner.preflight

    def preflight(stage=None):
        check_sources()
        original_preflight(stage)
        evidence.preflight(stage)

    runner.preflight = preflight
    # verify_stage itself calls the original image and cache validators before checking the pair.
    runner.verify_images = evidence.verify_stage
    return runner


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--capture-pass", nargs=4, metavar=("HOST", "MAP", "ELF", "HARNESS"))
    args = parser.parse_args(argv)
    runner = adapter()
    if args.capture_pass is None:
        runner.preflight()
        print("Pass adapter preflight passed. No launch.")
    else:
        runner.capture_images(args.capture_pass)


if __name__ == "__main__":
    main()
