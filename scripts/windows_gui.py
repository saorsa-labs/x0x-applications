"""Marks a Windows program as a GUI program, so opening it shows no console window.

Blood 0.0.22 always links console programs. Usage: windows_gui.py FILE.exe
"""

import struct
import sys

CONSOLE, GUI = 3, 2
SUBSYSTEM_OFFSET = 4 + 20 + 68  # PE signature, COFF header, then the PE32+ optional header field

with open(sys.argv[1], "r+b") as f:
    f.seek(0x3C)
    pe = struct.unpack("<I", f.read(4))[0]
    f.seek(pe)
    if f.read(4) != b"PE\0\0":
        sys.exit("not a Windows program")
    f.seek(pe + SUBSYSTEM_OFFSET)
    now = struct.unpack("<H", f.read(2))[0]
    if now not in (CONSOLE, GUI):
        sys.exit(f"unexpected subsystem {now}")
    f.seek(pe + SUBSYSTEM_OFFSET)
    f.write(struct.pack("<H", GUI))
