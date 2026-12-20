/*
 * ============================================================================
 * AOSP13 X86 Player  ——  Android 13 AOSP on x86_64 PC (Windows Launcher)
 * ----------------------------------------------------------------------------
 * 纯 Win32 / 单文件 / 无第三方依赖。   Pure Win32 C, single file, no deps.
 *
 * 两种引擎 / Two engines:
 *   1) emulator : Android SDK Emulator + AOSP android-33 x86_64 image
 *                 （官方镜像，最稳；AVD Quick Boot 自动保存状态）
 *   2) qemu     : QEMU (WHPX acceleration) + Bliss OS 16 (Android 13, x86_64)
 *                 （桌面级 Android：多窗口 / 任务栏 / 键鼠优化）
 *
 * 结构 / Layout:
 *   [配置]   CONFIG + config.ini 读写
 *   [探测]   FindEmulator / FindAdb / FindQemu(QemuImg)
 *   [进程]   SpawnCapture / RunWaitCapture  —— CreateProcess + 管道异步抓日志
 *   [命令]   BuildEmulatorCmd / BuildQemuCmd —— 完整启动参数
 *   [AVD]    AvdName / PatchAvdConfig
 *   [界面]   WndProc / Layout —— 纯 Win32 控件 + 自适应布局
 *   [动作]   DoStart / DoStop / DoSnapshot / DoWipe / DoSetup / DoAdb
 *
 * 构建 / Build:
 *   gcc -O2 -o AospX86Player.exe src/aosp13_player.c -lcomctl32 -lcomdlg32
 *       -luser32 -lgdi32 -lshell32 -lole32 -lshlwapi
 *       -Wl,--subsystem,windows -Wl,-e,mainCRTStartup
 *
 * 本文件由 AI 生成，仅供学习研究。AI-generated, for educational use only.
 * ============================================================================
 */

#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <strsafe.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <wchar.h>

#define APP_TITLE   L"AOSP13 X86 Player"
#define APP_VER     L"1.0.0"

/* ------------------------------------------------------------------ */
/* 控件 ID                                                             */
/* ------------------------------------------------------------------ */
enum {
    ID_RB_EMU = 1001, ID_RB_QEMU,
    ID_ED_DATA, ID_BTN_DATA,
    ID_CB_IMG, ID_ED_ISO, ID_BTN_ISO,
    ID_CB_CORES, ID_CB_MEM, ID_CB_RES,
    ID_CB_GPU, ID_CB_ACCEL, ID_ED_PORT,
    ID_BTN_START, ID_BTN_STOP,
    ID_BTN_SNAP_SAVE, ID_BTN_SNAP_LOAD,
    ID_BTN_ADB, ID_BTN_WIPE, ID_BTN_SETUP, ID_BTN_OPEN,
    ID_LOG, ID_STATUS, ID_LBL_ISO, ID_LBL_ACCEL, ID_LBL_PORT,
    ID_LBL_IMG, ID_LBL_DATA,
    IDM_EXIT = 2001, IDM_OPENDIR, IDM_OPENCE, IDM_CLEARLOG,
    IDM_START, IDM_STOP, IDM_ADB, IDM_HELP, IDM_ABOUT,
    IDM_AUDIO, IDM_ISOLOAD
};

#define TIMER_PUMP 1

/* ------------------------------------------------------------------ */
/* 配置                                                                */
/* ------------------------------------------------------------------ */
typedef struct {
    int     engine;              /* 0 = emulator, 1 = qemu */
    WCHAR   datadir[MAX_PATH];
    WCHAR   image[128];          /* emulator 系统镜像包名 */
    WCHAR   iso[MAX_PATH];
    WCHAR   disk[MAX_PATH];
    int     cores, mem, width, height, dpi, port, audio, isoBoot;
    WCHAR   gpuEmu[32];
    WCHAR   gpuQemu[32];
    WCHAR   accel[16];
} CONFIG;

static CONFIG g_cfg;

/* ------------------------------------------------------------------ */
/* 全局状态                                                            */
/* ------------------------------------------------------------------ */
static HINSTANCE g_inst;
static HWND  g_main, g_log, g_status;
static HWND  g_rbEmu, g_rbQemu;
static HWND  g_edData, g_btnData;
static HWND  g_cbImg, g_edIso, g_btnIso;
static HWND  g_cbCores, g_cbMem, g_cbRes, g_cbGpu, g_cbAccel, g_edPort;
static HWND  g_btnStart, g_btnStop, g_btnSnapS, g_btnSnapL;
static HWND  g_btnAdb, g_btnWipe, g_btnSetup, g_btnOpen;
static HWND  g_lblData, g_lblImg, g_lblIso, g_lblAccel, g_lblPort;
static HWND  g_lblCores, g_lblMem, g_lblRes, g_lblGpu;

static HBRUSH g_faceBrush, g_whiteBrush;
static HFONT  g_font, g_fontBold;

static PROCESS_INFORMATION g_pi;
static HANDLE g_pipeRead = NULL;
static BOOL   g_running  = FALSE;

static WCHAR g_cmd[4096];    /* 最近一次启动命令行（用于重启/展示） */

/* 系统镜像候选：显示文本 + 包名 */
static const WCHAR* kImgLabel[] = {
    L"Android 13（API 33）· AOSP 纯净版 x86_64",
    L"Android 13（API 33）· AOSP + Google APIs x86_64",
    L"Android 13（API 33）· AOSP ATD 轻量测试版 x86_64",
    L"Android 14（API 34）· AOSP 纯净版 x86_64",
    L"Android 15（API 35）· AOSP 纯净版 x86_64"
};
static const WCHAR* kImgId[] = {
    L"system-images;android-33;default;x86_64",
    L"system-images;android-33;google_apis;x86_64",
    L"system-images;android-33;aosp_atd;x86_64",
    L"system-images;android-34;default;x86_64",
    L"system-images;android-35;default;x86_64"
};
#define IMG_COUNT ((int)(sizeof(kImgLabel)/sizeof(kImgLabel[0])))

static const WCHAR* kResLabel[] = { L"1280 x 800", L"1600 x 900", L"1920 x 1080", L"2560 x 1440", L"1024 x 768" };
static const int    kResW[]     = { 1280, 1600, 1920, 2560, 1024 };
static const int    kResH[]     = { 800,  900,  1080, 1440, 768  };
#define RES_COUNT ((int)(sizeof(kResW)/sizeof(kResW[0])))

static const WCHAR* kGpuEmu[]  = { L"host（硬件加速）", L"auto（自动）", L"swiftshader_indirect（纯软件）" };
static const WCHAR* kGpuEmuId[]= { L"host", L"auto", L"swiftshader_indirect" };

static const WCHAR* kGpuQemu[]  = { L"std（标准 VGA · 兼容最好）", L"virtio-vga（半虚拟化）", L"qxl（2D 加速）", L"vmware（VMware SVGA）" };
static const WCHAR* kGpuQemuId[]= { L"std", L"virtio-vga", L"qxl", L"vmware" };

static const WCHAR* kAccel[]   = { L"whpx（Windows Hypervisor · 推荐）", L"tcg（软件模拟 · 慢）" };
static const WCHAR* kAccelId[] = { L"whpx", L"tcg" };

/* ------------------------------------------------------------------ */
/* 小工具                                                              */
/* ------------------------------------------------------------------ */
static void Log(const WCHAR* fmt, ...)
{
    WCHAR buf[4096];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(buf, 4095, fmt, ap);
    va_end(ap);
    buf[4095] = 0;

    if (!g_log) return;
    int len = GetWindowTextLengthW(g_log);
    if (len > 400000) { SetWindowTextW(g_log, L""); len = 0; }
    SendMessageW(g_log, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)buf);
    SendMessageW(g_log, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
    SendMessageW(g_log, EM_SCROLLCARET, 0, 0);
}

static BOOL FileExists(const WCHAR* p)
{
    if (!p || !p[0]) return FALSE;
    DWORD a = GetFileAttributesW(p);
    return (a != INVALID_FILE_ATTRIBUTES) && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL DirExists(const WCHAR* p)
{
    if (!p || !p[0]) return FALSE;
    DWORD a = GetFileAttributesW(p);
    return (a != INVALID_FILE_ATTRIBUTES) && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void PathJoin(WCHAR* out, size_t cch, const WCHAR* a, const WCHAR* b)
{
    StringCchCopyW(out, cch, a);
    size_t n = wcslen(out);
    if (n && out[n-1] != L'\\' && out[n-1] != L'/') StringCchCatW(out, cch, L"\\");
    StringCchCatW(out, cch, b);
}

static void MakeDirs(const WCHAR* path)
{
    WCHAR tmp[MAX_PATH * 2];
    StringCchCopyW(tmp, MAX_PATH * 2, path);
    for (WCHAR* p = tmp + 3; *p; ++p) {
        if (*p == L'\\') { *p = 0; CreateDirectoryW(tmp, NULL); *p = L'\\'; }
    }
    CreateDirectoryW(tmp, NULL);
}

static void EnsureParentDir(const WCHAR* file)
{
    WCHAR d[MAX_PATH * 2];
    StringCchCopyW(d, MAX_PATH * 2, file);
    WCHAR* p = wcsrchr(d, L'\\');
    if (p) { *p = 0; MakeDirs(d); }
}

static void ExeDir(WCHAR* out, size_t cch)
{
    GetModuleFileNameW(NULL, out, (DWORD)cch);
    WCHAR* p = wcsrchr(out, L'\\');
    if (p) *p = 0;
}

static void GetEnvPath(const WCHAR* var, WCHAR* out, size_t cch)
{
    out[0] = 0;
    GetEnvironmentVariableW(var, out, (DWORD)cch);
}

static void ToWide(const char* s, int n, WCHAR* out, int cch)
{
    if (n <= 0) { out[0] = 0; return; }
    int r = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, n, out, cch - 1);
    if (r <= 0) r = MultiByteToWideChar(CP_ACP, 0, s, n, out, cch - 1);
    if (r < 0) r = 0;
    out[r] = 0;
}

static void ComboFill(HWND cb, const WCHAR** items, int n)
{
    SendMessageW(cb, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < n; ++i) SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)items[i]);
}

static void ComboSelect(HWND cb, const WCHAR* text)
{
    int n = (int)SendMessageW(cb, CB_GETCOUNT, 0, 0);
    for (int i = 0; i < n; ++i) {
        WCHAR b[256];
        SendMessageW(cb, CB_GETLBTEXT, (WPARAM)i, (LPARAM)b);
        if (!_wcsicmp(b, text)) { SendMessageW(cb, CB_SETCURSEL, (WPARAM)i, 0); return; }
    }
    SendMessageW(cb, CB_SETCURSEL, 0, 0);
}

static void ComboText(HWND cb, WCHAR* out, int cch)
{
    int i = (int)SendMessageW(cb, CB_GETCURSEL, 0, 0);
    out[0] = 0;
    if (i >= 0) SendMessageW(cb, CB_GETLBTEXT, (WPARAM)i, (LPARAM)out);
}

/* 写 AVD 的 config.ini：该文件没有 [section]，是纯 key=value（UTF-8/ASCII） */
static BOOL FlatIniSet(const WCHAR* file, const WCHAR* key, const WCHAR* val)
{
    DWORD size = 0;
    char* raw = NULL;
    WCHAR* src = NULL;

    HANDLE h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        size = GetFileSize(h, NULL);
        if (size != INVALID_FILE_SIZE && size < 4 * 1024 * 1024) {
            raw = (char*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 4);
            if (raw) {
                DWORD rd = 0;
                if (!ReadFile(h, raw, size, &rd, NULL)) rd = 0;
                raw[rd] = 0;
                size = rd;
            }
        }
        CloseHandle(h);
    }

    if (raw && size) {
        int wlen = MultiByteToWideChar(CP_UTF8, 0, raw, (int)size, NULL, 0);
        if (wlen > 0) {
            src = (WCHAR*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (wlen + 1) * sizeof(WCHAR));
            if (src) MultiByteToWideChar(CP_UTF8, 0, raw, (int)size, src, wlen);
        }
        HeapFree(GetProcessHeap(), 0, raw);
    }
    if (!src) src = (WCHAR*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(WCHAR) * 4);
    if (!src) return FALSE;

    size_t cap = wcslen(src) * 2 + wcslen(val) + wcslen(key) + 256;
    WCHAR* dst = (WCHAR*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (cap + 8) * sizeof(WCHAR));
    if (!dst) { HeapFree(GetProcessHeap(), 0, src); return FALSE; }

    WCHAR* ctx = NULL;
    WCHAR* line = wcstok_s(src, L"\r\n", &ctx);
    BOOL replaced = FALSE;
    while (line) {
        size_t klen = wcslen(key);
        if (!_wcsnicmp(line, key, klen) && line[klen] == L'=') {
            StringCchPrintfW(dst + wcslen(dst), cap - wcslen(dst), L"%s=%s\r\n", key, val);
            replaced = TRUE;
        } else {
            StringCchCatW(dst, cap, line);
            StringCchCatW(dst, cap, L"\r\n");
        }
        line = wcstok_s(NULL, L"\r\n", &ctx);
    }
    if (!replaced) {
        StringCchPrintfW(dst + wcslen(dst), cap - wcslen(dst), L"%s=%s\r\n", key, val);
    }

    BOOL ok = FALSE;
    int blen = WideCharToMultiByte(CP_UTF8, 0, dst, -1, NULL, 0, NULL, NULL);
    if (blen > 1) {
        char* out = (char*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, blen + 1);
        if (out) {
            WideCharToMultiByte(CP_UTF8, 0, dst, -1, out, blen, NULL, NULL);
            h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD wr = 0;
                WriteFile(h, out, (DWORD)(blen - 1), &wr, NULL);
                CloseHandle(h);
                ok = TRUE;
            }
            HeapFree(GetProcessHeap(), 0, out);
        }
    }
    HeapFree(GetProcessHeap(), 0, src);
    HeapFree(GetProcessHeap(), 0, dst);
    return ok;
}

/* ------------------------------------------------------------------ */
/* 运行时探测                                                          */
/* ------------------------------------------------------------------ */
/* 便携模式：exe 同目录自带 runtime 时，整个数据目录就在 exe 旁边 */
static BOOL IsPortable(void)
{
    WCHAR exe[MAX_PATH * 2], p[MAX_PATH * 2];
    ExeDir(exe, MAX_PATH * 2);
    PathJoin(p, MAX_PATH * 2, exe, L"runtime\\android-sdk\\emulator\\emulator.exe");
    if (FileExists(p)) return TRUE;
    PathJoin(p, MAX_PATH * 2, exe, L"runtime\\qemu\\qemu-system-x86_64.exe");
    return FileExists(p);
}

static void SdkRoot(WCHAR* out, size_t cch)
{
    WCHAR p[MAX_PATH * 2], exe[MAX_PATH * 2];
    PathJoin(p, cch, g_cfg.datadir, L"runtime\\android-sdk");
    if (DirExists(p)) { StringCchCopyW(out, cch, p); return; }
    ExeDir(exe, MAX_PATH * 2);
    PathJoin(p, MAX_PATH * 2, exe, L"runtime\\android-sdk");
    if (DirExists(p)) { StringCchCopyW(out, cch, p); return; }
    StringCchCopyW(out, cch, p);
}

static BOOL FindEmulator(WCHAR* out, size_t cch)
{
    WCHAR sdk[MAX_PATH * 2];
    SdkRoot(sdk, MAX_PATH * 2);
    PathJoin(out, cch, sdk, L"emulator\\emulator.exe");
    if (FileExists(out)) return TRUE;
    GetEnvPath(L"ANDROID_HOME", sdk, MAX_PATH * 2);
    if (sdk[0]) { PathJoin(out, cch, sdk, L"emulator\\emulator.exe"); if (FileExists(out)) return TRUE; }
    return FALSE;
}

static BOOL FindAdb(WCHAR* out, size_t cch)
{
    WCHAR sdk[MAX_PATH * 2];
    SdkRoot(sdk, MAX_PATH * 2);
    PathJoin(out, cch, sdk, L"platform-tools\\adb.exe");
    if (FileExists(out)) return TRUE;
    GetEnvPath(L"ANDROID_HOME", sdk, MAX_PATH * 2);
    if (sdk[0]) { PathJoin(out, cch, sdk, L"platform-tools\\adb.exe"); if (FileExists(out)) return TRUE; }
    return FALSE;
}

static BOOL FindQemuImg(WCHAR* out, size_t cch)
{
    WCHAR p[MAX_PATH * 2];
    PathJoin(p, cch, g_cfg.datadir, L"runtime\\qemu\\qemu-img.exe");
    if (FileExists(p)) { StringCchCopyW(out, cch, p); return TRUE; }
    StringCchCopyW(p, MAX_PATH * 2, L"C:\\Program Files\\qemu\\qemu-img.exe");
    if (FileExists(p)) { StringCchCopyW(out, cch, p); return TRUE; }
    PathJoin(p, cch, g_cfg.datadir, L"runtime\\qemu");
    StringCchCopyW(out, cch, p);
    return FALSE;
}

static BOOL FindQemu(WCHAR* out, size_t cch)
{
    WCHAR p[MAX_PATH * 2];
    PathJoin(p, cch, g_cfg.datadir, L"runtime\\qemu\\qemu-system-x86_64.exe");
    if (FileExists(p)) { StringCchCopyW(out, cch, p); return TRUE; }
    StringCchCopyW(p, cch, L"C:\\Program Files\\qemu\\qemu-system-x86_64.exe");
    if (FileExists(p)) { StringCchCopyW(out, cch, p); return TRUE; }
    return FALSE;
}

/* ------------------------------------------------------------------ */
/* 子进程 + 输出捕获                                                   */
/* ------------------------------------------------------------------ */
static char  g_lineBuf[16384];
static int   g_lineLen = 0;

static void FlushLine(void)
{
    if (g_lineLen <= 0) return;
    WCHAR w[16384];
    ToWide(g_lineBuf, g_lineLen, w, 16384);
    Log(L"%s\r\n", w);
    g_lineLen = 0;
}

static void AppendBytes(const char* p, int n)
{
    for (int i = 0; i < n; ++i) {
        char c = p[i];
        if (c == '\n') { FlushLine(); }
        else if (c == '\r') { /* skip */ }
        else if (g_lineLen < (int)sizeof(g_lineBuf) - 2) { g_lineBuf[g_lineLen++] = c; }
        else { g_lineBuf[g_lineLen] = 0; FlushLine(); }
    }
}

static void DrainPipe(void)
{
    if (!g_pipeRead) return;
    char buf[8192];
    DWORD avail = 0, got = 0;
    while (PeekNamedPipe(g_pipeRead, NULL, 0, NULL, &avail, NULL) && avail > 0) {
        DWORD want = avail > sizeof(buf) ? (DWORD)sizeof(buf) : avail;
        if (!ReadFile(g_pipeRead, buf, want, &got, NULL) || got == 0) break;
        AppendBytes(buf, (int)got);
    }
}

static void CloseChild(void)
{
    if (g_pipeRead) { CloseHandle(g_pipeRead); g_pipeRead = NULL; }
    if (g_pi.hProcess) { CloseHandle(g_pi.hProcess); g_pi.hProcess = NULL; }
    if (g_pi.hThread) { CloseHandle(g_pi.hThread); g_pi.hThread = NULL; }
    g_running = FALSE;
}

static BOOL SpawnCapture(const WCHAR* inner)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return FALSE;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError  = wr;
    si.hStdInput  = NULL;

    WCHAR cl[8192];
    StringCchPrintfW(cl, 8192, L"cmd.exe /C \"%s\"", inner);

    ZeroMemory(&g_pi, sizeof(g_pi));
    BOOL ok = CreateProcessW(NULL, cl, NULL, NULL, TRUE,
                             CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                             NULL, NULL, &si, &g_pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return FALSE; }

    g_pipeRead = rd;
    g_running = TRUE;
    g_lineLen = 0;
    SetTimer(g_main, TIMER_PUMP, 120, NULL);
    return TRUE;
}

/* 同步执行并等待（短命令） */
static DWORD RunWaitCapture(const WCHAR* inner, DWORD timeoutMs)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return (DWORD)-1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr; si.hStdError = wr;

    WCHAR cl[8192];
    StringCchPrintfW(cl, 8192, L"cmd.exe /C \"%s\"", inner);

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));
    BOOL ok = CreateProcessW(NULL, cl, NULL, NULL, TRUE,
                             CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                             NULL, NULL, &si, &pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return (DWORD)-1; }

    DWORD waited = 0, code = 0;
    for (;;) {
        char buf[4096];
        DWORD avail = 0, got = 0;
        while (PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL) && avail > 0) {
            DWORD want = avail > sizeof(buf) ? (DWORD)sizeof(buf) : avail;
            if (!ReadFile(rd, buf, want, &got, NULL) || got == 0) break;
            AppendBytes(buf, (int)got);
        }
        if (WaitForSingleObject(pi.hProcess, 60) == WAIT_OBJECT_0) break;
        waited += 60;
        if (timeoutMs && waited > timeoutMs) { TerminateProcess(pi.hProcess, 1); break; }
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg); DispatchMessageW(&msg);
        }
    }
    /* 收尾 */
    for (;;) {
        char buf[4096]; DWORD got = 0;
        if (!ReadFile(rd, buf, sizeof(buf), &got, NULL) || got == 0) break;
        AppendBytes(buf, (int)got);
    }
    GetExitCodeProcess(pi.hProcess, &code);
    FlushLine();
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(rd);
    return code;
}

/* ------------------------------------------------------------------ */
/* AVD 名称与配置                                                      */
/* ------------------------------------------------------------------ */
static void AvdName(WCHAR* out, size_t cch)
{
    /* system-images;android-33;default;x86_64 -> AOSP13_33_default */
    WCHAR tmp[128];
    StringCchCopyW(tmp, 128, g_cfg.image);
    WCHAR* ctx = NULL;
    WCHAR* p1 = wcstok_s(tmp, L";", &ctx);      /* system-images */
    WCHAR* p2 = ctx ? wcstok_s(NULL, L";", &ctx) : NULL;  /* android-33 */
    WCHAR* p3 = ctx ? wcstok_s(NULL, L";", &ctx) : NULL;  /* default */
    WCHAR api[16] = L"33";
    if (p2) {
        const WCHAR* d = wcsrchr(p2, L'-');
        if (d) StringCchCopyW(api, 16, d + 1);
    }
    if (!p3) p3 = L"default";
    for (WCHAR* q = p3; *q; ++q) if (*q == L' ' || *q == L'-') *q = L'_';
    StringCchPrintfW(out, cch, L"AOSP13_%s_%s", api, p3);
    (void)p1;
}

static void AvdHome(WCHAR* out, size_t cch)
{
    WCHAR up[MAX_PATH];
    GetEnvPath(L"USERPROFILE", up, MAX_PATH);
    PathJoin(out, cch, up, L".android\\avd");
}

static void WriteUtf8File(const WCHAR* file, const WCHAR* text)
{
    int blen = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    if (blen <= 0) return;
    char* out = (char*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, blen + 1);
    if (!out) return;
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out, blen, NULL, NULL);
    HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(h, out, (DWORD)(blen - 1), &wr, NULL);
        CloseHandle(h);
    }
    HeapFree(GetProcessHeap(), 0, out);
}

/* system-images;android-33;default;x86_64  ->  api="33", tag="default" */
static void ParseImage(WCHAR* api, size_t apiCch, WCHAR* tag, size_t tagCch)
{
    WCHAR tmp[128];
    StringCchCopyW(tmp, 128, g_cfg.image);
    StringCchCopyW(api, apiCch, L"33");
    StringCchCopyW(tag, tagCch, L"default");

    WCHAR* ctx = NULL;
    WCHAR* p1 = wcstok_s(tmp, L";", &ctx);
    WCHAR* p2 = ctx ? wcstok_s(NULL, L";", &ctx) : NULL;
    WCHAR* p3 = ctx ? wcstok_s(NULL, L";", &ctx) : NULL;
    if (p2) {
        const WCHAR* d = wcsrchr(p2, L'-');
        if (d) StringCchCopyW(api, apiCch, d + 1);
    }
    if (p3) {
        StringCchCopyW(tag, tagCch, p3);
        for (WCHAR* q = tag; *q; ++q) if (*q == L' ' || *q == L'-') *q = L'_';
    }
    (void)p1;
}

/* 离线创建 AVD：完全不依赖 sdkmanager/avdmanager（不需要 Java） */
static BOOL EnsureAvd(void)
{
    WCHAR avd[64], home[MAX_PATH * 2], avdDir[MAX_PATH * 2], ini[MAX_PATH * 2], cfg[MAX_PATH * 2];
    WCHAR api[16], tag[32], sdk[MAX_PATH * 2], sys[MAX_PATH * 2], sysImg[MAX_PATH * 2];
    WCHAR buf[8192];

    AvdName(avd, 64);
    AvdHome(home, MAX_PATH * 2);
    StringCchPrintfW(avdDir, MAX_PATH * 2, L"%s\\%s.avd", home, avd);
    StringCchPrintfW(ini, MAX_PATH * 2, L"%s\\%s.ini", home, avd);
    StringCchPrintfW(cfg, MAX_PATH * 2, L"%s\\config.ini", avdDir);

    if (DirExists(avdDir) && FileExists(cfg)) return TRUE;

    ParseImage(api, 16, tag, 32);
    SdkRoot(sdk, MAX_PATH * 2);
    StringCchPrintfW(sys, MAX_PATH * 2, L"%s\\system-images\\android-%s\\%s\\x86_64", sdk, api, tag);
    StringCchPrintfW(sysImg, MAX_PATH * 2, L"%s\\system.img", sys);
    if (!FileExists(sysImg)) {
        Log(L"[错误] 未找到系统镜像：%s\\system.img\r\n", sys);
        return FALSE;
    }

    MakeDirs(avdDir);

    StringCchPrintfW(buf, 8192,
        L"avd.ini.encoding=UTF-8\r\npath=%s\r\npath.rel=avd\\%s.avd\r\ntarget=android-%s\r\n",
        avdDir, avd, api);
    WriteUtf8File(ini, buf);

    StringCchPrintfW(buf, 8192,
        L"AvdId=%s\r\n"
        L"avd.ini.encoding=UTF-8\r\n"
        L"abi.type=x86_64\r\n"
        L"hw.cpu.arch=x86_64\r\n"
        L"hw.cpu.ncore=%d\r\n"
        L"hw.ramSize=%d\r\n"
        L"vm.heapSize=256\r\n"
        L"hw.lcd.width=%d\r\n"
        L"hw.lcd.height=%d\r\n"
        L"hw.lcd.density=%d\r\n"
        L"hw.gpu.enabled=yes\r\n"
        L"hw.gpu.mode=%s\r\n"
        L"hw.keyboard=yes\r\n"
        L"hw.mainKeys=no\r\n"
        L"hw.dPad=no\r\n"
        L"hw.trackBall=no\r\n"
        L"hw.audioInput=yes\r\n"
        L"hw.audioOutput=yes\r\n"
        L"hw.camera.back=none\r\n"
        L"hw.camera.front=none\r\n"
        L"hw.sdCard=yes\r\n"
        L"disk.dataPartition.size=8G\r\n"
        L"image.sysdir.1=system-images\\android-%s\\%s\\x86_64\\\r\n"
        L"tag.id=%s\r\n"
        L"tag.display=Default Android System Image\r\n"
        L"PlayStore.enabled=false\r\n"
        L"fastboot.forceColdBoot=no\r\n"
        L"skin.dynamic=yes\r\n",
        avd, g_cfg.cores, g_cfg.mem, g_cfg.width, g_cfg.height, g_cfg.dpi,
        g_cfg.gpuEmu, api, tag, tag);
    WriteUtf8File(cfg, buf);

    Log(L"[信息] 已根据包内镜像离线创建 AVD：%s\r\n", avd);
    Log(L"       %s\r\n", cfg);
    return TRUE;
}

static BOOL PatchAvdConfig(void)
{
    WCHAR avd[64], home[MAX_PATH * 2], dir[MAX_PATH * 2], cfg[MAX_PATH * 2];
    AvdName(avd, 64);
    AvdHome(home, MAX_PATH * 2);
    StringCchPrintfW(dir, MAX_PATH * 2, L"%s\\%s.avd", home, avd);
    if (!DirExists(dir)) return FALSE;
    PathJoin(cfg, MAX_PATH * 2, dir, L"config.ini");
    if (!FileExists(cfg)) return FALSE;

    WCHAR v[64];
    StringCchPrintfW(v, 64, L"%d", g_cfg.width);   FlatIniSet(cfg, L"hw.lcd.width",  v);
    StringCchPrintfW(v, 64, L"%d", g_cfg.height);  FlatIniSet(cfg, L"hw.lcd.height", v);
    StringCchPrintfW(v, 64, L"%d", g_cfg.dpi);     FlatIniSet(cfg, L"hw.lcd.density", v);
    StringCchPrintfW(v, 64, L"%d", g_cfg.mem);     FlatIniSet(cfg, L"hw.ramSize", v);
    StringCchPrintfW(v, 64, L"%d", g_cfg.cores);   FlatIniSet(cfg, L"hw.cpu.ncore", v);
    FlatIniSet(cfg, L"hw.keyboard", L"yes");
    FlatIniSet(cfg, L"hw.gpu.enabled", L"yes");
    FlatIniSet(cfg, L"hw.gpu.mode", g_cfg.gpuEmu);
    FlatIniSet(cfg, L"disk.dataPartition.size", L"8G");
    FlatIniSet(cfg, L"showDeviceFrame", L"no");
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* 命令行构造                                                          */
/* ------------------------------------------------------------------ */
static void BuildEmulatorCmd(WCHAR* out, size_t cch)
{
    WCHAR emu[MAX_PATH * 2], avd[64];
    if (!FindEmulator(emu, MAX_PATH * 2)) { out[0] = 0; return; }
    AvdName(avd, 64);
    StringCchPrintfW(out, cch,
        L"\"%s\" -avd %s -gpu %s -cores %d -memory %d -port 5554 "
        L"-netdelay none -netspeed full -no-boot-anim "
        L"-camera-back none -camera-front none -dns-server 8.8.8.8,1.1.1.1",
        emu, avd, g_cfg.gpuEmu, g_cfg.cores, g_cfg.mem);
}

static void BuildQemuCmd(WCHAR* out, size_t cch)
{
    WCHAR qemu[MAX_PATH * 2];
    if (!FindQemu(qemu, MAX_PATH * 2)) { out[0] = 0; return; }

    WCHAR gpuArg[128];
    if (!_wcsicmp(g_cfg.gpuQemu, L"std"))         StringCchPrintfW(gpuArg, 128, L"-vga std");
    else if (!_wcsicmp(g_cfg.gpuQemu, L"qxl"))    StringCchPrintfW(gpuArg, 128, L"-vga qxl");
    else if (!_wcsicmp(g_cfg.gpuQemu, L"vmware")) StringCchPrintfW(gpuArg, 128, L"-vga vmware");
    else                                          StringCchPrintfW(gpuArg, 128, L"-device virtio-vga");

    WCHAR cdArg[512] = L"";
    const WCHAR* order = L"c";
    if (g_cfg.isoBoot && FileExists(g_cfg.iso)) {
        StringCchPrintfW(cdArg, 512, L"-cdrom \"%s\" ", g_cfg.iso);
        order = L"dc";
    }

    WCHAR audioArg[256] = L"";
    if (g_cfg.audio)
        StringCchCopyW(audioArg, 256, L"-audiodev sdl,id=snd0 -device intel-hda -device hda-duplex,audiodev=snd0");

    StringCchPrintfW(out, cch,
        L"\"%s\" -name \"AOSP13-BlissOS\" -machine q35 -accel %s -cpu max -smp %d -m %d "
        L"-drive file=\"%s\",if=ide,format=qcow2,cache=writeback "
        L"%s-boot order=%s,menu=on %s -display sdl,show-cursor=on "
        L"-netdev user,id=net0,hostfwd=tcp::%d-:5555 -device virtio-net-pci,netdev=net0 "
        L"-device qemu-xhci -device usb-tablet -device usb-kbd "
        L"%s -rtc base=localtime",
        qemu, g_cfg.accel, g_cfg.cores, g_cfg.mem,
        g_cfg.disk, cdArg, order, gpuArg, g_cfg.port, audioArg);
}

/* ------------------------------------------------------------------ */
/* 配置读写（自己的 INI，有 section）                                  */
/* ------------------------------------------------------------------ */
static void ConfigPath(WCHAR* out, size_t cch)
{
    PathJoin(out, cch, g_cfg.datadir, L"config.ini");
}

static int IniGetInt(const WCHAR* sec, const WCHAR* key, int def)
{
    WCHAR p[MAX_PATH * 2];
    ConfigPath(p, MAX_PATH * 2);
    return (int)GetPrivateProfileIntW(sec, key, def, p);
}

static void IniGetStr(const WCHAR* sec, const WCHAR* key, const WCHAR* def, WCHAR* out, int cch)
{
    WCHAR p[MAX_PATH * 2];
    WCHAR d[512];
    ConfigPath(p, MAX_PATH * 2);
    StringCchCopyW(d, 512, def);              /* 默认值单独拷一份，避免 in/out 同址 */
    GetPrivateProfileStringW(sec, key, d, out, cch, p);
}

static void IniSetStr(const WCHAR* sec, const WCHAR* key, const WCHAR* val)
{
    WCHAR p[MAX_PATH * 2];
    ConfigPath(p, MAX_PATH * 2);
    WritePrivateProfileStringW(sec, key, val, p);
}

static void ConfigDefaults(void)
{
    if (IsPortable()) {
        ExeDir(g_cfg.datadir, MAX_PATH);          /* 便携模式：数据就放包内 */
    } else {
        WCHAR local[MAX_PATH];
        GetEnvPath(L"LOCALAPPDATA", local, MAX_PATH);
        if (!local[0]) GetEnvPath(L"USERPROFILE", local, MAX_PATH);
        PathJoin(g_cfg.datadir, MAX_PATH, local, L"AospX86Player");
    }

    g_cfg.engine = 0;
    StringCchCopyW(g_cfg.image, 128, kImgId[0]);
    PathJoin(g_cfg.iso, MAX_PATH, g_cfg.datadir, L"runtime\\images\\BlissOS16-android13-x86_64.iso");
    PathJoin(g_cfg.disk, MAX_PATH, g_cfg.datadir, L"disks\\bliss16.qcow2");
    g_cfg.cores = 4;
    g_cfg.mem = 4096;
    g_cfg.width = 1280; g_cfg.height = 800; g_cfg.dpi = 240;
    g_cfg.port = 5555;
    g_cfg.audio = 1;
    g_cfg.isoBoot = 1;
    StringCchCopyW(g_cfg.gpuEmu, 32, L"host");
    StringCchCopyW(g_cfg.gpuQemu, 32, L"std");
    StringCchCopyW(g_cfg.accel, 16, L"whpx");
}

static void ConfigLoad(void)
{
    ConfigDefaults();
    WCHAR p[MAX_PATH * 2];
    ConfigPath(p, MAX_PATH * 2);
    if (!FileExists(p)) return;

    IniGetStr(L"general", L"datadir", g_cfg.datadir, g_cfg.datadir, MAX_PATH);
    g_cfg.engine = IniGetInt(L"general", L"engine", g_cfg.engine);
    IniGetStr(L"general", L"image", g_cfg.image, g_cfg.image, 128);
    IniGetStr(L"general", L"iso", g_cfg.iso, g_cfg.iso, MAX_PATH);
    IniGetStr(L"general", L"disk", g_cfg.disk, g_cfg.disk, MAX_PATH);
    g_cfg.cores = IniGetInt(L"perf", L"cores", g_cfg.cores);
    g_cfg.mem   = IniGetInt(L"perf", L"mem", g_cfg.mem);
    g_cfg.width = IniGetInt(L"perf", L"width", g_cfg.width);
    g_cfg.height= IniGetInt(L"perf", L"height", g_cfg.height);
    g_cfg.dpi   = IniGetInt(L"perf", L"dpi", g_cfg.dpi);
    IniGetStr(L"perf", L"gpu_emu", g_cfg.gpuEmu, g_cfg.gpuEmu, 32);
    IniGetStr(L"perf", L"gpu_qemu", g_cfg.gpuQemu, g_cfg.gpuQemu, 32);
    IniGetStr(L"perf", L"accel", g_cfg.accel, g_cfg.accel, 16);
    g_cfg.port  = IniGetInt(L"net", L"adb_port", g_cfg.port);
    g_cfg.audio = IniGetInt(L"net", L"audio", g_cfg.audio);
    g_cfg.isoBoot = IniGetInt(L"qemu", L"iso_boot", g_cfg.isoBoot);
}

static void ConfigSave(void)
{
    MakeDirs(g_cfg.datadir);
    WCHAR v[64];
    IniSetStr(L"general", L"datadir", g_cfg.datadir);
    StringCchPrintfW(v, 64, L"%d", g_cfg.engine); IniSetStr(L"general", L"engine", v);
    IniSetStr(L"general", L"image", g_cfg.image);
    IniSetStr(L"general", L"iso", g_cfg.iso);
    IniSetStr(L"general", L"disk", g_cfg.disk);

    StringCchPrintfW(v, 64, L"%d", g_cfg.cores);  IniSetStr(L"perf", L"cores", v);
    StringCchPrintfW(v, 64, L"%d", g_cfg.mem);    IniSetStr(L"perf", L"mem", v);
    StringCchPrintfW(v, 64, L"%d", g_cfg.width);  IniSetStr(L"perf", L"width", v);
    StringCchPrintfW(v, 64, L"%d", g_cfg.height); IniSetStr(L"perf", L"height", v);
    StringCchPrintfW(v, 64, L"%d", g_cfg.dpi);    IniSetStr(L"perf", L"dpi", v);
    IniSetStr(L"perf", L"gpu_emu", g_cfg.gpuEmu);
    IniSetStr(L"perf", L"gpu_qemu", g_cfg.gpuQemu);
    IniSetStr(L"perf", L"accel", g_cfg.accel);

    StringCchPrintfW(v, 64, L"%d", g_cfg.port);   IniSetStr(L"net", L"adb_port", v);
    StringCchPrintfW(v, 64, L"%d", g_cfg.audio);  IniSetStr(L"net", L"audio", v);
    StringCchPrintfW(v, 64, L"%d", g_cfg.isoBoot);IniSetStr(L"qemu", L"iso_boot", v);
}

/* ------------------------------------------------------------------ */
/* 界面                                                                */
/* ------------------------------------------------------------------ */
static HWND MkCtl(const WCHAR* cls, const WCHAR* text, DWORD style, int id)
{
    HWND h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             0, 0, 10, 10, g_main, (HMENU)(INT_PTR)id, g_inst, NULL);
    if (h && g_font) SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);
    return h;
}

static void BuildFonts(void)
{
    g_font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    g_fontBold = CreateFontW(-16, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
}

static void SyncFromUi(void)
{
    WCHAR t[MAX_PATH];
    GetWindowTextW(g_edData, t, MAX_PATH);
    if (t[0]) StringCchCopyW(g_cfg.datadir, MAX_PATH, t);

    g_cfg.engine = (SendMessageW(g_rbEmu, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 0 : 1;

    int i = (int)SendMessageW(g_cbImg, CB_GETCURSEL, 0, 0);
    if (i >= 0 && i < IMG_COUNT) StringCchCopyW(g_cfg.image, 128, kImgId[i]);

    GetWindowTextW(g_edIso, g_cfg.iso, MAX_PATH);

    WCHAR s[64];
    ComboText(g_cbCores, s, 64); g_cfg.cores = _wtoi(s);
    if (g_cfg.cores <= 0) g_cfg.cores = 4;
    ComboText(g_cbMem, s, 64);   g_cfg.mem = _wtoi(s);
    if (g_cfg.mem <= 0) g_cfg.mem = 4096;

    i = (int)SendMessageW(g_cbRes, CB_GETCURSEL, 0, 0);
    if (i >= 0 && i < RES_COUNT) { g_cfg.width = kResW[i]; g_cfg.height = kResH[i]; }
    g_cfg.dpi = (g_cfg.width >= 1920) ? 320 : 240;

    ComboText(g_cbGpu, s, 64);
    if (g_cfg.engine == 0) {
        i = (int)SendMessageW(g_cbGpu, CB_GETCURSEL, 0, 0);
        if (i >= 0 && i < 3) StringCchCopyW(g_cfg.gpuEmu, 32, kGpuEmuId[i]);
    } else {
        i = (int)SendMessageW(g_cbGpu, CB_GETCURSEL, 0, 0);
        if (i >= 0 && i < 4) StringCchCopyW(g_cfg.gpuQemu, 32, kGpuQemuId[i]);
    }

    i = (int)SendMessageW(g_cbAccel, CB_GETCURSEL, 0, 0);
    if (i >= 0 && i < 2) StringCchCopyW(g_cfg.accel, 16, kAccelId[i]);

    GetWindowTextW(g_edPort, s, 64);
    int p = _wtoi(s);
    if (p > 1024 && p < 65535) g_cfg.port = p;
}

static void SyncToUi(void)
{
    WCHAR s[64];
    SetWindowTextW(g_edData, g_cfg.datadir);

    SendMessageW(g_rbEmu, BM_SETCHECK, g_cfg.engine == 0 ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_rbQemu, BM_SETCHECK, g_cfg.engine == 1 ? BST_CHECKED : BST_UNCHECKED, 0);

    for (int i = 0; i < IMG_COUNT; ++i)
        if (!_wcsicmp(kImgId[i], g_cfg.image)) { SendMessageW(g_cbImg, CB_SETCURSEL, i, 0); break; }

    SetWindowTextW(g_edIso, g_cfg.iso);

    StringCchPrintfW(s, 64, L"%d", g_cfg.cores); ComboSelect(g_cbCores, s);
    StringCchPrintfW(s, 64, L"%d", g_cfg.mem);   ComboSelect(g_cbMem, s);

    int ri = 0;
    for (int i = 0; i < RES_COUNT; ++i) if (kResW[i] == g_cfg.width && kResH[i] == g_cfg.height) ri = i;
    SendMessageW(g_cbRes, CB_SETCURSEL, ri, 0);

    if (g_cfg.engine == 0) {
        ComboFill(g_cbGpu, kGpuEmu, 3);
        for (int i = 0; i < 3; ++i) if (!_wcsicmp(kGpuEmuId[i], g_cfg.gpuEmu)) { SendMessageW(g_cbGpu, CB_SETCURSEL, i, 0); break; }
    } else {
        ComboFill(g_cbGpu, kGpuQemu, 4);
        for (int i = 0; i < 4; ++i) if (!_wcsicmp(kGpuQemuId[i], g_cfg.gpuQemu)) { SendMessageW(g_cbGpu, CB_SETCURSEL, i, 0); break; }
    }

    for (int i = 0; i < 2; ++i) if (!_wcsicmp(kAccelId[i], g_cfg.accel)) { SendMessageW(g_cbAccel, CB_SETCURSEL, i, 0); break; }

    StringCchPrintfW(s, 64, L"%d", g_cfg.port);
    SetWindowTextW(g_edPort, s);
}

static void UpdateEnable(void)
{
    int emu = (SendMessageW(g_rbEmu, BM_GETCHECK, 0, 0) == BST_CHECKED);

    ShowWindow(g_cbImg, emu ? SW_SHOW : SW_HIDE);
    ShowWindow(g_lblImg, emu ? SW_SHOW : SW_HIDE);
    ShowWindow(g_edIso, emu ? SW_HIDE : SW_SHOW);
    ShowWindow(g_lblIso, emu ? SW_HIDE : SW_SHOW);
    ShowWindow(g_btnIso, emu ? SW_HIDE : SW_SHOW);
    ShowWindow(g_cbAccel, emu ? SW_HIDE : SW_SHOW);
    ShowWindow(g_lblAccel, emu ? SW_HIDE : SW_SHOW);
    ShowWindow(g_edPort, emu ? SW_HIDE : SW_SHOW);
    ShowWindow(g_lblPort, emu ? SW_HIDE : SW_SHOW);

    EnableWindow(g_btnStart, !g_running);
    EnableWindow(g_btnStop, g_running);
    EnableWindow(g_btnSnapS, !g_running);
    EnableWindow(g_btnSnapL, !g_running);
    EnableWindow(g_btnWipe, !g_running);
    EnableWindow(g_btnSetup, !g_running);
    EnableWindow(g_btnAdb, TRUE);
}

static void RefreshStatus(void)
{
    WCHAR emu[MAX_PATH], adb[MAX_PATH], qemu[MAX_PATH], st[1024];
    BOOL he = FindEmulator(emu, MAX_PATH);
    BOOL ha = FindAdb(adb, MAX_PATH);
    BOOL hq = FindQemu(qemu, MAX_PATH);
    StringCchPrintfW(st, 1024,
        L"运行时：模拟器 %s ｜ ADB %s ｜ QEMU %s      状态：%s",
        he ? L"已安装" : L"未安装",
        ha ? L"已安装" : L"未安装",
        hq ? L"已安装" : L"未安装",
        g_running ? L"运行中" : L"空闲");
    SetWindowTextW(g_status, st);
}

static void Layout(int cx, int cy)
{
    const int M = 14, GAP = 8, ROW = 28;
    int x = M, w = cx - 2 * M;
    int y = 10;

    /* 引擎选择 */
    HWND gb1 = GetDlgItem(g_main, 100);
    if (gb1) MoveWindow(gb1, x, y, w, 64, TRUE);
    MoveWindow(g_rbEmu,  x + 18,  y + 30, 420, 24, TRUE);
    MoveWindow(g_rbQemu, x + 460, y + 30, 420, 24, TRUE);
    y += 64 + GAP;

    /* 参数区 */
    HWND gb2 = GetDlgItem(g_main, 101);
    int gh = 176;
    if (gb2) MoveWindow(gb2, x, y, w, gh, TRUE);

    int left = x + 16, right = x + w - 16;
    int lw = 88, ctl = left + 96;
    int editW = right - ctl - 84;
    if (editW < 200) editW = 200;

    int ry = y + 28;
    MoveWindow(g_lblData, left, ry + 4, lw, 20, TRUE);
    MoveWindow(g_edData,  ctl,  ry, editW, ROW - 4, TRUE);
    MoveWindow(g_btnData, right - 76, ry, 76, ROW - 4, TRUE);
    ry += ROW + 6;

    MoveWindow(g_lblImg, left, ry + 4, lw, 20, TRUE);
    MoveWindow(g_cbImg, ctl,  ry, editW, 200, TRUE);
    MoveWindow(g_lblIso, left, ry + 4, lw, 20, TRUE);
    MoveWindow(g_edIso, ctl,  ry, editW, ROW - 4, TRUE);
    MoveWindow(g_btnIso, right - 76, ry, 76, ROW - 4, TRUE);
    ry += ROW + 8;

    int c1 = left, c2 = left + 96, c3 = left + 230, c4 = left + 326, c5 = left + 520, c6 = left + 620;
    MoveWindow(g_lblCores, c1, ry + 4, 84, 20, TRUE);
    MoveWindow(g_cbCores, c2, ry, 88, 200, TRUE);
    MoveWindow(g_lblMem,   c3, ry + 4, 88, 20, TRUE);
    MoveWindow(g_cbMem,    c4, ry, 110, 200, TRUE);
    MoveWindow(g_lblRes,   c5, ry + 4, 88, 20, TRUE);
    MoveWindow(g_cbRes,    c6, ry, 130, 200, TRUE);
    ry += ROW + 8;

    MoveWindow(g_lblGpu,   left, ry + 4, 88, 20, TRUE);
    MoveWindow(g_cbGpu,    left + 96, ry, 250, 200, TRUE);
    MoveWindow(g_lblAccel, left + 360, ry + 4, 88, 20, TRUE);
    MoveWindow(g_cbAccel,  left + 452, ry, 220, 200, TRUE);
    MoveWindow(g_lblPort,  left + 690, ry + 4, 70, 20, TRUE);
    MoveWindow(g_edPort,   left + 762, ry, 80, ROW - 4, TRUE);
    y += gh + GAP;

    /* 按钮区（两行） */
    const int bh = 32, bg = 8;
    int bx = x, by = y;
    MoveWindow(g_btnStart, bx, by, 150, bh, TRUE); bx += 150 + bg;
    MoveWindow(g_btnStop,  bx, by, 110, bh, TRUE); bx += 110 + bg;
    MoveWindow(g_btnSetup, bx, by, 130, bh, TRUE); bx += 130 + bg;
    MoveWindow(g_btnOpen,  bx, by, 110, bh, TRUE);
    by += bh + 8; bx = x;
    MoveWindow(g_btnAdb,   bx, by, 110, bh, TRUE); bx += 110 + bg;
    MoveWindow(g_btnSnapS, bx, by, 110, bh, TRUE); bx += 110 + bg;
    MoveWindow(g_btnSnapL, bx, by, 110, bh, TRUE); bx += 110 + bg;
    MoveWindow(g_btnWipe,  bx, by, 110, bh, TRUE);
    y = by + bh + 10;

    /* 状态行 */
    MoveWindow(g_status, x, y, w, 20, TRUE);
    y += 24;

    /* 日志 */
    int logh = cy - y - M;
    if (logh < 80) logh = 80;
    MoveWindow(g_log, x, y, w, logh, TRUE);
}

/* ------------------------------------------------------------------ */
/* 动作                                                                */
/* ------------------------------------------------------------------ */
static void ShellOpen(const WCHAR* target)
{
    ShellExecuteW(g_main, L"open", target, NULL, NULL, SW_SHOWNORMAL);
}

static void DoSetup(void)
{
    SyncFromUi(); ConfigSave();
    WCHAR exe[MAX_PATH * 2], dir[MAX_PATH * 2], ps[MAX_PATH * 2], inner[4096];
    ExeDir(exe, MAX_PATH * 2);
    StringCchCopyW(dir, MAX_PATH * 2, exe);
    PathJoin(ps, MAX_PATH * 2, dir, L"setup.ps1");
    if (!FileExists(ps)) {
        Log(L"[错误] 未找到 setup.ps1，请确认它与本程序在同一目录。\r\n");
        MessageBoxW(g_main, L"未找到 setup.ps1，请把它与本程序放在同一目录。",
                    APP_TITLE, MB_ICONERROR);
        return;
    }
    Log(L"\r\n===== 开始安装运行时（引擎：%s）=====\r\n",
        g_cfg.engine == 0 ? L"Android Emulator" : L"QEMU / Bliss OS");
    Log(L"提示：首次安装需下载 1.5 ~ 4 GB 数据，请保持网络畅通。\r\n");

    StringCchPrintfW(inner, 4096,
        L"powershell -NoProfile -ExecutionPolicy Bypass -File \"%s\" -Engine %s -DataRoot \"%s\" -Image \"%s\"",
        ps, g_cfg.engine == 0 ? L"emulator" : L"qemu", g_cfg.datadir, g_cfg.image);

    if (!SpawnCapture(inner)) {
        Log(L"[错误] 无法启动 PowerShell。\r\n");
        return;
    }
    SetWindowTextW(g_main, L"AOSP13 X86 Player — 正在安装运行时…");
    UpdateEnable();
    RefreshStatus();
}

static void DoStart(void)
{
    SyncFromUi();
    ConfigSave();

    if (g_cfg.engine == 0) {
        WCHAR emu[MAX_PATH], avd[64], home[MAX_PATH * 2], dir[MAX_PATH * 2];
        if (!FindEmulator(emu, MAX_PATH)) {
            Log(L"[错误] 未检测到 Android Emulator，请先点“安装运行时”。\r\n");
            MessageBoxW(g_main,
                L"未检测到 Android SDK Emulator。\n\n请先点击“安装运行时”自动下载（约 1.5 GB），"
                L"或在设置里把运行目录指向已有的 SDK。",
                APP_TITLE, MB_ICONWARNING);
            return;
        }
        AvdName(avd, 64);
        AvdHome(home, MAX_PATH * 2);
        StringCchPrintfW(dir, MAX_PATH * 2, L"%s\\%s.avd", home, avd);
        if (!EnsureAvd()) {
            Log(L"[错误] 无法准备虚拟机实例 AVD: %s\r\n", avd);
            MessageBoxW(g_main,
                L"没有可用的系统镜像。\n\n"
                L"如果你用的是“便携离线包”，请确认 runtime\\android-sdk\\system-images 目录完整；\n"
                L"否则请点击“安装运行时”自动下载。",
                APP_TITLE, MB_ICONWARNING);
            return;
        }
        PatchAvdConfig();
        BuildEmulatorCmd(g_cmd, 4096);
    } else {
        WCHAR qimg[MAX_PATH];
        WCHAR qp[MAX_PATH * 2];
        if (!FindQemu(qp, MAX_PATH * 2)) {
            Log(L"[错误] 未检测到 qemu-system-x86_64.exe，请先点“安装运行时”。\r\n");
            MessageBoxW(g_main, L"未检测到 QEMU。\n\n请点击“安装运行时”自动下载安装（约 300 MB）。",
                        APP_TITLE, MB_ICONWARNING);
            return;
        }
        EnsureParentDir(g_cfg.disk);
        if (!FileExists(g_cfg.disk)) {
            if (!FindQemuImg(qimg, MAX_PATH)) {
                Log(L"[错误] 未找到 qemu-img.exe，无法创建磁盘。\r\n");
                return;
            }
            WCHAR inner[2048];
            StringCchPrintfW(inner, 2048, L"\"%s\" create -f qcow2 \"%s\" 48G", qimg, g_cfg.disk);
            Log(L"[信息] 正在创建虚拟磁盘（48 GB 稀疏分配）…\r\n");
            RunWaitCapture(inner, 60000);
        }
        if (g_cfg.isoBoot && !FileExists(g_cfg.iso)) {
            Log(L"[提示] 安装用 ISO 不存在，将直接从磁盘启动：%s\r\n", g_cfg.iso);
        }
        BuildQemuCmd(g_cmd, 4096);
    }

    if (!g_cmd[0]) { Log(L"[错误] 命令行构造失败。\r\n"); return; }

    Log(L"\r\n===== 启动 =====\r\n");
    Log(L"命令：%s\r\n", g_cmd);

    if (!SpawnCapture(g_cmd)) {
        Log(L"[错误] 进程创建失败（%lu）。\r\n", GetLastError());
        MessageBoxW(g_main, L"无法启动虚拟机进程，请查看日志。", APP_TITLE, MB_ICONERROR);
        return;
    }
    SetWindowTextW(g_main, L"AOSP13 X86 Player — 运行中");
    UpdateEnable();
    RefreshStatus();
}

static void DoStop(void)
{
    if (!g_running) return;
    Log(L"\r\n[信息] 正在关闭虚拟机…\r\n");

    if (g_cfg.engine == 0) {
        WCHAR adb[MAX_PATH];
        if (FindAdb(adb, MAX_PATH)) {
            WCHAR inner[1024];
            StringCchPrintfW(inner, 1024, L"\"%s\" -s emulator-5554 emu kill", adb);
            RunWaitCapture(inner, 8000);
            for (int i = 0; i < 40 && g_running; ++i) {
                Sleep(100);
                MSG msg;
                while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
                if (WaitForSingleObject(g_pi.hProcess, 0) == WAIT_OBJECT_0) break;
            }
        }
    }
    if (g_running && g_pi.hProcess) {
        WCHAR inner[512];
        StringCchPrintfW(inner, 512, L"taskkill /PID %lu /T /F", g_pi.dwProcessId);
        RunWaitCapture(inner, 15000);
    }
    DrainPipe();
    CloseChild();
    KillTimer(g_main, TIMER_PUMP);
    SetWindowTextW(g_main, L"AOSP13 X86 Player");
    Log(L"[信息] 已停止。\r\n");
    UpdateEnable();
    RefreshStatus();
}

static void DoAdb(void)
{
    WCHAR adb[MAX_PATH], inner[1024];
    if (!FindAdb(adb, MAX_PATH)) {
        Log(L"[错误] 未找到 adb.exe，请先安装运行时。\r\n");
        return;
    }
    if (g_cfg.engine == 0) {
        StringCchPrintfW(inner, 1024, L"\"%s\" devices", adb);
    } else {
        StringCchPrintfW(inner, 1024, L"\"%s\" connect 127.0.0.1:%d", adb, g_cfg.port);
    }
    Log(L"\r\n[ADB] %s\r\n", inner);
    RunWaitCapture(inner, 20000);
    RefreshStatus();
}

static void DoSnapshot(int save)
{
    WCHAR qimg[MAX_PATH], inner[2048];
    SyncFromUi(); ConfigSave();

    if (g_cfg.engine == 0) {
        Log(L"[提示] 模拟器引擎使用 AVD 快速启动（Quick Boot）自动保存状态，无需手动快照。\r\n");
        return;
    }
    if (g_running) { Log(L"[错误] 请先停止虚拟机再操作快照。\r\n"); return; }
    if (!FileExists(g_cfg.disk)) { Log(L"[错误] 磁盘不存在，请先启动一次。\r\n"); return; }
    if (!FindQemuImg(qimg, MAX_PATH)) { Log(L"[错误] 未找到 qemu-img.exe。\r\n"); return; }

    if (save) StringCchPrintfW(inner, 2048, L"\"%s\" snapshot -c boot_ok \"%s\"", qimg, g_cfg.disk);
    else      StringCchPrintfW(inner, 2048, L"\"%s\" snapshot -a boot_ok \"%s\"", qimg, g_cfg.disk);

    Log(L"\r\n[快照] %s\r\n", save ? L"保存 boot_ok" : L"回滚到 boot_ok");
    RunWaitCapture(inner, 30000);
    StringCchPrintfW(inner, 2048, L"\"%s\" snapshot -l \"%s\"", qimg, g_cfg.disk);
    RunWaitCapture(inner, 30000);
}

static void DoWipe(void)
{
    SyncFromUi(); ConfigSave();
    if (g_running) { Log(L"[错误] 请先停止虚拟机。\r\n"); return; }
    if (MessageBoxW(g_main, L"确定要重置系统吗？\n\n用户数据将被清空，已安装的 App 会全部丢失。",
                    APP_TITLE, MB_ICONWARNING | MB_YESNO) != IDYES) return;

    if (g_cfg.engine == 0) {
        WCHAR avd[64], home[MAX_PATH * 2], dir[MAX_PATH * 2], f[MAX_PATH * 2];
        AvdName(avd, 64);
        AvdHome(home, MAX_PATH * 2);
        StringCchPrintfW(dir, MAX_PATH * 2, L"%s\\%s.avd", home, avd);
        StringCchPrintfW(f, MAX_PATH * 2, L"%s\\userdata-qemu.img", dir); DeleteFileW(f);
        StringCchPrintfW(f, MAX_PATH * 2, L"%s\\cache.img", dir);        DeleteFileW(f);
        StringCchPrintfW(f, MAX_PATH * 2, L"%s\\snapshots", dir);        RemoveDirectoryW(f);
        StringCchPrintfW(f, MAX_PATH * 2, L"%s\\snapshot.lock", dir);    DeleteFileW(f);
        Log(L"[信息] 已清理 AVD 用户数据，下次启动为全新系统。\r\n");
    } else {
        WCHAR qimg[MAX_PATH], inner[2048];
        DeleteFileW(g_cfg.disk);
        if (FindQemuImg(qimg, MAX_PATH)) {
            EnsureParentDir(g_cfg.disk);
            StringCchPrintfW(inner, 2048, L"\"%s\" create -f qcow2 \"%s\" 48G", qimg, g_cfg.disk);
            RunWaitCapture(inner, 60000);
            Log(L"[信息] 已重建空白虚拟磁盘。\r\n");
        }
    }
}

static void ShowAbout(void)
{
    MessageBoxW(g_main,
        APP_VER L"  ·  Android 13 AOSP on x86_64 PC\n\n"
        L"引擎：Android SDK Emulator（AOSP android-33 x86_64） / QEMU + Bliss OS 16\n"
        L"无第三方运行时依赖，单文件绿色便携。\n\n"
        L"本程序由 AI 生成，仅供学习研究；Android 与 AOSP 版权归 Google / 各开源项目所有。",
        L"关于 " APP_TITLE, MB_ICONINFORMATION);
}

static void ShowHelp(void)
{
    WCHAR exe[MAX_PATH * 2], dir[MAX_PATH * 2], rd[MAX_PATH * 2];
    ExeDir(exe, MAX_PATH * 2);
    StringCchCopyW(dir, MAX_PATH * 2, exe);
    PathJoin(rd, MAX_PATH * 2, dir, L"README.md");
    if (FileExists(rd)) ShellOpen(rd);
    else MessageBoxW(g_main, L"未找到 README.md（应位于程序同目录）。", APP_TITLE, MB_ICONINFORMATION);
}

/* ------------------------------------------------------------------ */
/* 窗口过程                                                            */
/* ------------------------------------------------------------------ */
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        g_main = hwnd;
        g_faceBrush  = CreateSolidBrush(GetSysColor(COLOR_3DFACE));
        g_whiteBrush = CreateSolidBrush(RGB(255, 255, 255));
        BuildFonts();

        /* 分组框 */
        HWND gb = CreateWindowExW(0, L"BUTTON", L"  引擎 Engine  ",
                    WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)100, g_inst, NULL);
        SendMessageW(gb, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
        gb = CreateWindowExW(0, L"BUTTON", L"  运行参数 Configuration  ",
                    WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)101, g_inst, NULL);
        SendMessageW(gb, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

        g_rbEmu  = MkCtl(L"BUTTON", L"Android SDK 模拟器（AOSP 官方镜像 · 推荐）", BS_AUTORADIOBUTTON | WS_GROUP, ID_RB_EMU);
        g_rbQemu = MkCtl(L"BUTTON", L"QEMU 裸机（Bliss OS 16 · Android 13 桌面版）", BS_AUTORADIOBUTTON, ID_RB_QEMU);

        g_lblData = MkCtl(L"STATIC", L"运行目录", SS_LEFT, 0);
        g_edData  = MkCtl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, ID_ED_DATA);
        g_btnData = MkCtl(L"BUTTON", L"浏览…", BS_PUSHBUTTON, ID_BTN_DATA);

        g_lblImg = MkCtl(L"STATIC", L"系统镜像", SS_LEFT, ID_LBL_IMG);
        g_cbImg  = MkCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, ID_CB_IMG);
        ComboFill(g_cbImg, kImgLabel, IMG_COUNT);

        g_lblIso = MkCtl(L"STATIC", L"ISO 镜像", SS_LEFT, ID_LBL_ISO);
        g_edIso  = MkCtl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, ID_ED_ISO);
        g_btnIso = MkCtl(L"BUTTON", L"浏览…", BS_PUSHBUTTON, ID_BTN_ISO);

        g_lblCores = MkCtl(L"STATIC", L"CPU 核心", SS_LEFT, 0);
        g_cbCores  = MkCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, ID_CB_CORES);
        { const WCHAR* it[] = { L"2", L"4", L"6", L"8", L"12", L"16" }; ComboFill(g_cbCores, it, 6); }

        g_lblMem = MkCtl(L"STATIC", L"内存 (MB)", SS_LEFT, 0);
        g_cbMem  = MkCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, ID_CB_MEM);
        { const WCHAR* it[] = { L"2048", L"3072", L"4096", L"6144", L"8192", L"12288", L"16384" }; ComboFill(g_cbMem, it, 7); }

        g_lblRes = MkCtl(L"STATIC", L"分辨率", SS_LEFT, 0);
        g_cbRes  = MkCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, ID_CB_RES);
        ComboFill(g_cbRes, kResLabel, RES_COUNT);

        g_lblGpu = MkCtl(L"STATIC", L"显卡", SS_LEFT, 0);
        g_cbGpu  = MkCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, ID_CB_GPU);
        ComboFill(g_cbGpu, kGpuEmu, 3);

        g_lblAccel = MkCtl(L"STATIC", L"加速", SS_LEFT, ID_LBL_ACCEL);
        g_cbAccel  = MkCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, ID_CB_ACCEL);
        ComboFill(g_cbAccel, kAccel, 2);

        g_lblPort = MkCtl(L"STATIC", L"ADB 端口", SS_LEFT, ID_LBL_PORT);
        g_edPort  = MkCtl(L"EDIT", L"5555", WS_BORDER | ES_NUMBER, ID_ED_PORT);

        g_btnStart  = MkCtl(L"BUTTON", L"▶  启动系统", BS_PUSHBUTTON, ID_BTN_START);
        g_btnStop   = MkCtl(L"BUTTON", L"■  停止", BS_PUSHBUTTON, ID_BTN_STOP);
        g_btnSnapS  = MkCtl(L"BUTTON", L"保存快照", BS_PUSHBUTTON, ID_BTN_SNAP_SAVE);
        g_btnSnapL  = MkCtl(L"BUTTON", L"回滚快照", BS_PUSHBUTTON, ID_BTN_SNAP_LOAD);
        g_btnAdb    = MkCtl(L"BUTTON", L"ADB 连接", BS_PUSHBUTTON, ID_BTN_ADB);
        g_btnWipe   = MkCtl(L"BUTTON", L"重置系统", BS_PUSHBUTTON, ID_BTN_WIPE);
        g_btnSetup  = MkCtl(L"BUTTON", L"安装运行时", BS_PUSHBUTTON, ID_BTN_SETUP);
        g_btnOpen   = MkCtl(L"BUTTON", L"打开目录", BS_PUSHBUTTON, ID_BTN_OPEN);

        g_status = MkCtl(L"STATIC", L"", SS_LEFT, ID_STATUS);
        if (g_fontBold) SendMessageW(g_status, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

        g_log = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                    WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                    0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_LOG, g_inst, NULL);
        SendMessageW(g_log, WM_SETFONT, (WPARAM)g_font, TRUE);
        SendMessageW(g_log, EM_SETLIMITTEXT, 0x7FFFFFF0, 0);

        ConfigLoad();
        SyncToUi();
        UpdateEnable();
        RefreshStatus();
        Layout(1000, 720);

        Log(L"AOSP13 X86 Player " APP_VER L"  —  Android 13 AOSP on x86_64 PC\r\n");
        Log(L"运行目录：%s%s\r\n", g_cfg.datadir, IsPortable() ? L"（便携模式：使用包内运行时）" : L"");
        Log(L"使用方式：1) 点“安装运行时”下载引擎与镜像  2) 点“启动系统”。\r\n");
        Log(L"提示：QEMU 引擎需要开启 Windows 的「虚拟机平台 / Hypervisor Platform」以启用 WHPX 加速。\r\n\r\n");
        return 0;
    }

    case WM_SIZE:
        if (g_log) Layout(LOWORD(lp), HIWORD(lp));
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize.x = 1000;
        mm->ptMinTrackSize.y = 700;
        return 0;
    }

    case WM_ERASEBKGND: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect((HDC)wp, &rc, g_faceBrush);
        return 1;
    }

    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        HWND who = (HWND)lp;
        if (who == g_log) {
            SetBkColor(dc, RGB(255, 255, 255));
            return (LRESULT)g_whiteBrush;
        }
        SetBkMode(dc, TRANSPARENT);
        return (LRESULT)g_faceBrush;
    }

    case WM_TIMER:
        if (wp == TIMER_PUMP) {
            DrainPipe();
            if (g_running && g_pi.hProcess &&
                WaitForSingleObject(g_pi.hProcess, 0) == WAIT_OBJECT_0) {
                DrainPipe();
                FlushLine();
                DWORD code = 0;
                GetExitCodeProcess(g_pi.hProcess, &code);
                KillTimer(g_main, TIMER_PUMP);
                CloseChild();
                Log(L"[信息] 进程已退出（退出码 %lu）。\r\n", code);
                SetWindowTextW(g_main, L"AOSP13 X86 Player");
                UpdateEnable();
                RefreshStatus();
            }
        }
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);

        if (id == ID_RB_EMU || id == ID_RB_QEMU) {
            if (code == BN_CLICKED) {
                g_cfg.engine = (id == ID_RB_EMU) ? 0 : 1;
                SyncToUi();
                UpdateEnable();
                ConfigSave();
            }
            return 0;
        }
        if (id == ID_BTN_DATA && code == BN_CLICKED) {
            BROWSEINFOW bi;
            ZeroMemory(&bi, sizeof(bi));
            bi.hwndOwner = hwnd;
            bi.lpszTitle = L"选择运行目录（存放引擎、镜像与虚拟磁盘）";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
            if (pidl) {
                WCHAR path[MAX_PATH];
                if (SHGetPathFromIDListW(pidl, path)) {
                    WCHAR oldData[MAX_PATH];
                    StringCchCopyW(oldData, MAX_PATH, g_cfg.datadir);
                    SetWindowTextW(g_edData, path);
                    SyncFromUi();
                    if (_wcsicmp(oldData, g_cfg.datadir)) {
                        PathJoin(g_cfg.iso, MAX_PATH, g_cfg.datadir,
                                 L"runtime\\images\\BlissOS16-android13-x86_64.iso");
                        PathJoin(g_cfg.disk, MAX_PATH, g_cfg.datadir, L"disks\\bliss16.qcow2");
                        SyncToUi();
                        Log(L"[设置] 运行目录已切换：%s\r\n", g_cfg.datadir);
                        Log(L"[设置] 镜像：%s\r\n[设置] 磁盘：%s\r\n", g_cfg.iso, g_cfg.disk);
                    }
                    ConfigSave();
                    RefreshStatus();
                }
                CoTaskMemFree(pidl);
            }
            return 0;
        }
        if (id == ID_BTN_ISO && code == BN_CLICKED) {
            OPENFILENAMEW ofn;
            ZeroMemory(&ofn, sizeof(ofn));
            WCHAR file[MAX_PATH] = L"";
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFilter = L"Android 镜像 (*.iso;*.img)\0*.iso;*.img\0所有文件 (*.*)\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (GetOpenFileNameW(&ofn)) SetWindowTextW(g_edIso, file);
            return 0;
        }

        switch (id) {
        case ID_BTN_START: if (code == BN_CLICKED) DoStart(); break;
        case ID_BTN_STOP:  if (code == BN_CLICKED) DoStop();  break;
        case ID_BTN_SNAP_SAVE: if (code == BN_CLICKED) DoSnapshot(1); break;
        case ID_BTN_SNAP_LOAD: if (code == BN_CLICKED) DoSnapshot(0); break;
        case ID_BTN_ADB:   if (code == BN_CLICKED) DoAdb();   break;
        case ID_BTN_WIPE:  if (code == BN_CLICKED) DoWipe();  break;
        case ID_BTN_SETUP: if (code == BN_CLICKED) DoSetup(); break;
        case ID_BTN_OPEN:  if (code == BN_CLICKED) { MakeDirs(g_cfg.datadir); ShellOpen(g_cfg.datadir); } break;

        case IDM_EXIT:     PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
        case IDM_OPENDIR:  MakeDirs(g_cfg.datadir); ShellOpen(g_cfg.datadir); break;
        case IDM_OPENCE: {
            WCHAR p[MAX_PATH * 2];
            ConfigSave();
            ConfigPath(p, MAX_PATH * 2);
            ShellOpen(p);
            break;
        }
        case IDM_CLEARLOG: SetWindowTextW(g_log, L""); break;
        case IDM_ISOLOAD:
            g_cfg.isoBoot = g_cfg.isoBoot ? 0 : 1;
            CheckMenuItem(GetMenu(hwnd), IDM_ISOLOAD, MF_BYCOMMAND | (g_cfg.isoBoot ? MF_CHECKED : MF_UNCHECKED));
            ConfigSave();
            Log(L"[设置] 从 ISO 引导：%s\r\n", g_cfg.isoBoot ? L"开" : L"关");
            break;
        case IDM_AUDIO:
            g_cfg.audio = g_cfg.audio ? 0 : 1;
            CheckMenuItem(GetMenu(hwnd), IDM_AUDIO, MF_BYCOMMAND | (g_cfg.audio ? MF_CHECKED : MF_UNCHECKED));
            ConfigSave();
            Log(L"[设置] 音频：%s\r\n", g_cfg.audio ? L"开" : L"关");
            break;
        case IDM_START:    DoStart(); break;
        case IDM_STOP:     DoStop();  break;
        case IDM_ADB:      DoAdb();   break;
        case IDM_HELP:     ShowHelp(); break;
        case IDM_ABOUT:    ShowAbout(); break;
        default: break;
        }
        return 0;
    }

    case WM_CLOSE:
        if (g_running) {
            if (MessageBoxW(hwnd, L"虚拟机正在运行，确定要退出吗？\n\n（会强制关闭虚拟机）",
                            APP_TITLE, MB_ICONQUESTION | MB_YESNO) != IDYES)
                return 0;
            DoStop();
        }
        SyncFromUi();
        ConfigSave();
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (g_font) DeleteObject(g_font);
        if (g_fontBold) DeleteObject(g_fontBold);
        if (g_faceBrush) DeleteObject(g_faceBrush);
        if (g_whiteBrush) DeleteObject(g_whiteBrush);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ------------------------------------------------------------------ */
/* 入口                                                                */
/* ------------------------------------------------------------------ */
int main(void)
{
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    SetProcessDPIAware();
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ConfigLoad();   /* 菜单状态需要配置，必须在建窗之前 */
    {
        WCHAR sdkEnv[MAX_PATH * 2];
        SdkRoot(sdkEnv, MAX_PATH * 2);
        if (DirExists(sdkEnv)) {
            SetEnvironmentVariableW(L"ANDROID_SDK_ROOT", sdkEnv);
            SetEnvironmentVariableW(L"ANDROID_HOME", sdkEnv);
        }
    }

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wc.lpszClassName = L"AOSP13X86PlayerWnd";
    wc.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    g_inst = wc.hInstance;
    if (!RegisterClassExW(&wc)) {
        MessageBoxW(NULL, L"窗口类注册失败", APP_TITLE, MB_ICONERROR);
        return 1;
    }

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName,
        L"AOSP13 X86 Player — Android 13 AOSP on x86_64",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1020, 760,
        NULL, NULL, wc.hInstance, NULL);
    if (!hwnd) {
        MessageBoxW(NULL, L"窗口创建失败", APP_TITLE, MB_ICONERROR);
        return 1;
    }

    /* 菜单 */
    HMENU bar = CreateMenu();
    HMENU mFile = CreatePopupMenu();
    AppendMenuW(mFile, MF_STRING, IDM_OPENDIR, L"打开运行目录(&D)");
    AppendMenuW(mFile, MF_STRING, IDM_OPENCE, L"打开配置文件(&C)");
    AppendMenuW(mFile, MF_SEPARATOR, 0, NULL);
    AppendMenuW(mFile, MF_STRING, IDM_EXIT, L"退出(&X)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mFile, L"文件(&F)");

    HMENU mRun = CreatePopupMenu();
    AppendMenuW(mRun, MF_STRING, IDM_START, L"启动系统(&S)\tCtrl+R");
    AppendMenuW(mRun, MF_STRING, IDM_STOP, L"停止(&T)");
    AppendMenuW(mRun, MF_STRING, IDM_ADB, L"ADB 连接(&A)");
    AppendMenuW(mRun, MF_SEPARATOR, 0, NULL);
    AppendMenuW(mRun, MF_STRING | (g_cfg.isoBoot ? MF_CHECKED : 0), IDM_ISOLOAD,
                L"从 ISO 引导（安装模式）(&I)");
    AppendMenuW(mRun, MF_STRING | (g_cfg.audio ? MF_CHECKED : 0), IDM_AUDIO,
                L"启用音频（仅 QEMU）(&U)");
    AppendMenuW(mRun, MF_SEPARATOR, 0, NULL);
    AppendMenuW(mRun, MF_STRING, IDM_CLEARLOG, L"清空日志(&L)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mRun, L"运行(&R)");

    HMENU mHelp = CreatePopupMenu();
    AppendMenuW(mHelp, MF_STRING, IDM_HELP, L"使用说明(&H)");
    AppendMenuW(mHelp, MF_STRING, IDM_ABOUT, L"关于(&A)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mHelp, L"帮助(&H)");

    SetMenu(hwnd, bar);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == 'R' &&
            (GetKeyState(VK_CONTROL) & 0x8000)) {
            if (g_main) PostMessageW(g_main, WM_COMMAND, IDM_START, 0);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}
