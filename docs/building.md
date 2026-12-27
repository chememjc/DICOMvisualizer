# Building from source

C++17 compiler, CMake 3.20, zlib, libpng, GLFW 3.3 and GLEW are needed; GDCM (JPEG, JPEG-LS, JPEG 2000,
RLE), OpenMP and CUDA are optional.

| CMake option | Default | Meaning |
|---|---|---|
| `DV_WITH_CUDA` | ON | CUDA kernels when a toolkit is found; always off on macOS |
| `DV_REQUIRE_CUDA` | OFF | stop instead of building without CUDA |
| `DV_CUDA_ARCHS` | empty | GPU generations, e.g. `89`; empty = all that the toolkit supports |
| `DV_WITH_GDCM` | ON | use GDCM when found |
| `DV_WITH_OPENMP` | ON | use OpenMP when found |
| `DV_BUILD_VIEWER`, `DV_BUILD_TESTS` | ON | build `dicomview`, build the tests |
| `DV_PORTABLE` | OFF | release packages: no reference to the source directory |

## CUDA

CUDA is optional at build time and at run time. The runtime is linked statically, so the programs start
on every system; at start-up they look for an NVIDIA GPU and use it for large volumes (resampling,
denoising, classification, surface extraction, CT bone field), otherwise the processor code runs with the
same results. `dicomproc bench` measures both and stores the faster choice per step.

`python3 tools/get_cuda_toolkit.py DIR` downloads the needed parts of CUDA 12.9 on Linux and Windows without
administrator rights; then set `CUDACXX=DIR/bin/nvcc` when configuring. CUDA 12.9 covers Maxwell (GTX 900) to
Blackwell GPUs. CUDA 13 also works, for Turing and newer.

## Linux

```
sudo apt install build-essential cmake ninja-build zlib1g-dev libpng-dev libglfw3-dev libglew-dev libgdcm-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

AppImage: `packaging/linux/make_appimage.sh build dist` (build on Ubuntu 22.04 for the widest range of systems).

## macOS

```
brew install cmake ninja glfw glew libpng zlib gdcm libomp      # gdcm and libomp are optional
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DOpenMP_ROOT=$(brew --prefix)/opt/libomp
cmake --build build
```

The release app uses static libraries from vcpkg instead: `packaging/get_vcpkg.sh x64-osx-release` (or
`arm64-osx-release`), then configure with the vcpkg toolchain file as in `.github/workflows/build.yml` and run
`packaging/macos/make_app.sh`.

`packaging/vcpkg-ports` holds two changed vcpkg ports: GDCM with the current CharLS library, and GLFW with a
fallback to the software OpenGL renderer of macOS when there is no graphics hardware (virtual machines).

## Windows

Visual Studio 2022 (or its Build Tools) with the C++ workload, Git and Python 3. In a
"x64 Native Tools Command Prompt":

```
"C:\Program Files\Git\bin\bash.exe" packaging/get_vcpkg.sh x64-windows-static-release
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded ^
  -DCMAKE_TOOLCHAIN_FILE=vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static-release ^
  -DVCPKG_OVERLAY_TRIPLETS=%CD%/packaging/vcpkg-triplets
cmake --build build
```

## Tests

```
python3 tools/fetch_testdata.py                 # public studies, 1.7 GB; without them the data tests are skipped
ctest --test-dir build -E viewer_cli_gui -j8    # unit and data tests
ctest --test-dir build -R viewer_cli_gui        # command line and GUI suites (real windows, keys and mouse)
```

The suites use a private Xvfb display on Linux and the logged-in desktop on macOS and Windows: do not use
the computer while they run there. [mac_testing.md](mac_testing.md) has the macOS details.

To use a real Linux desktop and its GPU instead, set `TEST_DISPLAY_EXISTING=1 TEST_DISPLAY=:1`. The test window
then stays away from the screen corners (`GUI_ORIGIN="X Y"` sets its position). A desktop can keep some keys for
itself: if only the Ctrl+keypad check fails there, no program receives this key. NumLock may be switched off
at the end.

## Continuous integration and releases

`.github/workflows/build.yml` runs on every push: text policy, builds on all platforms, unit and data tests, and
the command line and GUI suites on the packaged files (the same AppImage on Ubuntu 22.04, 24.04 and 26.04).
Pushing a tag `vX.Y.Z` also creates a draft release with the packages, `SHA256SUMS.txt` and the notes in
`docs/releases/X.Y.Z.md`. The draft is published by hand after its files have been tested.
