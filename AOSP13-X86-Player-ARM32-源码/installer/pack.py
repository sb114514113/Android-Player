#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
把 stage 目录打成安装程序的 payload，并拼到 stub.exe 后面。
Pack the staged install tree into a zlib payload appended to stub.exe.

用法 / Usage:
    python3 pack.py <stage_dir> <stub.exe> <out_setup.exe> [level]

布局 / Layout:
    [stub] [HDR][ENT*n][每个文件一个 zlib 流] [FTR 32B]
"""
import os
import struct
import sys
import time
import zlib

HDR_FMT = "<8sIIQQ"          # magic, count, reserved, total, dataOff
ENT_SIZE = 260 + 8 + 8 + 8   # name(260 utf8) + usize + csize + off
FTR_FMT = "<8sQQQ"           # magic, payOff, paySize, reserved


def main():
    if len(sys.argv) < 4:
        print(__doc__)
        return 1
    stage, stub_path, out_path = sys.argv[1], sys.argv[2], sys.argv[3]
    level = int(sys.argv[4]) if len(sys.argv) > 4 else 6

    files = []
    for root, dirs, fs in os.walk(stage):
        for f in fs:
            p = os.path.join(root, f)
            rel = os.path.relpath(p, stage).replace("/", "\\")
            raw = rel.encode("utf-8")
            if len(raw) >= 260:
                print("路径过长，跳过：", rel)
                continue
            files.append((rel, p))
    files.sort(key=lambda x: x[0].lower())

    stub = open(stub_path, "rb").read()
    pay_off = len(stub)

    data_off = 32 + len(files) * ENT_SIZE
    tmp = out_path + ".payload"
    ents = []
    total_u = total_c = 0
    t0 = time.time()

    with open(tmp, "wb") as pf:
        pf.write(b"\0" * data_off)          # 先占位，最后回填
        off = data_off
        for n, (rel, path) in enumerate(files, 1):
            co = zlib.compressobj(level)
            usize = csize = 0
            with open(path, "rb") as f:
                while True:
                    chunk = f.read(1 << 20)
                    if not chunk:
                        break
                    usize += len(chunk)
                    out = co.compress(chunk)
                    if out:
                        pf.write(out)
                        csize += len(out)
            out = co.flush()
            pf.write(out)
            csize += len(out)

            ents.append((rel, usize, csize, off))
            off += csize
            total_u += usize
            total_c += csize

            if n % 25 == 0 or usize > 100 << 20:
                print("  %4d/%-4d %-70s %8.1fMB -> %7.1fMB  %5.0fs" % (
                    n, len(files), rel, usize / 2**20, csize / 2**20, time.time() - t0), flush=True)

        # 回填头部
        pf.seek(0)
        pf.write(struct.pack(HDR_FMT, b"AOSPIN01", len(files), 0, total_u, data_off))
        for rel, usize, csize, off in ents:
            pf.write(struct.pack("<260sQQQ", rel.encode("utf-8"), usize, csize, off))

    with open(out_path, "wb") as f:
        f.write(stub)
        with open(tmp, "rb") as pf:
            while True:
                b = pf.read(1 << 20)
                if not b:
                    break
                f.write(b)
        pay_size = os.path.getsize(tmp)
        f.write(struct.pack(FTR_FMT, b"AOSPFTR1", pay_off, pay_size, 0))
    os.remove(tmp)

    total_out = os.path.getsize(out_path)
    print()
    print("文件数      : %d" % len(files))
    print("原始总计    : %.2f GB" % (total_u / 2**30))
    print("压缩后总计  : %.2f GB（比率 %.2f:1）" % (total_c / 2**30, total_u / max(total_c, 1)))
    print("安装程序大小: %.2f GB (%d 字节)" % (total_out / 2**30, total_out))
    print("payload 偏移: %d，大小 %d" % (pay_off, pay_size))
    print("耗时        : %.0f 秒" % (time.time() - t0))
    if total_out > 2 * 2**30:
        print("⚠ 超过 2 GiB，单文件无法通过 CDN 直链交付")
    return 0


if __name__ == "__main__":
    sys.exit(main())
