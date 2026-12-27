#!/usr/bin/env python3
"""x11_grab_ctrl.py - keep the left Ctrl key from the other programs, as GNOME does with "locate pointer".
Prints "ready" and holds the grab until it is stopped. Uses libX11 through ctypes."""
import ctypes
import ctypes.util
import time

x = ctypes.CDLL(ctypes.util.find_library("X11") or "libX11.so.6")
x.XOpenDisplay.restype = ctypes.c_void_p
x.XDefaultRootWindow.restype = ctypes.c_ulong
x.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
x.XGrabKey.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_uint, ctypes.c_ulong, ctypes.c_int, ctypes.c_int, ctypes.c_int]
x.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
d = x.XOpenDisplay(None)
if not d:
    raise SystemExit("no display")
x.XGrabKey(d, 37, 1 << 15, x.XDefaultRootWindow(d), 0, 1, 1)   # Control_L, AnyModifier, asynchronous
x.XSync(d, 0)
print("ready", flush=True)
while True:
    time.sleep(1)
