#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
资源生成器：为 AospX86Player.exe 生成
  - assets/app.ico       （256x256 PNG 压缩图标，供快捷方式/Explorer 使用）
  - build/resources.res  （RT_ICON + RT_GROUP_ICON + RT_MANIFEST，嵌入 PE）
纯 Python 标准库实现，无第三方依赖。
"""
import os, struct, zlib, math

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_ASSETS = os.path.join(ROOT, "assets")
OUT_BUILD = os.path.join(ROOT, "build")
S = 512          # 超采样画布
FINAL = 256      # 最终图标尺寸


def blend(px, w, h, x, y, rgb, a):
    if a <= 0:
        return
    if x < 0 or y < 0 or x >= w or y >= h:
        return
    a = min(1.0, a)
    i = (y * w + x) * 4
    dr, dg, db, da = px[i], px[i + 1], px[i + 2], px[i + 3]
    na = a + da / 255.0 * (1 - a)
    if na <= 0:
        return
    px[i]     = int((rgb[0] * a + dr * da / 255.0 * (1 - a)) / na)
    px[i + 1] = int((rgb[1] * a + dg * da / 255.0 * (1 - a)) / na)
    px[i + 2] = int((rgb[2] * a + db * da / 255.0 * (1 - a)) / na)
    px[i + 3] = int(na * 255)


def rounded_rect(px, w, h, x0, y0, x1, y1, r, rgb, alpha=1.0):
    for y in range(int(y0) - 1, int(y1) + 1):
        for x in range(int(x0) - 1, int(x1) + 1):
            cx = min(max(x, x0 + r), x1 - r)
            cy = min(max(y, y0 + r), y1 - r)
            d = math.hypot(x - cx, y - cy)
            cov = min(1.0, max(0.0, r - d + 0.5))
            if x0 - 1 <= x <= x1 + 1 and y0 - 1 <= y <= y1 + 1:
                # 内部区域全覆盖
                if x0 + r <= x <= x1 - r or y0 + r <= y <= y1 - r:
                    if x0 - 0.5 <= x <= x1 + 0.5 and y0 - 0.5 <= y <= y1 + 0.5:
                        cov = 1.0 if (x0 + 0.5 <= x <= x1 - 0.5 and y0 + 0.5 <= y <= y1 - 0.5) else max(cov, 0.5)
                blend(px, w, h, x, y, rgb, cov * alpha)


def circle(px, w, h, cx, cy, rad, rgb, alpha=1.0):
    for y in range(int(cy - rad) - 1, int(cy + rad) + 2):
        for x in range(int(cx - rad) - 1, int(cx + rad) + 2):
            d = math.hypot(x - cx, y - cy)
            cov = min(1.0, max(0.0, rad - d + 0.5))
            if cov > 0:
                blend(px, w, h, x, y, rgb, cov * alpha)


def draw_icon():
    w = h = S
    px = bytearray(w * h * 4)

    # 背板：深绿黑圆角方圆
    rounded_rect(px, w, h, 24, 24, w - 24, h - 24, 110, (14, 21, 18), 1.0)
    # 内发光描边
    rounded_rect(px, w, h, 24, 24, w - 24, h - 24, 110, (61, 220, 132), 0.0)

    # 机器人头部（半圆 + 方下巴）
    cx, cy = w / 2, h / 2 + 18
    R = 96
    # 头
    for y in range(int(cy - R) - 2, int(cy + 62)):
        for x in range(int(cx - R) - 2, int(cx + R) + 2):
            cov = 0.0
            if y <= cy:
                d = math.hypot(x - cx, y - cy)
                cov = min(1.0, max(0.0, R - d + 0.5))
            else:
                if abs(x - cx) <= R:
                    cov = min(1.0, max(0.0, min(R - abs(x - cx), cy + 58 - y) + 0.5))
            if cov > 0:
                blend(px, w, h, x, y, (61, 220, 132), cov)

    # 天线
    for (dx, base_x) in ((-1, cx - 40), (1, cx + 40)):
        x0, y0 = base_x, cy - R + 6
        x1, y1 = base_x + dx * 34, cy - R - 46
        steps = 90
        for i in range(steps + 1):
            t = i / steps
            xx = x0 + (x1 - x0) * t
            yy = y0 + (y1 - y0) * t
            circle(px, w, h, xx, yy, 7, (61, 220, 132), 1.0)
        circle(px, w, h, x1, y1, 13, (61, 220, 132), 1.0)

    # 眼睛
    circle(px, w, h, cx - 38, cy - 24, 15, (14, 21, 18), 1.0)
    circle(px, w, h, cx + 38, cy - 24, 15, (14, 21, 18), 1.0)

    # 底部 "13" 竖条装饰 -> 三道横线
    for i, yy in enumerate((cy + 78, cy + 96, cy + 114)):
        ln = (56, 84, 40)[i]
        rounded_rect(px, w, h, cx - ln / 2, yy, cx + ln / 2, yy + 9, 4.5,
                     (61, 220, 132), 0.85)

    # 下采样到 256
    f = S // FINAL
    out = bytearray(FINAL * FINAL * 4)
    for y in range(FINAL):
        for x in range(FINAL):
            r = g = b = a = 0
            for dy in range(f):
                for dx in range(f):
                    i = ((y * f + dy) * S + (x * f + dx)) * 4
                    r += px[i]; g += px[i + 1]; b += px[i + 2]; a += px[i + 3]
            n = f * f
            o = (y * FINAL + x) * 4
            out[o] = r // n; out[o + 1] = g // n; out[o + 2] = b // n; out[o + 3] = a // n
    return bytes(out)


def png_encode(rgba, w, h):
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        raw += rgba[y * w * 4:(y + 1) * w * 4]

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    sig = b"\x89PNG\r\n\x1a\n"
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    return sig + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")


MANIFEST = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity type="win32" name="AOSP13.X86.Player" version="1.0.0.0" processorArchitecture="amd64"/>
  <description>AOSP13 X86 Player</description>
  <dependency>
    <dependentAssembly>
      <assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls" version="6.0.0.0"
        processorArchitecture="*" publicKeyToken="6595b64144ccf1df" language="*"/>
    </dependentAssembly>
  </dependency>
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">
    <security>
      <requestedPrivileges>
        <requestedExecutionLevel level="asInvoker" uiAccess="false"/>
      </requestedPrivileges>
    </security>
  </trustInfo>
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true</dpiAware>
      <longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware>
    </windowsSettings>
  </application>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application>
      <supportedOS Id="{e2011457-1546-43c5-a5fe-008deee3d3f0}"/>
      <supportedOS Id="{35138b9a-5d96-4fbd-8e2d-a2440225f93a}"/>
      <supportedOS Id="{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}"/>
      <supportedOS Id="{1f676c76-80e1-4239-95bb-83d0f6d0da78}"/>
      <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>
    </application>
  </compatibility>
</assembly>
""".encode("utf-8")


def res_entry(rtype, rname, data, lang=0x0409):
    """构造 .res 单项：rtype/rname 为序号或字符串"""
    def field(v):
        if isinstance(v, int):
            return struct.pack("<HH", 0xFFFF, v)
        s = (v + "\0").encode("utf-16-le")
        return s

    t = field(rtype)
    n = field(rname)

    body = bytearray()
    body += t
    body += n
    # 对齐到 DWORD
    pad = (-len(body)) % 4
    body += b"\0" * pad
    body += struct.pack("<IHHII", 0, 0x0030, lang, 0, 0)   # DataVersion, MemFlags, Lang, Version, Char
    header_size = 8 + len(body)
    while header_size % 4:
        body += b"\0"
        header_size += 1

    out = bytearray()
    out += struct.pack("<I", len(data))
    out += struct.pack("<I", header_size)
    out += body
    out += data
    while len(out) % 4:
        out += b"\0"
    return bytes(out)


def main():
    os.makedirs(OUT_ASSETS, exist_ok=True)
    os.makedirs(OUT_BUILD, exist_ok=True)

    rgba = draw_icon()
    png = png_encode(rgba, FINAL, FINAL)

    ico = bytearray()
    ico += struct.pack("<HHH", 0, 1, 1)
    ico += struct.pack("<BBBBHHII", 0, 0, 0, 0, 1, 32, len(png), 22)
    ico += png
    with open(os.path.join(OUT_ASSETS, "app.ico"), "wb") as f:
        f.write(ico)

    grp = struct.pack("<HHH", 0, 1, 1)
    grp += struct.pack("<BBBBHHIH", 0, 0, 0, 0, 1, 32, len(png), 1)

    res = bytearray(struct.pack("<II", 0, 32) + b"\0" * 24)  # 32 字节空资源头
    res += res_entry(3, 1, png)          # RT_ICON
    res += res_entry(14, 1, grp)         # RT_GROUP_ICON
    res += res_entry(24, 1, MANIFEST)    # RT_MANIFEST
    with open(os.path.join(OUT_BUILD, "resources.res"), "wb") as f:
        f.write(res)

    print("icon png bytes:", len(png))
    print("res bytes:", len(res))


if __name__ == "__main__":
    main()
