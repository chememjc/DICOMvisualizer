#!/usr/bin/env python3
# chk.py - assertion runner for dicomview state dumps.
# usage: python3 -I chk.py DIR ASSERTIONS_FILE
# assertion line: LABEL <TAB> CHECKPOINT <TAB> python expression (s = state dict, d = all states)
import json
import math
import os
import sys


def near(a, b, tol=1e-3):
    return abs(a - b) <= tol


def vnear(v, w, tol=1e-3):
    return all(abs(x - y) <= tol for x, y in zip(v, w))


def add(a, b):
    return [x + y for x, y in zip(a, b)]


def sub(a, b):
    return [x - y for x, y in zip(a, b)]


def mul(a, k):
    return [x * k for x in a]


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def norm(a):
    return math.sqrt(dot(a, a))


def T(s, name):
    for t in s["tissues"]:
        if t["name"] == name:
            return t
    raise KeyError(name)


def main():
    dirn, afile = sys.argv[1], sys.argv[2]
    states = {}
    for f in os.listdir(dirn):
        if f.endswith(".json"):
            try:
                with open(os.path.join(dirn, f), encoding="utf-8") as fh:
                    states[f[:-5]] = json.load(fh)
            except Exception:
                pass
    npass = nfail = 0
    for line in open(afile):
        line = line.rstrip("\n")
        if not line.strip() or line.startswith("#"):
            continue
        label, cp, expr = line.split("\t", 2)
        s = states.get(cp)
        if s is None:
            print("FAIL %s (missing checkpoint %s)" % (label, cp))
            nfail += 1
            continue
        env = dict(near=near, vnear=vnear, add=add, sub=sub, mul=mul, dot=dot, norm=norm, math=math, s=s, d=states,
                   T=lambda n, s=s: T(s, n), abs=abs, len=len, any=any, all=all, sum=sum, max=max, min=min, round=round,
                   set=set, tuple=tuple)
        try:
            env["__builtins__"] = {}
            ok = bool(eval(expr, env))
        except Exception as e:
            ok = False
            label += " [exception %r]" % (e,)
        if ok:
            npass += 1
            print("PASS %s" % label)
        else:
            nfail += 1
            print("FAIL %s :: %s" % (label, expr))
    print("RESULT pass=%d fail=%d" % (npass, nfail))
    sys.exit(1 if nfail else 0)


main()
