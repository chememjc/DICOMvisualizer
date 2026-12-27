#!/usr/bin/env python3
# xdotool_win.py - the part of xdotool used by run_gui_tests.sh, for Windows (Python standard library
# and ctypes only). Real input with SendInput, so the viewer sees what a keyboard and mouse produce.
#   search [--onlyvisible] [--sync] --name REGEX      print the ids of matching visible windows
#   windowmove ID X Y      place the CLIENT area at X,Y of the screen (xdotool on Xvfb has no frame)
#   windowfocus ID         bring to the front (kept above other windows)
#   getdisplaygeometry     W H
#   getwindowgeometry ID
#   mousemove [--window ID] X Y    screen coordinates, or client coordinates of ID
#   click [--repeat N] [--delay MS] BUTTON         1 left, 2 middle, 3 right, 4 / 5 wheel up / down
#   mousedown BUTTON, mouseup BUTTON
#   key [--delay MS] CHORD...      e.g. ctrl+shift+d KP_8 KP_Home grave
#   keydown KEY..., keyup KEY...
#   type [--delay MS] TEXT
#   screenshot FILE.png    the whole desktop (replaces ImageMagick "import -window root")
# Commands can be chained as with xdotool: mousemove 500 400 mousedown 1
#
# Keypad: keys are sent with the scan codes of the keypad without the extended flag (that is how they
# differ from Home, Up, ... of the cursor block). NumLock is switched as the key name asks (KP_8: on,
# KP_Up: off) and restored afterwards. A keypad digit combined with Shift is sent as a bare scan code, so
# Windows treats it like the real key: with NumLock on it lifts Shift for the duration of the key.
import ctypes
import re
import struct
import sys
import time
import zlib
from ctypes import wintypes as wt

user32 = ctypes.WinDLL("user32", use_last_error=True)
gdi32 = ctypes.WinDLL("gdi32", use_last_error=True)
ULONG_PTR = wt.WPARAM


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wt.LONG), ("dy", wt.LONG), ("mouseData", wt.DWORD), ("dwFlags", wt.DWORD),
                ("time", wt.DWORD), ("dwExtraInfo", ULONG_PTR)]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", wt.WORD), ("wScan", wt.WORD), ("dwFlags", wt.DWORD), ("time", wt.DWORD),
                ("dwExtraInfo", ULONG_PTR)]


class _U(ctypes.Union):
    _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT)]


class INPUT(ctypes.Structure):
    _anonymous_ = ("u",)
    _fields_ = [("type", wt.DWORD), ("u", _U)]


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG), ("biPlanes", wt.WORD),
                ("biBitCount", wt.WORD), ("biCompression", wt.DWORD), ("biSizeImage", wt.DWORD),
                ("biXPelsPerMeter", wt.LONG), ("biYPelsPerMeter", wt.LONG), ("biClrUsed", wt.DWORD),
                ("biClrImportant", wt.DWORD)]


def proto(dll, name, res, *args):
    f = getattr(dll, name)
    f.restype = res
    f.argtypes = args
    return f


ENUMPROC = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
EnumWindows = proto(user32, "EnumWindows", wt.BOOL, ENUMPROC, wt.LPARAM)
IsWindowVisible = proto(user32, "IsWindowVisible", wt.BOOL, wt.HWND)
IsWindow = proto(user32, "IsWindow", wt.BOOL, wt.HWND)
GetWindowTextW = proto(user32, "GetWindowTextW", ctypes.c_int, wt.HWND, wt.LPWSTR, ctypes.c_int)
GetWindowRect = proto(user32, "GetWindowRect", wt.BOOL, wt.HWND, ctypes.POINTER(wt.RECT))
GetClientRect = proto(user32, "GetClientRect", wt.BOOL, wt.HWND, ctypes.POINTER(wt.RECT))
ClientToScreen = proto(user32, "ClientToScreen", wt.BOOL, wt.HWND, ctypes.POINTER(wt.POINT))
SetWindowPos = proto(user32, "SetWindowPos", wt.BOOL, wt.HWND, wt.HWND, ctypes.c_int, ctypes.c_int,
                     ctypes.c_int, ctypes.c_int, wt.UINT)
SetForegroundWindow = proto(user32, "SetForegroundWindow", wt.BOOL, wt.HWND)
GetForegroundWindow = proto(user32, "GetForegroundWindow", wt.HWND)
BringWindowToTop = proto(user32, "BringWindowToTop", wt.BOOL, wt.HWND)
ShowWindow = proto(user32, "ShowWindow", wt.BOOL, wt.HWND, ctypes.c_int)
GetWindowThreadProcessId = proto(user32, "GetWindowThreadProcessId", wt.DWORD, wt.HWND, ctypes.c_void_p)
AttachThreadInput = proto(user32, "AttachThreadInput", wt.BOOL, wt.DWORD, wt.DWORD, wt.BOOL)
GetSystemMetrics = proto(user32, "GetSystemMetrics", ctypes.c_int, ctypes.c_int)
SendInput = proto(user32, "SendInput", wt.UINT, wt.UINT, ctypes.POINTER(INPUT), ctypes.c_int)
SetCursorPos = proto(user32, "SetCursorPos", wt.BOOL, ctypes.c_int, ctypes.c_int)
GetKeyState = proto(user32, "GetKeyState", ctypes.c_short, ctypes.c_int)
VkKeyScanW = proto(user32, "VkKeyScanW", ctypes.c_short, wt.WCHAR)
MapVirtualKeyW = proto(user32, "MapVirtualKeyW", wt.UINT, wt.UINT, wt.UINT)
GetDC = proto(user32, "GetDC", wt.HDC, wt.HWND)
ReleaseDC = proto(user32, "ReleaseDC", ctypes.c_int, wt.HWND, wt.HDC)
CreateCompatibleDC = proto(gdi32, "CreateCompatibleDC", wt.HDC, wt.HDC)
CreateCompatibleBitmap = proto(gdi32, "CreateCompatibleBitmap", wt.HBITMAP, wt.HDC, ctypes.c_int, ctypes.c_int)
SelectObject = proto(gdi32, "SelectObject", wt.HGDIOBJ, wt.HDC, wt.HGDIOBJ)
BitBlt = proto(gdi32, "BitBlt", wt.BOOL, wt.HDC, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
               wt.HDC, ctypes.c_int, ctypes.c_int, wt.DWORD)
GetDIBits = proto(gdi32, "GetDIBits", ctypes.c_int, wt.HDC, wt.HBITMAP, wt.UINT, wt.UINT, ctypes.c_void_p,
                  ctypes.c_void_p, wt.UINT)
DeleteObject = proto(gdi32, "DeleteObject", wt.BOOL, wt.HGDIOBJ)
DeleteDC = proto(gdi32, "DeleteDC", wt.BOOL, wt.HDC)
GetCurrentThreadId = ctypes.WinDLL("kernel32").GetCurrentThreadId

EXT = True
# name -> (virtual key, scan code, extended)
KEYS = {
    "ctrl": (0xA2, 0x1D, False), "shift": (0xA0, 0x2A, False), "alt": (0xA4, 0x38, False),
    "Escape": (0x1B, 0x01, False), "Return": (0x0D, 0x1C, False), "Tab": (0x09, 0x0F, False),
    "space": (0x20, 0x39, False), "BackSpace": (0x08, 0x0E, False), "grave": (0xC0, 0x29, False),
    "Up": (0x26, 0x48, EXT), "Down": (0x28, 0x50, EXT), "Left": (0x25, 0x4B, EXT), "Right": (0x27, 0x4D, EXT),
    "Home": (0x24, 0x47, EXT), "End": (0x23, 0x4F, EXT), "Prior": (0x21, 0x49, EXT), "Next": (0x22, 0x51, EXT),
    "Insert": (0x2D, 0x52, EXT), "Delete": (0x2E, 0x53, EXT),
    "KP_Add": (0x6B, 0x4E, False), "KP_Subtract": (0x6D, 0x4A, False), "KP_Multiply": (0x6A, 0x37, False),
    "KP_Divide": (0x6F, 0x35, EXT), "KP_Enter": (0x0D, 0x1C, EXT), "KP_Decimal": (0x6E, 0x53, False),
}
for i, sc in enumerate((0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x57, 0x58)):
    KEYS["F%d" % (i + 1)] = (0x70 + i, sc, False)
KP_SCAN = (0x52, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49)
for i, sc in enumerate(KP_SCAN):
    KEYS["KP_%d" % i] = (0x60 + i, sc, False)
# keypad keys with NumLock off (not extended: the extended forms are the cursor block)
KP_OFF = {"KP_Insert": (0x2D, 0), "KP_End": (0x23, 1), "KP_Down": (0x28, 2), "KP_Next": (0x22, 3),
          "KP_Left": (0x25, 4), "KP_Begin": (0x0C, 5), "KP_Right": (0x27, 6), "KP_Home": (0x24, 7),
          "KP_Up": (0x26, 8), "KP_Prior": (0x21, 9)}
for name, (vk, digit) in KP_OFF.items():
    KEYS[name] = (vk, KP_SCAN[digit], False)
ALIASES = {"control": "ctrl", "Control_L": "ctrl", "Shift_L": "shift", "Alt_L": "alt", "super": "alt",
           "Page_Up": "Prior", "Page_Down": "Next", "KP_Page_Up": "KP_Prior", "KP_Page_Down": "KP_Next"}


def lookup(name):
    name = ALIASES.get(name, name)
    if name in KEYS:
        return name, KEYS[name]
    if len(name) == 1:
        v = VkKeyScanW(name)
        if v != -1:
            vk = v & 255
            return name, (vk, MapVirtualKeyW(vk, 0), False)
    raise ValueError("unknown key " + name)


def send(items):
    for it in items:
        arr = (INPUT * 1)(it)
        if SendInput(1, arr, ctypes.sizeof(INPUT)) != 1:
            raise OSError("SendInput failed (error %d): no interactive desktop or it is locked"
                          % ctypes.get_last_error())


def key_event(k, down, scan_only=False):
    vk, sc, ext = k
    flags = (0 if down else 2) | (1 if ext else 0)
    if scan_only:
        vk, flags = 0, flags | 8
    send([INPUT(type=1, ki=KEYBDINPUT(vk, sc, flags, 0, 0))])


def numlock():
    return bool(GetKeyState(0x90) & 1)


def set_numlock(on):
    if numlock() != on:
        for down in (True, False):
            key_event((0x90, 0x45, EXT), down)
        time.sleep(0.03)


def chord(spec):
    parts = spec.split("+")
    keys = [lookup(p) for p in parts]
    name, last = keys[-1]
    before = numlock()
    want = None
    scan_only = False
    if name in KP_OFF:
        want = False
    elif re.match(r"KP_(\d|Decimal)$", name):
        want = True
        scan_only = any(n == "shift" for n, _ in keys[:-1])
    if want is not None:
        set_numlock(want)
    for _, k in keys:
        key_event(k, True, scan_only)
        time.sleep(0.008)
    for _, k in reversed(keys):
        key_event(k, False, scan_only)
        time.sleep(0.008)
    if want is not None:
        set_numlock(before)


def type_text(text, delay):
    for ch in text:
        v = VkKeyScanW(ch)
        if v == -1 or (v >> 8) & 6:   # not on the layout without Ctrl / Alt: send the character itself
            for flags in (4, 6):
                send([INPUT(type=1, ki=KEYBDINPUT(0, ord(ch), flags, 0, 0))])
        else:
            vk = v & 255
            k = (vk, MapVirtualKeyW(vk, 0), False)
            if (v >> 8) & 1:
                key_event(KEYS["shift"], True)
            key_event(k, True)
            key_event(k, False)
            if (v >> 8) & 1:
                key_event(KEYS["shift"], False)
        time.sleep(delay)


def mouse(flags, data=0, dx=0, dy=0):
    send([INPUT(type=0, mi=MOUSEINPUT(dx, dy, data & 0xFFFFFFFF, flags, 0, 0))])


BUTTONS = {1: (0x0002, 0x0004), 2: (0x0020, 0x0040), 3: (0x0008, 0x0010)}


def button(b, down):
    mouse(BUTTONS[b][0 if down else 1])


def click(b):
    if b in (4, 5):
        mouse(0x0800, 120 if b == 4 else -120)
        return
    button(b, True)
    time.sleep(0.012)
    button(b, False)


def move(x, y):
    w, h = GetSystemMetrics(0), GetSystemMetrics(1)
    mouse(0x8001, 0, (x * 65536 + w // 2) // w, (y * 65536 + h // 2) // h)   # MOVE | ABSOLUTE
    SetCursorPos(x, y)   # exact pixel (the absolute coordinates are rounded)


def title(h):
    buf = ctypes.create_unicode_buffer(512)
    GetWindowTextW(h, buf, 512)
    return buf.value


def windows(pattern):
    found = []

    def cb(h, _):
        if IsWindowVisible(h) and re.search(pattern, title(h)):
            found.append(h)
        return True
    EnumWindows(ENUMPROC(cb), 0)
    return found


def window(arg):
    h = int(arg, 0)
    if not IsWindow(h):
        raise ValueError("no window " + arg)
    return h


def client_origin(h):
    p = wt.POINT(0, 0)
    ClientToScreen(h, ctypes.byref(p))
    return p.x, p.y


def focus(h):
    flags = 0x0001 | 0x0002 | 0x0040                     # NOSIZE | NOMOVE | SHOWWINDOW
    SetWindowPos(h, wt.HWND(-1), 0, 0, 0, 0, flags)      # topmost
    for attempt in range(20):
        if GetForegroundWindow() == h:
            return True
        fg = GetForegroundWindow()
        me = GetCurrentThreadId()
        other = GetWindowThreadProcessId(fg, None) if fg else 0
        if other and other != me:
            AttachThreadInput(me, other, True)
        if attempt:   # an Alt press lifts the foreground lock
            key_event(KEYS["alt"], True)
            key_event(KEYS["alt"], False)
        ShowWindow(h, 5)
        BringWindowToTop(h)
        SetForegroundWindow(h)
        if other and other != me:
            AttachThreadInput(me, other, False)
        time.sleep(0.05)
    return GetForegroundWindow() == h


def screenshot(path):
    w, h = GetSystemMetrics(0), GetSystemMetrics(1)
    screen = GetDC(None)
    mem = CreateCompatibleDC(screen)
    bmp = CreateCompatibleBitmap(screen, w, h)
    old = SelectObject(mem, bmp)
    try:
        if not BitBlt(mem, 0, 0, w, h, screen, 0, 0, 0x00CC0020 | 0x40000000):   # SRCCOPY | CAPTUREBLT
            raise OSError("BitBlt failed: no desktop")
        SelectObject(mem, old)
        head = BITMAPINFOHEADER(ctypes.sizeof(BITMAPINFOHEADER), w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
        buf = ctypes.create_string_buffer(w * h * 4)
        if GetDIBits(mem, bmp, 0, h, buf, ctypes.byref(head), 0) != h:
            raise OSError("GetDIBits failed")
    finally:
        DeleteObject(bmp)
        DeleteDC(mem)
        ReleaseDC(None, screen)
    raw = buf.raw
    rgb = bytearray(w * h * 3)
    rgb[0::3] = raw[2::4]
    rgb[1::3] = raw[1::4]
    rgb[2::3] = raw[0::4]
    data = b"".join(b"\x00" + bytes(rgb[y * w * 3:(y + 1) * w * 3]) for y in range(h))

    def chunk(t, c):
        return struct.pack(">I", len(c)) + t + c + struct.pack(">I", zlib.crc32(t + c) & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(data, 1)) + chunk(b"IEND", b""))


def out(s):
    sys.stdout.buffer.write((s + "\n").encode())


def run(args):
    a = list(args)

    def options():
        o = {}
        while a and a[0].startswith("--"):
            n = a.pop(0)[2:]
            o[n] = a.pop(0) if n in ("repeat", "delay", "window", "name") else True
        return o

    def keyboard_target():
        # keys go to the focused window; give the viewer the focus back if something else took it
        v = windows("^dicomview$")
        if v and GetForegroundWindow() not in v and not focus(v[0]):
            print("xdotool_win: cannot focus the viewer window (foreground: %r)" % title(GetForegroundWindow()),
                  file=sys.stderr)

    while a:
        cmd = a.pop(0)
        o = options()
        if cmd == "search":
            pattern = o["name"] if "name" in o else a.pop(0)
            found = windows(pattern)
            for h in found:
                out(str(h))
            if not found:
                return 1
        elif cmd == "windowmove":
            h, x, y = window(a.pop(0)), int(a.pop(0)), int(a.pop(0))
            r = wt.RECT()
            GetWindowRect(h, ctypes.byref(r))
            cx, cy = client_origin(h)
            SetWindowPos(h, None, x - (cx - r.left), y - (cy - r.top), 0, 0, 0x0001 | 0x0004)   # NOSIZE | NOZORDER
            if client_origin(h) != (x, y):
                raise OSError("window client area is at %s, not at %d,%d" % (client_origin(h), x, y))
        elif cmd == "windowfocus":
            h = window(a.pop(0))
            if not focus(h):
                raise OSError("cannot focus the window (foreground: %r)" % title(GetForegroundWindow()))
        elif cmd == "getdisplaygeometry":
            if not GetSystemMetrics(0):
                return 1
            out("%d %d" % (GetSystemMetrics(0), GetSystemMetrics(1)))
        elif cmd == "getwindowgeometry":
            h = window(a.pop(0))
            r = wt.RECT()
            GetClientRect(h, ctypes.byref(r))
            out("Window %d\n  Position: %d,%d (screen: 0)\n  Geometry: %dx%d"
                % ((h,) + client_origin(h) + (r.right, r.bottom)))
        elif cmd == "mousemove":
            x, y = int(a.pop(0)), int(a.pop(0))
            if "window" in o:
                ox, oy = client_origin(window(o["window"]))
                x, y = x + ox, y + oy
            move(x, y)
        elif cmd == "click":
            b = int(a.pop(0))
            for i in range(int(o.get("repeat", 1))):
                if i:
                    time.sleep(int(o.get("delay", 100)) / 1000.0)
                click(b)
        elif cmd in ("mousedown", "mouseup"):
            button(int(a.pop(0)), cmd == "mousedown")
        elif cmd == "key":
            keyboard_target()
            while a:
                chord(a.pop(0))
                time.sleep(int(o.get("delay", 12)) / 1000.0)
        elif cmd in ("keydown", "keyup"):
            while a:
                key_event(lookup(a.pop(0))[1], cmd == "keydown")
        elif cmd == "type":
            keyboard_target()
            type_text(a.pop(0), int(o.get("delay", 12)) / 1000.0)
        elif cmd == "screenshot":
            screenshot(a.pop(0))
        else:
            raise ValueError("unknown command " + cmd)
    return 0


if __name__ == "__main__":
    try:
        user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))   # physical pixels, as the viewer uses
    except AttributeError:
        user32.SetProcessDPIAware()
    try:
        sys.exit(run(sys.argv[1:]))
    except (OSError, ValueError, IndexError, KeyError) as e:
        print("xdotool_win: %s" % e, file=sys.stderr)
        sys.exit(1)
