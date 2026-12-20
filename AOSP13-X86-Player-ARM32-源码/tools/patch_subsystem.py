#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把 PE 子系统从 CONSOLE(2) 改为 WINDOWS(3)，避免双击时闪一个黑窗口。
   Zig / 部分 MinGW 组合不接受 -mwindows / --subsystem 参数，故链接后直接改头部字段。
   入口点仍为 mainCRTStartup，GUI 子系统下同样可用。"""
import struct, sys

path = sys.argv[1] if len(sys.argv) > 1 else "AospX86Player.exe"
d = bytearray(open(path, "rb").read())
pe = struct.unpack_from("<I", d, 0x3C)[0]
assert d[pe:pe + 4] == b"PE\0\0", "not a PE file"
opt = pe + 24
magic = struct.unpack_from("<H", d, opt)[0]
assert magic in (0x10B, 0x20B), "bad optional header"
off = opt + 68
old = struct.unpack_from("<H", d, off)[0]
struct.pack_into("<H", d, off, 3)
open(path, "wb").write(d)
print("[patch] subsystem %d -> 3 (Windows GUI)" % old)
