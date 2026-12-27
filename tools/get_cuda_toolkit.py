#!/usr/bin/env python3
"""get_cuda_toolkit.py - download the parts of the CUDA toolkit needed to compile the kernels.

usage: get_cuda_toolkit.py DEST [--version 12.9.1]

Fetches the compiler, the runtime and the template library (cuda_nvcc, cuda_cudart, cuda_cccl;
about 130 MB) from the NVIDIA redistributable archive, checks their SHA-256 sums and unpacks them
into one directory. No administrator rights and no NVIDIA GPU are needed. Then configure with
  CUDACXX=DEST/bin/nvcc cmake ...
CUDA 12.9 is used for the release packages: it covers every GPU from Maxwell to Blackwell and runs
on driver 525 or newer.
"""
import argparse
import hashlib
import json
import os
import shutil
import sys
import tarfile
import tempfile
import urllib.request
import zipfile

BASE = "https://developer.download.nvidia.com/compute/cuda/redist/"
PARTS = ("cuda_nvcc", "cuda_cudart", "cuda_cccl")


def merge(src, dst):
    for root, _, files in os.walk(src):
        rel = os.path.relpath(root, src)
        os.makedirs(os.path.join(dst, rel), exist_ok=True)
        for f in files:
            t = os.path.join(dst, rel, f)
            if not os.path.lexists(t):
                shutil.move(os.path.join(root, f), t)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dest")
    ap.add_argument("--version", default="12.9.1")
    a = ap.parse_args()
    plat = "windows-x86_64" if os.name == "nt" else "linux-x86_64"
    with urllib.request.urlopen(BASE + "redistrib_%s.json" % a.version) as r:
        index = json.load(r)
    os.makedirs(a.dest, exist_ok=True)
    for part in PARTS:
        e = index[part][plat]
        with tempfile.TemporaryDirectory(dir=a.dest) as tmp:
            arc = os.path.join(tmp, os.path.basename(e["relative_path"]))
            urllib.request.urlretrieve(BASE + e["relative_path"], arc)
            h = hashlib.sha256()
            with open(arc, "rb") as f:
                for block in iter(lambda: f.read(1 << 20), b""):
                    h.update(block)
            if h.hexdigest() != e["sha256"]:
                sys.exit("checksum mismatch: " + arc)
            out = os.path.join(tmp, "x")
            if arc.endswith(".zip"):
                with zipfile.ZipFile(arc) as z:
                    z.extractall(out)
            else:
                with tarfile.open(arc) as t:
                    t.extractall(out)
            for top in os.listdir(out):
                merge(os.path.join(out, top), a.dest)
        print("%s %s" % (part, index[part]["version"]))
    if os.name != "nt" and not os.path.lexists(os.path.join(a.dest, "lib64")):
        os.symlink("lib", os.path.join(a.dest, "lib64"))   # the directory nvcc.profile refers to


if __name__ == "__main__":
    main()
