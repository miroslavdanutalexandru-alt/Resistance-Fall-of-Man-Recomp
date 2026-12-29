"""Offline paired-pass preflight. No capture CLI or approved paired build."""
import hashlib
import importlib.util
from pathlib import Path
import re
import stat


HERE = Path(__file__).resolve().parent
REVIEWED_BUILD = None
HELPERS = {
    "pass_capture.py": "C89FDD073175BFD303E3AD25265A5971A083857D03A2A215A62C09C9057192B0",
    "adjacent_pass.py": "1667CA02E2C868A42575A74118DD98FBC587D3D1F60E6D518A6FA6B0485EFCE5",
    "adjacent_producer.py": "6ED9FB6231B2C1B0CE9512CCB526A3E4769933092706FF48C311E7E1EADECA14",
}
BUNDLES = ("first", "second")
FILES = {"r1-pass.txt", "r1-pass.rgba", "owners.bin"}


def check_helpers():
    for name, expected in HELPERS.items():
        path = HERE / name
        if path.resolve() != path or hashlib.sha256(path.read_bytes()).hexdigest().upper() != expected:
            raise RuntimeError(f"Changed paired dependency: {name}")


check_helpers()
import pass_capture
import adjacent_pass
from pass_gate import gate, images, regular, require


def directory(path):
    require(path.is_dir() and path.resolve() == path and
            not path.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT,
            f"Missing or redirected directory: {path}")


def layout(stage, *, completed):
    logs = stage / "logs"
    directory(logs)
    require(not any(logs.glob("r1-pass*")) and not any(logs.glob("owners*")),
            "Unexpected root pass evidence")
    if not completed:
        require(not any(p.name.lower() in BUNDLES for p in logs.iterdir()), "Stale paired bundle")
        for name in BUNDLES:
            (logs / name).mkdir()
        return
    for name in BUNDLES:
        bundle = logs / name
        directory(bundle)
        require({p.name for p in bundle.iterdir()} == FILES and
                all(regular(bundle / f) for f in FILES), "Invalid paired bundle")
    require(regular(logs / "run.log"), "Missing paired log")


def verify_stage(stage):
    logs = stage / "logs"
    layout(stage, completed=True)
    images.verify_images(stage)
    gate.verify_capture(stage)
    with (logs / "control-1.ppm").open("rb") as stream:
        require(stream.read(16) == b"P6\n1280 720\n255\n", "Unexpected control dimensions")
    markers = re.findall(rb"\[control\] (?:request 1 |saved 3 )|\[r1-(?:pass|life)\]",
                         (logs / "run.log").read_bytes())
    require(markers == [b"[control] request 1 ", b"[r1-life]", b"[r1-pass]",
                        b"[r1-life]", b"[r1-pass]", b"[control] saved 3 "],
            "Pass markers missing, reordered or outside control window")
    return adjacent_pass.verify_adjacent(logs, lifecycle=True)


def adapter():
    check_helpers()
    pass_capture.check_sources()
    for module in (pass_capture, pass_capture.evidence, adjacent_pass, images, gate, gate.desktop):
        require(Path(module.__file__).resolve() == HERE / (module.__name__ + ".py"),
                "Unexpected paired dependency")
    require(REVIEWED_BUILD is not None and set(REVIEWED_BUILD) == {images.HOST, "game.map"},
            "No reviewed paired host/map; capture disabled")
    inputs = {**gate.INPUTS, **REVIEWED_BUILD}
    spec = importlib.util.spec_from_file_location("_r1_adjacent_control", HERE / "control_capture.py")
    runner = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(runner)
    require(runner.gate is gate, "Unexpected containment module")
    runner.INPUTS = inputs.copy()
    original = runner.preflight

    def check_inputs(stage):
        check_helpers()
        pass_capture.check_sources()
        require(runner.INPUTS == inputs, "Changed paired bindings")
        for name, (source, digest) in inputs.items():
            path = stage / name if stage else source
            require(regular(path) and path.resolve() == path and gate.digest(path).upper() == digest,
                    f"Unverified paired input: {name}")

    def preflight(stage=None):
        check_inputs(stage)
        original(stage)
        if stage:
            layout(stage, completed=False)

    def completed(stage):
        check_inputs(stage)
        return verify_stage(stage)

    runner.preflight = preflight
    runner.verify_images = completed
    return runner


if __name__ == "__main__":
    adapter().preflight()
