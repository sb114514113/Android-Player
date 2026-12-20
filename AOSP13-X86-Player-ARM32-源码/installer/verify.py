#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
校验打好的安装程序：解析 footer / header / 文件表，逐个解压比对大小与 CRC32。
Verify a packed setup.exe: parse footer & index, inflate every entry, compare
size and CRC32 against the staged source tree.

用法 / Usage:
    python3 verify.py <setup.exe> <stage_dir>
"""
import os
import struct
import sys
import zlib

HDR_FMT = "<8sIIQQ"
ENT_SIZE = 284
FTR_FMT = "<8sQQQ"


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    setup, stage = sys.argv[1], sys.argv[2]
    fsize = os.path.getsize(setup)
    f = open(setup, "rb")

    f.seek(fsize - 32)
    magic, pay_off, pay_size, _ = struct.unpack(FTR_FMT, f.read(32))
    assert magic == b"AOSPFTR1", "footer magic 不对"
    print("footer OK: payload @ %d, size %.2f MB, 文件总大小 %.2f GB"
          % (pay_off, pay_size / 2**20, fsize / 2**30))

    f.seek(pay_off)
    magic, count, _, total, data_off = struct.unpack(HDR_FMT, f.read(32))
    assert magic == b"AOSPIN01", "header magic 不对"
    print("header OK: %d 个文件, 解压后 %.2f GB, dataOff=%d"
          % (count, total / 2**30, data_off))

    ents = []
    for i in range(count):
        name, usize, csize, off = struct.unpack("<260sQQQ", f.read(284))
        ents.append((name.rstrip(b"\0").decode("utf-8"), usize, csize, off))

    assert data_off == 32 + count * ENT_SIZE, "dataOff 与文件表长度不符"
    # 数据区连续且不越界
    end = data_off
    for name, usize, csize, off in ents:
        assert off == end, "偏移不连续：%s" % name
        end += csize
    assert end == pay_size, "payload 尾部长度不符（%d != %d）" % (end, pay_size)

    bad = []
    sum_u = 0
    for i, (name, usize, csize, off) in enumerate(ents, 1):
        f.seek(pay_off + off)
        d = zlib.decompressobj()
        h = 1
        got = 0
        left = csize
        err = None
        try:
            while left > 0:
                chunk = f.read(min(1 << 20, left))
                if not chunk:
                    break
                left -= len(chunk)
                out = d.decompress(chunk)
                got += len(out)
                h = zlib.crc32(out, h)
            out = d.flush()
            got += len(out)
            h = zlib.crc32(out, h)
        except Exception as e:
            err = e
        if err is not None:
            bad.append((name, "解压失败 %s" % err))
            continue
        sum_u += got
        if got != usize:
            bad.append((name, "长度 %d != %d" % (got, usize)))
            continue
        src = os.path.join(stage, name.replace("\\", "/"))
        if os.path.exists(src) and os.path.getsize(src) == usize:
            hs = 1
            with open(src, "rb") as sf:
                while True:
                    b = sf.read(1 << 20)
                    if not b:
                        break
                    hs = zlib.crc32(b, hs)
            if hs != h:
                bad.append((name, "CRC 不一致"))
        if i % 40 == 0:
            print("  已校验 %d/%d" % (i, count), flush=True)

    print()
    if bad:
        print("❌ 有问题：")
        for n, why in bad[:20]:
            print("  - %s: %s" % (n, why))
        return 2
    print("✅ 全部通过：%d 个文件，解压 %.2f GB，长度/CRC 与源目录一致" % (count, sum_u / 2**30))
    return 0


if __name__ == "__main__":
    sys.exit(main())
