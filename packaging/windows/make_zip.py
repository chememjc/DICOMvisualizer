#!/usr/bin/env python3
"""make_zip.py BUILD_DIR OUT_DIR VCPKG_SHARE_DIR [--cuda] - zip with dicomview.exe and dicomproc.exe."""
import os
import shutil
import subprocess
import sys
import zipfile

TOP = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def main():
    build, out, share = sys.argv[1:4]
    cuda = sys.argv[4:]
    r = subprocess.run([os.path.join(build, "dicomproc.exe"), "--version"], capture_output=True, text=True, check=True)
    name = "DICOMvisualizer-%s-windows-x64" % r.stdout.split()[1]
    stage = os.path.join(build, name)
    shutil.rmtree(stage, ignore_errors=True)
    os.makedirs(stage)
    os.makedirs(out, exist_ok=True)
    for f in ("dicomview.exe", "dicomproc.exe"):
        shutil.copy2(os.path.join(build, f), stage)
    shutil.copy2(os.path.join(TOP, "LICENSE"), os.path.join(stage, "LICENSE.txt"))
    subprocess.run([sys.executable, os.path.join(TOP, "packaging", "collect_licenses.py"),
                    os.path.join(stage, "THIRD_PARTY_LICENSES.txt"), "--vcpkg", share] + cuda, check=True)
    path = os.path.join(out, name + ".zip")
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for f in sorted(os.listdir(stage)):
            z.write(os.path.join(stage, f), name + "/" + f)
    print(path, os.path.getsize(path))


if __name__ == "__main__":
    main()
