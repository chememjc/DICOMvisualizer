#!/usr/bin/env python3
"""check_policy.py - enforce the repository text and privacy policy.

Rules
  * Code, build files, scripts, config, JSON: pure 7-bit ASCII.
  * Documentation (.md, .html, .txt under docs/): ASCII plus the degree sign,
    Greek letters (delta etc.), and math symbols (plus-minus, times, divide,
    super/subscript digits, micro, arrows U+2190-21FF, operators U+2200-22FF).
    Typographic characters (em/en dash, smart quotes, ellipsis, nbsp) are
    always rejected.
  * Commit messages: pure ASCII; no assistant/vendor names, session ids,
    "generated with" text or trailers (Co-authored-by, Signed-off-by, ...).
  * Privacy: no staged/tracked file may contain any string listed in the
    untracked denylist local/phi_denylist.txt (built by make_phi_denylist.py
    from the local DICOM headers). Binary files (PNG text chunks, GLB JSON,
    etc.) are scanned too, case-insensitively.

Usage
  tools/check_policy.py              check all tracked + untracked (not ignored) files
  tools/check_policy.py --staged     check staged files (pre-commit hook)
  tools/check_policy.py --msg FILE   check a commit message file (commit-msg hook)
  tools/check_policy.py --log        check every commit message in the history
"""
import hashlib
import os
import re
import subprocess
import sys

TOP = subprocess.run(["git", "rev-parse", "--show-toplevel"], capture_output=True,
                     text=True).stdout.strip() or os.getcwd()
_common = subprocess.run(["git", "rev-parse", "--path-format=absolute", "--git-common-dir"],
                         capture_output=True, text=True).stdout.strip()
# The denylist lives in the main checkout's local/ (also found from linked worktrees).
DENYLIST = os.path.join(TOP, "local", "phi_denylist.txt")
if not os.path.isfile(DENYLIST) and _common:
    DENYLIST = os.path.join(os.path.dirname(_common), "local", "phi_denylist.txt")

DOC_EXT = (".md", ".html", ".htm")
BINARY_EXT = (".png", ".jpg", ".jpeg", ".gif", ".ico", ".ttf", ".otf", ".pdf", ".glb",
              ".ply", ".stl", ".bin", ".tif", ".tiff", ".3mf", ".gz", ".zip")

DOC_OK = set([0xB0, 0xB1, 0xD7, 0xF7, 0xB2, 0xB3, 0xB9, 0xB5, 0xB7, 0xAC])
FORBIDDEN_TYPO = set([0x2010, 0x2011, 0x2012, 0x2013, 0x2014, 0x2015, 0x2018, 0x2019,
                      0x201A, 0x201C, 0x201D, 0x201E, 0x2026, 0x00A0, 0x202F, 0xFEFF,
                      0xFB01, 0xFB02])

MSG_FORBIDDEN = re.compile(
    r"anthropic|claude|\bopus\b|\bsonnet\b|\bhaiku\b|\bllm\b|\bchatgpt\b|\bgpt-?\d|"
    r"\bai[- ]generated\b|generated (with|by)|co-authored-by|signed-off-by|change-id:|"
    r"session[ _-]?id|\bsession\b|assistant", re.I)


def doc_char_ok(o):
    if o < 128:
        return True
    if o in FORBIDDEN_TYPO:
        return False
    if o in DOC_OK:
        return True
    if 0x391 <= o <= 0x3C9:          # Greek (delta, mu, sigma, ...)
        return True
    if 0x2070 <= o <= 0x209F:        # super/subscripts
        return True
    if 0x2190 <= o <= 0x22FF:        # arrows, math operators
        return True
    if 0x2032 <= o <= 0x2034:        # primes
        return True
    if o in (0x2308, 0x2309, 0x230A, 0x230B, 0x27E8, 0x27E9):
        return True
    return False


ALLOWFILE = os.path.join(os.path.dirname(DENYLIST), "phi_allow.txt")


def _salt():
    """Secret salt (untracked, next to the denylist) so the tracked exemption hashes cannot be
    reversed with a dictionary of names."""
    sp = os.path.join(os.path.dirname(DENYLIST), "phi_salt.txt")
    try:
        return open(sp, encoding="ascii").read().strip()
    except OSError:
        return ""


def load_allow():
    """Exemptions (untracked, local/phi_allow.txt): lines 'sha256(salt + lowercase value) path'. A denylist entry whose hash is
    listed for a path is not reported there (e.g. a public author name in a citation that
    coincides with a name component). Only hashes are stored, never the values."""
    allow = set()
    if os.path.isfile(ALLOWFILE):
        for line in open(ALLOWFILE, encoding="ascii", errors="replace"):
            parts = line.split()
            if len(parts) == 2 and not line.startswith("#"):
                allow.add((parts[0], parts[1]))
    return allow


def load_denylist():
    if not os.path.isfile(DENYLIST):
        return []
    out = []
    salt = _salt()
    for line in open(DENYLIST, encoding="utf-8", errors="replace"):
        s = line.strip()
        if s and not s.startswith("#") and len(s) >= 3:
            # whole-token match: a name component "MARK" must not hit "marker"
            pat = re.compile(rb"(?<![a-z0-9])" + re.escape(s.lower().encode("utf-8")) +
                             rb"(?![a-z0-9])")
            out.append((pat, hashlib.sha256((salt + s.lower()).encode("utf-8")).hexdigest()))
    return out


def list_files(staged):
    if staged:
        r = subprocess.run(["git", "diff", "--cached", "--name-only", "--diff-filter=ACMR", "-z"],
                           capture_output=True, cwd=TOP)
    else:
        r = subprocess.run(["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
                           capture_output=True, cwd=TOP)
    return sorted(set(f for f in r.stdout.decode().split("\0") if f))


def read_blob(path, staged):
    if staged:
        r = subprocess.run(["git", "show", ":" + path], capture_output=True, cwd=TOP)
        if r.returncode == 0:
            return r.stdout
    try:
        with open(os.path.join(TOP, path), "rb") as f:
            return f.read()
    except OSError:
        return None


def check_text(path, data, errors):
    is_doc = path.lower().endswith(DOC_EXT)
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        errors.append(f"{path}: not valid UTF-8 text")
        return
    for n, line in enumerate(text.splitlines(), 1):
        for ch in line:
            o = ord(ch)
            if o < 128:
                continue
            if is_doc and doc_char_ok(o):
                continue
            kind = "doc" if is_doc else "code/config (ASCII only)"
            errors.append(f"{path}:{n}: disallowed character U+{o:04X} in {kind}")
            break


def is_binary(path, data):
    if path.lower().endswith(BINARY_EXT):
        return True
    return b"\0" in data[:8192]


def check_files(staged):
    deny = load_denylist()
    allow = load_allow()
    errors = []
    files = list_files(staged)
    for f in files:
        data = read_blob(f, staged)
        if data is None:
            continue
        # third_party/ holds unmodified upstream sources whose contributor lists can collide
        # with common surnames; they are exempt from the denylist (not from the ASCII rule).
        if deny and not f.startswith("third_party/"):
            low = data.lower()
            for d, h in deny:
                if (h, f) not in allow and d.search(low):
                    errors.append(f"{f}: contains a denylisted identifier (see local/phi_denylist.txt)")
                    break
            # also check the path itself
            lp = f.lower().encode()
            for d, h in deny:
                if d.search(lp):
                    errors.append(f"{f}: file path contains a denylisted identifier")
                    break
        if not is_binary(f, data):
            check_text(f, data, errors)
    if not deny:
        print("check_policy: WARNING local/phi_denylist.txt missing; run tools/make_phi_denylist.py",
              file=sys.stderr)
    for e in errors[:200]:
        print(e, file=sys.stderr)
    if errors:
        print(f"check_policy: FAILED ({len(errors)} problems)", file=sys.stderr)
        return 1
    print(f"check_policy: OK ({len(files)} files, denylist {len(deny)} entries)")
    return 0


def check_msg_text(text, label):
    errors = []
    body = "\n".join(l for l in text.splitlines() if not l.startswith("#"))
    for n, line in enumerate(body.splitlines(), 1):
        if any(ord(c) > 127 for c in line):
            errors.append(f"{label}:{n}: non-ASCII character in commit message")
        if MSG_FORBIDDEN.search(line):
            errors.append(f"{label}:{n}: forbidden text/metadata in commit message: {line.strip()}")
        if re.match(r"^[A-Za-z-]+: .+<.+@.+>", line):
            errors.append(f"{label}:{n}: trailer-like line in commit message")
    deny = load_denylist()
    low = body.lower().encode()
    for d, _h in deny:
        if d.search(low):
            errors.append(f"{label}: commit message contains a denylisted identifier")
            break
    return errors


def main(argv):
    if len(argv) >= 2 and argv[1] == "--msg":
        errs = check_msg_text(open(argv[2], encoding="utf-8", errors="replace").read(), "message")
        for e in errs:
            print(e, file=sys.stderr)
        return 1 if errs else 0
    if len(argv) >= 2 and argv[1] == "--log":
        r = subprocess.run(["git", "log", "--format=%H%x00%B%x01"], capture_output=True, text=True,
                           cwd=TOP)
        errs = []
        for chunk in r.stdout.split("\x01"):
            chunk = chunk.strip("\n")
            if not chunk:
                continue
            h, _, body = chunk.partition("\0")
            errs += check_msg_text(body, h[:10])
        for e in errs:
            print(e, file=sys.stderr)
        print("check_policy: log " + ("FAILED" if errs else "OK"))
        return 1 if errs else 0
    return check_files(staged=(len(argv) >= 2 and argv[1] == "--staged"))


if __name__ == "__main__":
    sys.exit(main(sys.argv))
