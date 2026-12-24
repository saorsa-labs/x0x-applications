"""Saves a picture of a program's window on Windows and Linux, where Blood cannot read back a window it shows."""

import ctypes
import os
import struct
import subprocess
import zlib

if os.name == "nt":
    from ctypes import wintypes

PW_RENDERFULLCONTENT = 2


def window_of(pid):
    """The visible, titled window of process `pid`, or None."""
    user = ctypes.WinDLL("user32")
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def look(hwnd, _):
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(wintypes.HWND(hwnd), ctypes.byref(owner))
        if owner.value == pid and user.IsWindowVisible(wintypes.HWND(hwnd)) and user.GetWindowTextLengthW(wintypes.HWND(hwnd)):
            found.append(hwnd)
        return True

    user.EnumWindows(look, 0)
    return found[0] if found else None


def save(pid, path):
    """Writes a PNG of the window to `path`. Returns how many colours it holds, 0 with no window."""
    return save_windows(pid, path) if os.name == "nt" else save_x11(path)


def save_x11(path):
    """The whole X screen, which on a CI runner holds nothing but the app."""
    subprocess.run(["import", "-window", "root", str(path)], check=True)
    return int(subprocess.check_output(["identify", "-format", "%k", str(path)]))


def save_windows(pid, path):
    user, gdi = ctypes.WinDLL("user32"), ctypes.WinDLL("gdi32")
    for f in (user.GetDC, gdi.CreateCompatibleDC, gdi.CreateCompatibleBitmap, gdi.SelectObject):
        f.restype = ctypes.c_void_p
    hwnd = window_of(pid)
    if hwnd is None:
        return 0
    rect = wintypes.RECT()
    user.GetWindowRect(wintypes.HWND(hwnd), ctypes.byref(rect))
    w, h = rect.right - rect.left, rect.bottom - rect.top
    screen = ctypes.c_void_p(user.GetDC(None))
    dc = ctypes.c_void_p(gdi.CreateCompatibleDC(screen))
    bitmap = ctypes.c_void_p(gdi.CreateCompatibleBitmap(screen, w, h))
    old = ctypes.c_void_p(gdi.SelectObject(dc, bitmap))
    user.PrintWindow(wintypes.HWND(hwnd), dc, PW_RENDERFULLCONTENT)
    gdi.SelectObject(dc, old)
    header = ctypes.create_string_buffer(struct.pack("<IiiHHIIiiII", 40, w, -h, 1, 32, 0, 0, 0, 0, 0, 0), 44)
    pixels = ctypes.create_string_buffer(w * h * 4)
    gdi.GetDIBits(dc, bitmap, 0, h, pixels, header, 0)
    gdi.DeleteObject(bitmap)
    gdi.DeleteDC(dc)
    user.ReleaseDC(None, screen)

    bgrx = pixels.raw
    rgb = bytearray(w * h * 3)
    rgb[0::3], rgb[1::3], rgb[2::3] = bgrx[2::4], bgrx[1::4], bgrx[0::4]
    rows = b"".join(b"\0" + rgb[y * w * 3 : (y + 1) * w * 3] for y in range(h))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))
    return len(set(struct.iter_unpack("<I", bgrx)))
