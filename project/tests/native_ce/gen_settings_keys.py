"""S1: the settings.bat keys and values OLD's Launcher.exe writes (launcher.cpp save_settings + launcher_extra_r1.inc
lx_write_bat), read from the launcher sources into settings_keys.py. python gen_settings_keys.py [--check]"""
import re
import sys
from pathlib import Path

PROJECT = Path(__file__).resolve().parents[2]
OUT = Path(__file__).resolve().with_name("settings_keys.py")
TOKEN = re.compile(r'\s+|//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|[A-Za-z_]\w*|\d[\w.]*|::|.', re.S)


def tokens(text):
    out = []
    for tok in TOKEN.findall(text):
        if tok.isspace() or tok.startswith(("//", "/*")):
            continue
        if tok.startswith('"'):
            value = re.sub(r"\\(.)", lambda m: {"n": "\n", "t": "\t"}.get(m.group(1), m.group(1)), tok[1:-1])
            if out and isinstance(out[-1], tuple):   # adjacent literals concatenate
                out[-1] = ("s", out[-1][1] + value)
                continue
            tok = ("s", value)
        out.append(tok)
    return out


def group(toks, i):
    """toks[i] opens ( or {; returns (index after the close, top-level comma-separated args)."""
    close = {"(": ")", "{": "}"}[toks[i]]
    depth, args, cur, i = 0, [], [], i + 1
    while True:
        t = toks[i]
        if t in ("(", "{", "["):
            depth += 1
        elif t in (")", "}", "]"):
            if depth == 0:
                assert t == close, t
                if cur:
                    args.append(cur)
                return i + 1, args
            depth -= 1
        elif t == "," and depth == 0:
            args.append(cur)
            cur = []
            i += 1
            continue
        cur.append(t)
        i += 1


def choices(arg, named):
    """A std::vector<Choice> argument: { {"label", "value"}, ... } or a named vector."""
    if len(arg) == 1 and arg[0] in named:
        return named[arg[0]]
    assert arg[0] == "{", arg[:4]
    _, items = group(arg, 0)
    values = []
    for item in items:
        _, pair = group(item, 0)
        assert len(pair) == 2 and len(pair[1]) == 1 and isinstance(pair[1][0], tuple), item
        values.append(pair[1][0][1])
    return values


def generate():
    main = tokens((PROJECT / "launcher.cpp").read_text(encoding="utf-8", errors="replace"))
    extra = tokens((PROJECT / "launcher_extra_r1.inc").read_text(encoding="utf-8", errors="replace"))
    keys = {}

    # g_set: the launcher's own options, in the S_ enum order
    i = main.index("S_DISPLAY")
    enum = []
    while main[i] != "S_COUNT":
        if main[i] != ",":
            enum.append(main[i])
        i += 1
    i = next(j for j in range(len(main) - 3) if main[j] == "g_set" and main[j + 1] == "=")
    _, entries = group(main, i + 2)
    table = {}
    for name, entry in zip(enum, entries):
        _, fields = group(entry, 0)
        table[name] = choices(fields[3], {})
    # save_settings: fprintf(f, "set \"KEY=%s\"\n", val(S_X)) lines and the computed ones
    start = main.index("save_settings")
    for j in range(start, len(main)):
        if main[j] == "lx_write_bat" and main[j + 1] == "(":
            break
        if main[j] == "fprintf" and main[j + 1] == "(":
            _, args = group(main, j + 1)
            fmt = args[1][0][1] if isinstance(args[1][0], tuple) else ""
            match = re.fullmatch(r'set "([A-Z0-9_]+)=(%s|%d)"\n', fmt)
            if not match:
                continue
            key, conv = match.groups()
            arg = args[2]
            if len(arg) == 4 and arg[:2] == ["val", "("] and arg[2] in table:
                keys[key] = set(table[arg[2]])
            elif "?" in arg and conv == "%d":
                keys[key] = {"0", "1"}
            elif "?" in arg:   # PAD_CURVE: "1" is written as ""
                keys[key] = (set(table[arg[arg.index("val") + 2]]) - {"1"}) | {""}
            elif conv == "%d":
                keys[key] = "int"
            else:
                keys[key] = "path"

    # lx_add(page, key, title, help, ENV, choices, def)
    named = {}
    for j in range(len(extra) - 6):
        if extra[j:j + 6] == ["std", "::", "vector", "<", "Choice", ">"] and extra[j + 7] == "=" and extra[j + 8] == "{":
            end, _ = group(extra, j + 8)
            named[extra[j + 6]] = choices(extra[j + 8:end], {})
    pad_keys = None
    for j in range(len(extra) - 1):
        if extra[j] == "keys" and extra[j + 1] == "[" and extra[j + 3] == "=":
            _, items = group(extra, j + 4)
            pad_keys = [item[0][1] for item in items]
        if extra[j] != "lx_add" or extra[j + 1] != "(" or extra[j - 1] in ("void",):
            continue
        _, args = group(extra, j + 1)
        env = args[4]
        if len(env) == 1 and isinstance(env[0], tuple):
            keys[env[0][1]] = set(choices(args[5], named))
        elif env == ["env"] and args[5] == ["std", "::", "move", "(", "ch", ")"] and pad_keys:
            for k in pad_keys:   # PAD_MAP_<button>: Default or another button
                keys["PAD_MAP_" + k] = {""} | (set(pad_keys) - {k})
        else:
            raise SystemExit(f"unknown lx_add form near token {j}: {env}")
    if "PS3_NET_ONLINE" in keys:   # online.txt server / player name (lx_bat_safe)
        keys["PSNR_SERVER"] = keys["PS3_NP_ONLINE_ID"] = "text"
    return keys


def render(keys):
    lines = ['"""Generated by gen_settings_keys.py from launcher.cpp + launcher_extra_r1.inc; do not edit.',
             'KEYS: settings.bat key -> the values the launcher writes, or "int" / "path" / "text"."""',
             "KEYS = {"]
    for key in sorted(keys):
        value = keys[key]
        lines.append(f"    {key!r}: {value!r}," if isinstance(value, str)
                     else f"    {key!r}: frozenset({sorted(value)!r}),")
    lines.append("}")
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    text = render(generate())
    if "--check" in sys.argv:
        sys.exit(0 if OUT.is_file() and OUT.read_text(encoding="utf-8") == text else 1)
    OUT.write_text(text, encoding="utf-8", newline="\r\n")
    print(f"{OUT.name}: {text.count(chr(10)) - 4} keys")
