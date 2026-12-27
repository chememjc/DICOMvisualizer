#!/usr/bin/env python3
"""collect_licenses.py OUT [--vcpkg SHARE_DIR] [--debian LIB_DIR] - licence texts of everything in a package.

Always: the components in third_party/. --vcpkg adds the copyright files of the statically linked
vcpkg libraries, --debian those of the Debian/Ubuntu packages the bundled libraries came from.
"""
import argparse
import glob
import os
import subprocess

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def read(p):
    with open(p, encoding="utf-8", errors="replace") as f:
        return f.read().strip()


def stb():
    t = read(os.path.join(TOP, "third_party", "stb", "stb_image.h"))
    return t[t.rindex("This software is available under 2 licenses"):].rstrip("*/ \n")


def debian(libdir):
    pkgs = {}
    for f in sorted(os.listdir(libdir)):
        r = subprocess.run("dpkg -S '*/%s'" % f, shell=True, capture_output=True, text=True)
        for line in r.stdout.splitlines():
            pkg = line.split(":")[0]
            c = "/usr/share/doc/%s/copyright" % pkg
            if os.path.isfile(c):
                pkgs[pkg] = c
                break
    return pkgs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--vcpkg")
    ap.add_argument("--debian")
    ap.add_argument("--cuda", action="store_true", help="the package contains the CUDA runtime")
    a = ap.parse_args()
    items = []
    for name, pat in (("Dear ImGui", "imgui/LICENSE*"), ("cgltf", "cgltf/LICENSE"), ("Roboto font", "fonts/LICENSE")):
        for p in glob.glob(os.path.join(TOP, "third_party", pat)):
            items.append((name, read(p)))
    items.append(("stb_image, stb_image_write, stb_truetype", stb()))
    if a.vcpkg:
        for p in sorted(glob.glob(os.path.join(a.vcpkg, "*", "copyright"))):
            name = os.path.basename(os.path.dirname(p))
            if not name.startswith("vcpkg-"):
                items.append((name, read(p)))
    if a.debian:
        items += [(k, read(p)) for k, p in sorted(debian(a.debian).items())]
    if a.cuda:
        items.append(("NVIDIA CUDA runtime", "This software contains source code provided by NVIDIA Corporation.\n"
                      "The CUDA runtime is distributed under the NVIDIA CUDA Toolkit End User License Agreement,\n"
                      "https://docs.nvidia.com/cuda/eula/index.html"))
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("Third-party components in this package\n\n")
        f.write("\n".join("- " + n for n, _ in items) + "\n")
        for n, t in items:
            f.write("\n" + "=" * 78 + "\n" + n + "\n" + "=" * 78 + "\n" + t + "\n")
    print("%d licences -> %s" % (len(items), a.out))


if __name__ == "__main__":
    main()
