"""Minimal Lua 5.0 bytecode reader/disassembler (Anark .ig scripts: little-endian, float numbers)."""
import struct

OPS = ["MOVE", "LOADK", "LOADBOOL", "LOADNIL", "GETUPVAL", "GETGLOBAL", "GETTABLE", "SETGLOBAL", "SETUPVAL",
       "SETTABLE", "NEWTABLE", "SELF", "ADD", "SUB", "MUL", "DIV", "POW", "UNM", "NOT", "CONCAT", "JMP", "EQ", "LT",
       "LE", "TEST", "CALL", "TAILCALL", "RETURN", "FORLOOP", "TFORLOOP", "TFORPREP", "SETLIST", "SETLISTO", "CLOSE",
       "CLOSURE"]
MAXSTACK = 250


class Func:
    pass


class Reader:
    def __init__(self, b, o):
        self.b, self.o = b, o
        assert b[o:o + 4] == b"\x1bLua", hex(o)
        h = b[o + 4:o + 13]
        self.le = h[1] == 1
        self.e = "<" if self.le else ">"
        self.sint, self.ssize, self.sins = h[2], h[3], h[4]
        self.snum = b[o + 13]
        self.o = o + 14 + self.snum

    def u8(self):
        v = self.b[self.o]
        self.o += 1
        return v

    def int(self):
        v = struct.unpack_from(self.e + "i", self.b, self.o)[0]
        self.o += 4
        return v

    def string(self):
        n = struct.unpack_from(self.e + "I", self.b, self.o)[0]
        self.o += 4
        s = self.b[self.o:self.o + n - 1] if n else None
        self.o += n
        return s.decode("latin-1") if s is not None else None

    def num(self):
        v = struct.unpack_from(self.e + ("f" if self.snum == 4 else "d"), self.b, self.o)[0]
        self.o += self.snum
        return v

    def func(self):
        f = Func()
        f.source = self.string()
        f.line = self.int()
        f.nups, f.nparams, f.vararg, f.maxstack = self.u8(), self.u8(), self.u8(), self.u8()
        n = self.int()
        self.o += 4 * n
        n = self.int()
        f.locals = []
        for _ in range(n):
            f.locals.append((self.string(), self.int(), self.int()))
        n = self.int()
        f.upvals = [self.string() for _ in range(n)]
        n = self.int()
        f.consts = []
        for _ in range(n):
            t = self.u8()
            if t == 3:
                f.consts.append(self.num())
            elif t == 4:
                f.consts.append(self.string())
            elif t == 0:
                f.consts.append(None)
            else:
                raise ValueError("const type %d at %x" % (t, self.o))
        n = self.int()
        f.protos = [self.func() for _ in range(n)]
        n = self.int()
        f.code = list(struct.unpack_from(self.e + "%dI" % n, self.b, self.o))
        self.o += 4 * n
        return f


def decode(i):
    op = i & 63
    c = (i >> 6) & 511
    b = (i >> 15) & 511
    a = (i >> 24) & 255
    bx = (i >> 6) & 0x3FFFF
    return op, a, b, c, bx


def rk(f, x):
    return repr(f.consts[x - MAXSTACK]) if x >= MAXSTACK else "R%d" % x


def disasm(f, name="main", depth=0, out=None):
    out = out if out is not None else []
    ind = "  " * depth
    out.append("%sfunction %s (line %d, %d params, %d consts)" % (ind, name, f.line, f.nparams, len(f.consts)))
    for pc, ins in enumerate(f.code):
        op, a, b, c, bx = decode(ins)
        nm = OPS[op] if op < len(OPS) else "OP%d" % op
        if nm in ("LOADK", "GETGLOBAL", "SETGLOBAL"):
            s = "%s R%d %r" % (nm, a, f.consts[bx])
        elif nm in ("GETTABLE", "SELF"):
            s = "%s R%d R%d %s" % (nm, a, b, rk(f, c))
        elif nm == "SETTABLE":
            s = "%s R%d %s %s" % (nm, a, rk(f, b), rk(f, c))
        elif nm in ("ADD", "SUB", "MUL", "DIV", "POW", "EQ", "LT", "LE"):
            s = "%s %d %s %s" % (nm, a, rk(f, b), rk(f, c))
        elif nm == "JMP":
            s = "JMP %d" % (bx - 131071)
        elif nm == "CLOSURE":
            s = "CLOSURE R%d proto%d" % (a, bx)
        elif nm in ("FORLOOP",):
            s = "FORLOOP R%d %d" % (a, bx - 131071)
        elif nm in ("SETLIST", "SETLISTO"):
            s = "%s R%d %d" % (nm, a, bx)
        else:
            s = "%s %d %d %d" % (nm, a, b, c)
        out.append("%s  [%d] %s" % (ind, pc, s))
    for k, p in enumerate(f.protos):
        disasm(p, "%s.proto%d" % (name, k), depth + 1, out)
    return out


def chunks(b):
    o = 0
    while True:
        o = b.find(b"\x1bLua", o)
        if o < 0:
            return
        try:
            r = Reader(b, o)
            yield o, r.func()
        except Exception as e:  # noqa
            pass
        o += 4
