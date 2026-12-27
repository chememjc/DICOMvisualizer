# Installing and running DICOMvisualizer

Download the file for your system from the
[releases page](https://github.com/chememjc/DICOMvisualizer/releases). Nothing has to be installed.

| System | File | Needs |
|---|---|---|
| Linux (Ubuntu 22.04 or newer, and similar) | `DICOMvisualizer-VERSION-linux-x86_64.AppImage` | x86-64 processor with AVX2, OpenGL 3.3 |
| Windows 11 | `DICOMvisualizer-VERSION-windows-x64.zip` | x86-64 processor with AVX2, OpenGL 3.3 |
| macOS, Intel | `DICOMvisualizer-VERSION-macos-x86_64.zip` | macOS 12 or newer |
| macOS, Apple silicon | `DICOMvisualizer-VERSION-macos-arm64.zip` | macOS 12 or newer |

AVX2 is present in Intel processors since about 2013 and in AMD processors since about 2015.

Each download holds two programs: `dicomview`, the interactive viewer, and `dicomproc`, the command
line tool. `SHA256SUMS.txt` on the releases page lists the checksums (`sha256sum -c` on Linux,
`shasum -a 256 FILE` on macOS, `Get-FileHash FILE` in Windows PowerShell).

## Linux

```
chmod +x DICOMvisualizer-*.AppImage
./DICOMvisualizer-*.AppImage                             # viewer; File > Open... selects a study
./DICOMvisualizer-*.AppImage path/to/study               # viewer with a study
./DICOMvisualizer-*.AppImage dicomproc list path/to/study   # command line tool
```

A link named `dicomproc` that points to the AppImage starts the command line tool directly.

The AppImage does not need `libfuse2`. Where mounting is not possible (containers), add
`--appimage-extract-and-run` as the first argument. A desktop needs its usual OpenGL driver;
`--headless` on a machine without a display uses `xvfb-run` (package `xvfb`).

**NVIDIA GPU**: CUDA is used automatically when the driver (525 or newer) is installed; no CUDA
toolkit is needed. Without an NVIDIA GPU the same file runs on the processor.

## macOS

The programs are not signed with an Apple developer certificate, so macOS blocks them the first time.

1. Double-click the zip file, then move `DICOMvisualizer.app` to `Applications`.
2. Open it once. macOS reports that it cannot check the app for malicious software; close the message.
3. Open **System Settings > Privacy & Security**, scroll down to the message about DICOMvisualizer,
   press **Open Anyway** and confirm.

Or remove the download mark in Terminal, which has the same effect:

```
xattr -dr com.apple.quarantine /Applications/DICOMvisualizer.app
```

On macOS 14 and older, Control-click the app and choose **Open** instead of steps 2 and 3.

Only do this for a file from the releases page whose checksum matches. The command line programs are
inside the app:

```
/Applications/DICOMvisualizer.app/Contents/MacOS/dicomview path/to/study
/Applications/DICOMvisualizer.app/Contents/MacOS/dicomproc list path/to/study
```

macOS asks for permission when a program first reads the Desktop, Documents or Downloads folder. All
processing runs on the processor: CUDA does not exist on macOS.

## Windows

1. Right-click the zip file, choose **Extract All...** and open the extracted folder.
2. Double-click `dicomview.exe`. The program is not signed: if Windows shows "Windows protected your PC",
   press **More info** and then **Run anyway**.

From PowerShell or the command prompt, in the extracted folder:

```
.\dicomview.exe C:\path\to\study
.\dicomproc.exe list C:\path\to\study
```

Paths may use `\` or `/`. Preferences are stored in `%APPDATA%\dicomview`.

**NVIDIA GPU**: CUDA is built in and used automatically when an NVIDIA driver is present. This path
has not been tested on Windows hardware yet; `--no-gpu` switches it off in both programs.

**No OpenGL 3.3** (some virtual machines and remote desktops): "cannot create an OpenGL 3.3 core window"
means that the graphics driver is too old. Copy `opengl32.dll` and `libgallium_wgl.dll` from the `x64`
folder of [Mesa for Windows](https://github.com/pal1000/mesa-dist-win/releases) next to `dicomview.exe`
to use software rendering. If the viewer then fails, set the environment variable `GALLIUM_DRIVER` to
`llvmpipe` to choose the software renderer of Mesa.

## First steps

Open a folder with DICOM files (**File > Open...**, or as an argument), check the choices in the series
picker and press **Build project**. The [manual](manual.md) describes every feature with screenshots.
No data at hand? `python3 tools/fetch_testdata.py --only mr_knee_01` in a copy of the repository
downloads a small public study.
