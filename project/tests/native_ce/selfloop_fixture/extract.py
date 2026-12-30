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

root, out, picks = pathlib.Path(sys.argv[1]), sys.argv[2], sys.argv[3:]
stubs, defs, table = set(), [], []
for n, pick in enumerate(picks):
    image, entry = pick.split(":")
    text = (root / image / "spu_recomp.c").read_text(encoding="utf-8", errors="surrogateescape")
    name = f"{image}_spu_func_{int(entry, 16):08X}"
    m = re.search(rf"^void {name}\(spu_context\* ctx\) \{{\n.*?^\}}\n", text, re.M | re.S)
    if not m:
        raise SystemExit(f"{name} not found")
    func = m.group(0)
    looped, sites, _ = sl.process(func)
    if not sites:
        raise SystemExit(f"{name}: no self-loop site")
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
