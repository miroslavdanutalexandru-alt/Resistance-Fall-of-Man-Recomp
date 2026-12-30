"""Pull hot relift functions into a test TU twice: as lifted and after the
self-loop pass (tools/spu_selfloop_ce.py). Other lifted functions they name
become stubs that end the run.
Usage: extract.py <relift root> <out.inc> <image>:<entry> ...
"""
import importlib.util
import pathlib
import re
import sys

tool = pathlib.Path(__file__).resolve().parents[4] / "tools" / "spu_selfloop_ce.py"
spec = importlib.util.spec_from_file_location("spu_selfloop_ce", tool)
sl = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sl)

native = sys.argv[1] == "--native"   # picks image:entry:bit, "loop" = self-loop + native kernel
args = sys.argv[2:] if native else sys.argv[1:]
if native:
    spec = importlib.util.spec_from_file_location("r1_native_jobs", tool.with_name("r1_native_jobs.py"))
    nj = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(nj)
root, out, picks = pathlib.Path(args[0]), args[1], args[2:]
stubs, defs, table = set(), [], []
for n, pick in enumerate(picks):
    image, entry, *bit = pick.split(":")
    text = (root / image / "spu_recomp.c").read_text(encoding="utf-8", errors="surrogateescape")
    name = f"{image}_spu_func_{int(entry, 16):08X}"
    m = re.search(rf"^void {name}\(spu_context\* ctx\) \{{\n.*?^\}}\n", text, re.M | re.S)
    if not m:
        raise SystemExit(f"{name} not found")
    func = m.group(0)
    looped, sites, _ = sl.process(func)
    if not sites and not (native and len(bit) > 1 and bit[1] == "goto"):
        raise SystemExit(f"{name}: no self-loop site")
    if native:
        looped, done = nj.process(looped, {int(entry, 16): int(bit[0])})
        looped = looped.replace(f"static void {name}(spu_context* ctx);\n", "")
        looped = looped.replace(f"static void {name}_r1nj(", f"void {name}_r1nj(", 1)
    stubs |= set(re.findall(r"\b\w+_spu_func_[0-9A-F]{8}\b", func)) - {name}
    for tag, body in (("orig", func), ("loop", looped)):
        defs.append(body.replace(name, f"t{n}_{tag}"))
    table.append(f'    {{ "{pick}", 0x{int(entry, 16):05X}u, t{n}_orig, t{n}_loop, {sites} }},')
with open(out, "w", encoding="utf-8", errors="surrogateescape", newline="\n") as f:
    for n in range(len(picks)):
        f.write(f"static void t{n}_orig(spu_context* ctx);\nstatic void t{n}_loop(spu_context* ctx);\n")
    for s in sorted(stubs):
        f.write(f"static void {s}(spu_context* ctx) {{ (void)ctx; g_stub_hits++; }}\n")
    for d in defs:
        f.write("static " + d)
    f.write("static const sl_case k_cases[] = {\n" + "\n".join(table) + "\n};\n")
