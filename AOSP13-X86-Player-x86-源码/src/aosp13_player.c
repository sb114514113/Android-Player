/*
 * ============================================================================
 * AOSP13 X86 Player  ——  Android 13 / 14 / 15 AOSP on x86_64 PC (Windows)
 * ----------------------------------------------------------------------------
 * 纯 Win32 / 单文件 / 无第三方依赖。   Pure Win32 C, single file, no deps.
 *
 * 核心模型：实例（Instance）= 一个分区，一套系统，一份数据
 * Core model: an INSTANCE == one partition, one system image, one data set.
 *
 *   <运行目录>\instances\AOSP13_<实例名>.avd\    ← 该实例的整套文件
 *        config.ini          该实例自己的硬件参数
 *        userdata-qemu.img   该实例自己的用户数据（App / 设置 / 文件）
 *        cache.img           该实例自己的缓存
 *        snapshots\          该实例自己的快速启动快照
 *        *.ini (同级)        指向该实例目录
 *
 *   实例登记表：<运行目录>\instances.ini
 *        [实例名]  image=... cores=... mem=... width=... height=... gpu=...
 *
 *   → 多个实例 = 多个互相隔离的“安卓分区”，可各自装不同的系统版本、
 *     各装各的 App，互不覆盖；删掉一个实例不影响其它实例。
 *
 *   Android Emulator 通过 ANDROID_AVD_HOME 指向 <运行目录>\instances，
 *   因此 AVD 不再散落在 %USERPROFILE%\.android\avd，整个文件夹可整体搬走。
 *
 * 结构 / Layout:
 *   [实例]   ScanImages / LoadInstances / CreateInstance / EnsureAvdOf
 *   [探测]   FindEmulator / FindAdb / SdkRoot / IsPortable
 *   [进程]   SpawnCapture / RunWaitCapture  —— CreateProcess + 管道异步抓日志
 *   [命令]   BuildCmd —— 完整启动参数
 *   [界面]   WndProc / Layout / 新建实例对话框（纯 Win32，无资源文件）
 *   [动作]   DoStart / DoStop / DoWipe / DoAdb / DoNewInstance / DoDelInstance
 *
 * 构建 / Build:
 *   gcc -O2 -o AospX86Player.exe src/aosp13_player.c -lcomctl32 -lcomdlg32
 *       -luser32 -lgdi32 -lshell32 -lole32 -lshlwapi
 *       -Wl,--subsystem,windows -Wl,-e,mainCRTStartup
 *
 * 变更 / Changelog:
 *   v1.3.0  实例模式：去掉写死的“系统镜像”候选表，改为扫描磁盘真实镜像；
 *           新增「新建实例 / 删除实例」，每个实例独占 AVD 目录、userdata、
 *           快照与硬件参数；AVD 根改到 <运行目录>\instances（真便携）。
 *   v1.1.2  彻底移除联网下载（下载运行时按钮 + setup.ps1）。
 *   v1.1.0  移除 QEMU 引擎，只保留 Android SDK Emulator 单引擎。
 *   v1.0.0  双引擎首版（emulator + QEMU）。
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
#include <string.h>
#include <wchar.h>

#define APP_TITLE   L"AOSP13 X86 Player"
#define APP_VER     L"1.3.1"
#define EMU_PORT    5554
#define MAX_INST    64

/* ------------------------------------------------------------------ */
/* 控件 ID                                                             */
/* ------------------------------------------------------------------ */
enum {
    ID_ED_DATA = 1001, ID_BTN_DATA,
    ID_CB_INST, ID_BTN_NEW, ID_BTN_DEL,
    ID_CB_CORES, ID_CB_MEM, ID_CB_RES, ID_CB_GPU,
    ID_BTN_START, ID_BTN_STOP,
    ID_BTN_ADB, ID_BTN_WIPE, ID_BTN_OPEN,
    ID_CHK_WRITABLE, ID_CHK_QUICK, ID_BTN_ARM, ID_BTN_ARM_OFF,
    ID_LOG, ID_STATUS,
    IDM_EXIT = 2001, IDM_OPENDIR, IDM_OPENCE, IDM_CLEARLOG,
    IDM_START, IDM_STOP, IDM_ADB, IDM_HELP, IDM_ABOUT,
    IDM_NEWINST, IDM_DELINST,
    /* 新建实例对话框 */
    IDD_NAME = 3001, IDD_IMG, IDD_CORES, IDD_MEM, IDD_RES, IDD_OK, IDD_CANCEL,
    IDD_LNAME = 3011, IDD_LIMG, IDD_LPERF, IDD_LRES, IDD_TIP
};

#define TIMER_PUMP 1

/* ------------------------------------------------------------------ */
/* 数据结构                                                            */
/* ------------------------------------------------------------------ */
typedef struct {
    WCHAR   datadir[MAX_PATH];
    WCHAR   lastInst[64];        /* 上次使用的实例名 */
} CONFIG;

/* 一个实例 = 一个分区 = 一套系统 + 一份数据 */
typedef struct {
    WCHAR name[64];              /* 实例名（仅 ASCII，同时作为 AVD 名后缀） */
    WCHAR image[192];            /* system-images;android-33;default;x86_64 */
    WCHAR abi[24];               /* x86_64 / x86 / arm64-v8a，跟着 image 走 */
    int   cores, mem, width, height, dpi;
    WCHAR gpu[32];
    int   writable;              /* 1 = 以 -writable-system 启动（可 adb remount，注入 ARM 转译必需） */
    int   quickboot;             /* 1 = 加载/保存快速启动快照；0 = 每次冷启动（默认，见 README）*/
} INSTANCE;

static CONFIG    g_cfg;
static INSTANCE  g_list[MAX_INST];
static int       g_count = 0;
static int       g_cur   = -1;

/* ------------------------------------------------------------------ */
/* 全局状态                                                            */
/* ------------------------------------------------------------------ */
static HINSTANCE g_inst;
static HWND  g_main, g_log, g_status;
static HWND  g_edData, g_btnData;
static HWND  g_cbInst, g_btnNew, g_btnDel;
static HWND  g_cbCores, g_cbMem, g_cbRes, g_cbGpu;
static HWND  g_btnStart, g_btnStop;
static HWND  g_btnAdb, g_btnWipe, g_btnOpen, g_btnArm, g_btnArmOff;
static HWND  g_chkWritable;
static HWND  g_chkQuick;
static HWND  g_lblData, g_lblInst;
static HWND  g_lblCores, g_lblMem, g_lblRes, g_lblGpu;

static HBRUSH g_faceBrush, g_whiteBrush;
static HFONT  g_font, g_fontBold;

static PROCESS_INFORMATION g_pi;
static HANDLE g_pipeRead = NULL;
static BOOL   g_running  = FALSE;
static BOOL   g_injecting = FALSE;   /* ARM 转译注入进行中：锁住所有会改状态的按钮 */

static WCHAR g_cmd[4096];        /* 最近一次启动命令行 */

/* 磁盘上真实存在的系统镜像（扫描得到，不再写死候选表） */
static WCHAR g_avLabel[32][128];
static WCHAR g_avId[32][160];
static int   g_avCount = 0;

static const WCHAR* kResLabel[] = { L"1280 x 800", L"1600 x 900", L"1920 x 1080", L"2560 x 1440", L"1024 x 768" };
static const int    kResW[]     = { 1280, 1600, 1920, 2560, 1024 };
static const int    kResH[]     = { 800,  900,  1080, 1440, 768  };
#define RES_COUNT ((int)(sizeof(kResW)/sizeof(kResW[0])))

static const WCHAR* kGpuEmu[]   = { L"host（硬件加速）", L"auto（自动）", L"swiftshader_indirect（纯软件）" };
static const WCHAR* kGpuEmuId[] = { L"host", L"auto", L"swiftshader_indirect" };
#define GPU_COUNT 3

static const WCHAR* kCoresItems[] = { L"2", L"4", L"6", L"8", L"12", L"16" };
static const WCHAR* kMemItems[]   = { L"2048", L"3072", L"4096", L"6144", L"8192", L"12288", L"16384" };
#define CORES_COUNT 6
#define MEM_COUNT   7

/* ------------------------------------------------------------------ */
/* 小工具                                                              */
/* ------------------------------------------------------------------ */
static void Log(const WCHAR* fmt, ...)
{
    if (!g_log) return;
    WCHAR buf[8192];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, 8192, _TRUNCATE, fmt, ap);
    va_end(ap);

    int len = GetWindowTextLengthW(g_log);
    SendMessageW(g_log, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)buf);
    SendMessageW(g_log, EM_SCROLLCARET, 0, 0);
}

static BOOL FileExists(const WCHAR* p)
{
    DWORD a = GetFileAttributesW(p);
    return (a != INVALID_FILE_ATTRIBUTES) && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL DirExists(const WCHAR* p)
{
    DWORD a = GetFileAttributesW(p);
    return (a != INVALID_FILE_ATTRIBUTES) && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void PathJoin(WCHAR* out, size_t cch, const WCHAR* a, const WCHAR* b)
{
    StringCchPrintfW(out, cch, L"%s\\%s", a, b);
}

/* 逐级建目录（已存在不报错） */
static void MakeDirs(const WCHAR* path)
{
    WCHAR buf[MAX_PATH * 2];
    StringCchCopyW(buf, MAX_PATH * 2, path);
    for (WCHAR* p = buf + 3; *p; ++p) {
        if (*p == L'\\') { *p = 0; CreateDirectoryW(buf, NULL); *p = L'\\'; }
    }
    CreateDirectoryW(buf, NULL);
}

static void ExeDir(WCHAR* out, size_t cch)
{
    GetModuleFileNameW(NULL, out, (DWORD)cch);
    WCHAR* s = wcsrchr(out, L'\\');
    if (s) *s = 0;
}

static void GetEnvPath(const WCHAR* var, WCHAR* out, size_t cch)
{
    out[0] = 0;
    GetEnvironmentVariableW(var, out, (DWORD)cch);
}

static void ComboFill(HWND cb, const WCHAR** items, int n)
{
    SendMessageW(cb, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < n; ++i) SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)items[i]);
}

static void ComboSelect(HWND cb, const WCHAR* text)
{
    int i = (int)SendMessageW(cb, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)text);
    if (i >= 0) SendMessageW(cb, CB_SETCURSEL, i, 0);
}

static void ComboText(HWND cb, WCHAR* out, int cch)
{
    int i = (int)SendMessageW(cb, CB_GETCURSEL, 0, 0);
    out[0] = 0;
    if (i >= 0) SendMessageW(cb, CB_GETLBTEXT, (WPARAM)i, (LPARAM)out);
}

/* 写 UTF-8 文本文件（AVD 的 ini 都是 UTF-8） */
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

/* ------------------------------------------------------------------ */
/* 运行时探测                                                          */
/* ------------------------------------------------------------------ */
/* 便携模式：exe 同目录自带 runtime\android-sdk\emulator\emulator.exe */
static BOOL IsPortable(void)
{
    WCHAR exe[MAX_PATH * 2], p[MAX_PATH * 2];
    ExeDir(exe, MAX_PATH * 2);
    PathJoin(p, MAX_PATH * 2, exe, L"runtime\\android-sdk\\emulator\\emulator.exe");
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
    return FileExists(out);
}

static BOOL FindAdb(WCHAR* out, size_t cch)
{
    WCHAR sdk[MAX_PATH * 2];
    SdkRoot(sdk, MAX_PATH * 2);
    PathJoin(out, cch, sdk, L"platform-tools\\adb.exe");
    return FileExists(out);
}

/* ------------------------------------------------------------------ */
/* 子进程与日志管道                                                    */
/* ------------------------------------------------------------------ */
static char  g_lineBuf[16384];
static int   g_lineLen = 0;

static void FlushLine(void)
{
    if (g_lineLen <= 0) return;
    g_lineBuf[g_lineLen] = 0;
    WCHAR w[16384];
    MultiByteToWideChar(CP_UTF8, 0, g_lineBuf, -1, w, 16384);
    Log(L"%s\r\n", w);
    g_lineLen = 0;
}

static void AppendBytes(const char* p, int n)
{
    for (int i = 0; i < n; ++i) {
        char c = p[i];
        if (c == '\n') { if (g_lineLen && g_lineBuf[g_lineLen - 1] == '\r') --g_lineLen; FlushLine(); continue; }
        if (g_lineLen < (int)sizeof(g_lineBuf) - 2) g_lineBuf[g_lineLen++] = c;
    }
}

static void DrainPipe(void)
{
    if (!g_pipeRead) return;
    char buf[4096];
    DWORD avail = 0;
    while (PeekNamedPipe(g_pipeRead, NULL, 0, NULL, &avail, NULL) && avail > 0) {
        DWORD rd = 0;
        if (!ReadFile(g_pipeRead, buf, sizeof(buf), &rd, NULL) || rd == 0) break;
        AppendBytes(buf, (int)rd);
    }
}

static void CloseChild(void)
{
    if (g_pipeRead) { CloseHandle(g_pipeRead); g_pipeRead = NULL; }
    if (g_pi.hProcess) { CloseHandle(g_pi.hProcess); g_pi.hProcess = NULL; }
    if (g_pi.hThread)  { CloseHandle(g_pi.hThread);  g_pi.hThread  = NULL; }
    g_running = FALSE;
}

/* 启动子进程并接管 stdout+stderr（合并到一根管道，逐行写进日志框） */
static BOOL SpawnCapture(const WCHAR* inner)
{
    SECURITY_ATTRIBUTES sa;
    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return FALSE;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    WCHAR full[8192];
    StringCchPrintfW(full, 8192, L"cmd.exe /S /C \"%s\"", inner);

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = wr;
    si.hStdError  = wr;
    si.hStdInput  = NULL;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));

    WCHAR cmdline[8192];
    StringCchCopyW(cmdline, 8192, full);

    BOOL ok = CreateProcessW(NULL, cmdline, NULL, NULL, TRUE,
                             CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return FALSE; }

    g_pi = pi;
    g_pipeRead = rd;
    g_running = TRUE;
    SetTimer(g_main, TIMER_PUMP, 120, NULL);
    return TRUE;
}

/* 同步执行并抓输出，等退出的辅助命令（adb / taskkill）
 * 关键：等待期间要读自己那根管道（否则 adb 的输出全丢）+ 泵 UI 消息，
 * 不然 adb 一条条跑几十秒，窗口就被判「未响应」。 */
static DWORD RunWaitCapture(const WCHAR* inner, DWORD timeoutMs)
{
    SECURITY_ATTRIBUTES sa;
    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return 1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    WCHAR full[8192];
    StringCchPrintfW(full, 8192, L"cmd.exe /S /C \"%s\"", inner);

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = wr;
    si.hStdError  = wr;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));
    WCHAR cmdline[8192];
    StringCchCopyW(cmdline, 8192, full);

    if (!CreateProcessW(NULL, cmdline, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) {
        CloseHandle(rd); CloseHandle(wr); return 1;
    }
    CloseHandle(wr);

    char buf[4096];
    DWORD startTick = GetTickCount();
    DWORD code = 0;
    BOOL timedOut = FALSE;

    for (;;) {
        /* 1) 把子进程此刻的输出读干净（非阻塞） */
        for (;;) {
            DWORD avail = 0;
            if (!PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL) || avail == 0) break;
            DWORD got = 0;
            if (!ReadFile(rd, buf, sizeof(buf), &got, NULL) || got == 0) break;
            AppendBytes(buf, (int)got);
        }

        /* 2) 看子进程是否退出 */
        if (WaitForSingleObject(pi.hProcess, 40) != WAIT_TIMEOUT) break;

        /* 3) 泵消息，保持窗口可响应（工具栏按钮会被 g_injecting 挡住） */
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }

        if (timeoutMs && (GetTickCount() - startTick) > timeoutMs) { timedOut = TRUE; break; }
    }

    /* 收尾：进程虽退出，管道里可能还有尾巴 */
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL) || avail == 0) break;
        DWORD got = 0;
        if (!ReadFile(rd, buf, sizeof(buf), &got, NULL) || got == 0) break;
        AppendBytes(buf, (int)got);
    }
    FlushLine();

    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(rd);
    return timedOut ? 2 : code;
}

/* ------------------------------------------------------------------ */
/* 实例：路径 / 登记表                                                 */
/* ------------------------------------------------------------------ */
/* AVD 根：<运行目录>\instances —— 让每个分区的文件都留在包内 */
static void InstRoot(WCHAR* out, size_t cch)
{
    PathJoin(out, cch, g_cfg.datadir, L"instances");
}

static void InstIni(WCHAR* out, size_t cch)
{
    PathJoin(out, cch, g_cfg.datadir, L"instances.ini");
}

/* AVD 名 = AOSP13_<实例名> */
static void AvdNameOf(const WCHAR* name, WCHAR* out, size_t cch)
{
    StringCchPrintfW(out, cch, L"AOSP13_%s", name);
}

/* 实例自己的目录：instances\AOSP13_<名>.avd */
static void AvdDirOf(const WCHAR* name, WCHAR* out, size_t cch)
{
    WCHAR root[MAX_PATH * 2], avd[80];
    InstRoot(root, MAX_PATH * 2);
    AvdNameOf(name, avd, 80);
    StringCchPrintfW(out, cch, L"%s\\%s.avd", root, avd);
}

/* 实例名安全化：只留 ASCII 字母数字与 _ -，其余转 _（AVD 名对非 ASCII 不友好） */
static void SanitizeName(const WCHAR* in, WCHAR* out, int cch)
{
    int j = 0;
    for (int i = 0; in[i] && j < cch - 1; ++i) {
        WCHAR c = in[i];
        BOOL ok = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') ||
                  (c >= L'A' && c <= L'Z') || c == L'_';
        out[j++] = ok ? c : L'_';
    }
    out[j] = 0;
    if (!out[0]) StringCchCopyW(out, cch, L"inst");
}

/* "system-images;android-33;default;x86_64" -> api="33" tag="default" */
static void ParseImageIdEx(const WCHAR* id, WCHAR* api, size_t apiCch,
                           WCHAR* tag, size_t tagCch, WCHAR* abi, size_t abiCch)
{
    WCHAR tmp[192];
    StringCchCopyW(tmp, 192, id);
    StringCchCopyW(api, apiCch, L"33");
    StringCchCopyW(tag, tagCch, L"default");
    if (abi && abiCch) StringCchCopyW(abi, abiCch, L"x86_64");

    WCHAR* ctx = NULL;
    WCHAR* p1 = wcstok_s(tmp, L";", &ctx);                 /* system-images */
    WCHAR* p2 = ctx ? wcstok_s(NULL, L";", &ctx) : NULL;   /* android-33 */
    WCHAR* p3 = ctx ? wcstok_s(NULL, L";", &ctx) : NULL;   /* default */
    WCHAR* p4 = ctx ? wcstok_s(NULL, L";", &ctx) : NULL;   /* x86_64 */
    if (p2) {
        const WCHAR* d = wcsrchr(p2, L'-');
        if (d) StringCchCopyW(api, apiCch, d + 1);
    }
    if (p3 && p3[0]) StringCchCopyW(tag, tagCch, p3);
    if (p4 && p4[0] && abi && abiCch) StringCchCopyW(abi, abiCch, p4);
    (void)p1;
}

static void ParseImageId(const WCHAR* id, WCHAR* api, size_t apiCch, WCHAR* tag, size_t tagCch)
{
    ParseImageIdEx(id, api, apiCch, tag, tagCch, NULL, 0);
}

/* API 33 -> "Android 13" */
static const WCHAR* ApiTitle(const WCHAR* api)
{
    if (!_wcsicmp(api, L"33")) return L"Android 13";
    if (!_wcsicmp(api, L"34")) return L"Android 14";
    if (!_wcsicmp(api, L"35")) return L"Android 15";
    if (!_wcsicmp(api, L"36")) return L"Android 16";
    return NULL;
}

/* 该实例绑定的镜像目录（末尾带反斜杠，给 image.sysdir.1 用） */
static void InstImageDir(const WCHAR* imageId, WCHAR* out, size_t cch)
{
    WCHAR api[16], tag[32], abi[24], sdk[MAX_PATH * 2];
    ParseImageIdEx(imageId, api, 16, tag, 32, abi, 24);
    SdkRoot(sdk, MAX_PATH * 2);
    StringCchPrintfW(out, cch, L"%s\\system-images\\android-%s\\%s\\%s\\", sdk, api, tag, abi);
}

static int InstIndexByName(const WCHAR* name)
{
    for (int i = 0; i < g_count; ++i)
        if (!_wcsicmp(g_list[i].name, name)) return i;
    return -1;
}

/* 从 instances.ini 读回所有实例（节名即实例名） */
static void LoadInstances(void)
{
    g_count = 0;
    WCHAR ini[MAX_PATH * 2], names[8192];
    InstIni(ini, MAX_PATH * 2);
    names[0] = 0;
    if (FileExists(ini))
        GetPrivateProfileSectionNamesW(names, 8192, ini);

    for (WCHAR* s = names; s && *s && g_count < MAX_INST; s += wcslen(s) + 1) {
        INSTANCE* it = &g_list[g_count];
        ZeroMemory(it, sizeof(*it));
        StringCchCopyW(it->name, 64, s);
        GetPrivateProfileStringW(s, L"image", L"", it->image, 160, ini);
        if (!it->image[0]) continue;                 /* 坏节跳过 */
        it->cores  = (int)GetPrivateProfileIntW(s, L"cores", 4, ini);
        it->mem    = (int)GetPrivateProfileIntW(s, L"mem", 4096, ini);
        it->width  = (int)GetPrivateProfileIntW(s, L"width", 1280, ini);
        it->height = (int)GetPrivateProfileIntW(s, L"height", 800, ini);
        it->dpi    = (int)GetPrivateProfileIntW(s, L"dpi", 240, ini);
        GetPrivateProfileStringW(s, L"gpu", L"host", it->gpu, 32, ini);
        it->writable = (int)GetPrivateProfileIntW(s, L"writable", 0, ini);
        it->quickboot = (int)GetPrivateProfileIntW(s, L"quickboot", 0, ini);
        ++g_count;
    }

    /* 选中上次用的实例，否则第一个 */
    g_cur = InstIndexByName(g_cfg.lastInst);
    if (g_cur < 0) g_cur = g_count ? 0 : -1;
}

static void SaveInstance(int i)
{
    if (i < 0 || i >= g_count) return;
    INSTANCE* it = &g_list[i];
    WCHAR ini[MAX_PATH * 2], v[64];
    InstIni(ini, MAX_PATH * 2);
    MakeDirs(g_cfg.datadir);

    WritePrivateProfileStringW(it->name, L"image", it->image, ini);
    StringCchPrintfW(v, 64, L"%d", it->cores);  WritePrivateProfileStringW(it->name, L"cores", v, ini);
    StringCchPrintfW(v, 64, L"%d", it->mem);    WritePrivateProfileStringW(it->name, L"mem", v, ini);
    StringCchPrintfW(v, 64, L"%d", it->width);  WritePrivateProfileStringW(it->name, L"width", v, ini);
    StringCchPrintfW(v, 64, L"%d", it->height); WritePrivateProfileStringW(it->name, L"height", v, ini);
    StringCchPrintfW(v, 64, L"%d", it->dpi);    WritePrivateProfileStringW(it->name, L"dpi", v, ini);
    WritePrivateProfileStringW(it->name, L"gpu", it->gpu, ini);
    StringCchPrintfW(v, 64, L"%d", it->writable);
    WritePrivateProfileStringW(it->name, L"writable", v, ini);
    StringCchPrintfW(v, 64, L"%d", it->quickboot);
    WritePrivateProfileStringW(it->name, L"quickboot", v, ini);
}

/* 写一个实例的 AVD ini 与 config.ini（每次都按实例参数刷新，参数单向同步） */
static BOOL EnsureAvdOf(int i)
{
    if (i < 0 || i >= g_count) return FALSE;
    INSTANCE* it = &g_list[i];

    WCHAR api[16], tag[32];
    ParseImageId(it->image, api, 16, tag, 32);

    WCHAR imgDir[MAX_PATH * 2], imgRel[192], sysImg[MAX_PATH * 2], abi[24];
    ParseImageIdEx(it->image, api, 16, tag, 32, abi, 24);
    StringCchCopyW(it->abi, 24, abi);
    InstImageDir(it->image, imgDir, MAX_PATH * 2);
    StringCchPrintfW(imgRel, 192, L"system-images\\android-%s\\%s\\%s\\", api, tag, abi);
    StringCchPrintfW(sysImg, MAX_PATH * 2, L"%ssystem.img", imgDir);
    if (!FileExists(sysImg)) {
        Log(L"[错误] 实例 %s 绑定的系统镜像不存在：\r\n       %s\r\n", it->name, sysImg);
        return FALSE;
    }

    WCHAR root[MAX_PATH * 2], avd[80], avdDir[MAX_PATH * 2];
    WCHAR ini[MAX_PATH * 2], cfg[MAX_PATH * 2], buf[8192];
    InstRoot(root, MAX_PATH * 2);
    AvdNameOf(it->name, avd, 80);
    StringCchPrintfW(avdDir, MAX_PATH * 2, L"%s\\%s.avd", root, avd);
    StringCchPrintfW(ini, MAX_PATH * 2, L"%s\\%s.ini", root, avd);
    StringCchPrintfW(cfg, MAX_PATH * 2, L"%s\\config.ini", avdDir);

    MakeDirs(avdDir);
    MakeDirs(avdDir);   /* instances 根也要在 */

    /* <root>\<avd>.ini —— emulator 通过它找到实例目录 */
    StringCchPrintfW(buf, 8192,
        L"avd.ini.encoding=UTF-8\r\npath=%s\r\npath.rel=%s.avd\r\ntarget=android-%s\r\n",
        avdDir, avd, api);
    WriteUtf8File(ini, buf);

    /* 该实例自己的硬件参数（含数据分区大小，互不影响） */
    StringCchPrintfW(buf, 8192,
        L"AvdId=%s\r\n"
        L"avd.ini.encoding=UTF-8\r\n"
        L"abi.type=%s\r\n"
        L"hw.cpu.arch=%s\r\n"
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
        L"image.sysdir.1=%s\r\n"
        L"tag.id=%s\r\n"
        L"tag.display=Default Android System Image\r\n"
        L"PlayStore.enabled=false\r\n"
        L"fastboot.forceColdBoot=no\r\n"
        L"skin.dynamic=yes\r\n"
        L"showDeviceFrame=no\r\n",
        avd, it->abi[0] ? it->abi : L"x86_64", it->abi[0] ? it->abi : L"x86_64",
        it->cores, it->mem, it->width, it->height, it->dpi,
        it->gpu, imgRel, tag);
    WriteUtf8File(cfg, buf);
    return TRUE;
}

/* 新建实例：登记 + 立刻建好该分区的目录与 ini */
static BOOL CreateInstance(const WCHAR* rawName, const WCHAR* imageId,
                           int cores, int mem, int w, int h, int dpi, const WCHAR* gpu)
{
    if (g_count >= MAX_INST) return FALSE;

    WCHAR name[64];
    SanitizeName(rawName, name, 64);
    if (InstIndexByName(name) >= 0) return FALSE;    /* 重名 */

    INSTANCE* it = &g_list[g_count];
    ZeroMemory(it, sizeof(*it));
    StringCchCopyW(it->name, 64, name);
    StringCchCopyW(it->image, 192, imageId);
    {
        WCHAR a[16], g[32], b[24];
        ParseImageIdEx(imageId, a, 16, g, 32, b, 24);
        StringCchCopyW(it->abi, 24, b);
    }
    it->cores = cores; it->mem = mem;
    it->width = w; it->height = h; it->dpi = dpi;
    StringCchCopyW(it->gpu, 32, gpu);

    ++g_count;
    int idx = g_count - 1;
    SaveInstance(idx);
    EnsureAvdOf(idx);                                 /* 建目录 + ini */
    g_cur = idx;
    StringCchCopyW(g_cfg.lastInst, 64, name);
    return TRUE;
}

/* 删除实例：登记表 + 整个分区目录（不可恢复） */
static void RemoveInstance(int i)
{
    if (i < 0 || i >= g_count) return;
    INSTANCE* it = &g_list[i];

    WCHAR ini[MAX_PATH * 2], avdDir[MAX_PATH * 2], avd[80], root[MAX_PATH * 2], f[MAX_PATH * 2];
    InstIni(ini, MAX_PATH * 2);
    WritePrivateProfileStringW(it->name, NULL, NULL, ini);   /* 删整节 */

    InstRoot(root, MAX_PATH * 2);
    AvdNameOf(it->name, avd, 80);
    StringCchPrintfW(avdDir, MAX_PATH * 2, L"%s\\%s.avd", root, avd);

    SHFILEOPSTRUCTW op;
    ZeroMemory(&op, sizeof(op));
    WCHAR from[MAX_PATH * 2 + 2];
    ZeroMemory(from, sizeof(from));
    StringCchCopyW(from, MAX_PATH * 2, avdDir);
    op.wFunc  = FO_DELETE;
    op.pFrom  = from;
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    SHFileOperationW(&op);

    StringCchPrintfW(f, MAX_PATH * 2, L"%s\\%s.ini", root, avd);
    DeleteFileW(f);

    for (int k = i; k < g_count - 1; ++k) g_list[k] = g_list[k + 1];
    --g_count;
    if (g_cur >= g_count) g_cur = g_count - 1;
}

/* ------------------------------------------------------------------ */
/* 扫描磁盘上真实存在的系统镜像                                        */
/* ------------------------------------------------------------------ */
static void AddAvail(const WCHAR* api, const WCHAR* tag, const WCHAR* abi)
{
    if (g_avCount >= 32) return;
    WCHAR label[128], id[192];
    const WCHAR* t = ApiTitle(api);
    const WCHAR* note = L"";
    /* 老镜像自带 ARM 转译，直接把这件事写在标签上，省得用户猜 */
    if (!_wcsicmp(abi, L"x86")) note = L" · 自带 ARM32 转译";
    if (t) StringCchPrintfW(label, 128, L"%s（API %s）· %s · %s%s", t, api, tag, abi, note);
    else   StringCchPrintfW(label, 128, L"API %s · %s · %s%s", api, tag, abi, note);
    StringCchPrintfW(id, 192, L"system-images;android-%s;%s;%s", api, tag, abi);

    /* 按 API 升序插入，看起来顺眼 */
    int pos = g_avCount;
    for (int i = 0; i < g_avCount; ++i) {
        if (wcscmp(id, g_avId[i]) < 0) { pos = i; break; }
    }
    for (int i = g_avCount; i > pos; --i) {
        StringCchCopyW(g_avId[i], 160, g_avId[i - 1]);
        StringCchCopyW(g_avLabel[i], 128, g_avLabel[i - 1]);
    }
    StringCchCopyW(g_avId[pos], 160, id);
    StringCchCopyW(g_avLabel[pos], 128, label);
    ++g_avCount;
}

static void ScanImages(void)
{
    g_avCount = 0;
    WCHAR sdk[MAX_PATH * 2], base[MAX_PATH * 2], pat[MAX_PATH * 2];
    SdkRoot(sdk, MAX_PATH * 2);
    StringCchPrintfW(base, MAX_PATH * 2, L"%s\\system-images", sdk);
    StringCchPrintfW(pat, MAX_PATH * 2, L"%s\\android-*", base);

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        const WCHAR* d = wcsrchr(fd.cFileName, L'-');
        if (!d || !d[1]) continue;
        WCHAR api[16];
        StringCchCopyW(api, 16, d + 1);

        WCHAR tagPat[MAX_PATH * 2];
        StringCchPrintfW(tagPat, MAX_PATH * 2, L"%s\\%s\\*", base, fd.cFileName);
        WIN32_FIND_DATAW td;
        HANDLE th = FindFirstFileW(tagPat, &td);
        if (th == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(td.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (td.cFileName[0] == L'.') continue;
            static const WCHAR* kAbi[] = { L"x86_64", L"x86", L"arm64-v8a" };
            for (int a = 0; a < 3; ++a) {
                WCHAR sysImg[MAX_PATH * 2];
                StringCchPrintfW(sysImg, MAX_PATH * 2, L"%s\\%s\\%s\\%s\\system.img",
                                 base, fd.cFileName, td.cFileName, kAbi[a]);
                if (FileExists(sysImg)) AddAvail(api, td.cFileName, kAbi[a]);
            }
        } while (FindNextFileW(th, &td));
        FindClose(th);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

/* 取实例镜像的简短描述，如 "API 33 · default" */
static void InstBrief(const INSTANCE* it, WCHAR* out, size_t cch)
{
    WCHAR api[16], tag[32];
    ParseImageId(it->image, api, 16, tag, 32);
    StringCchPrintfW(out, cch, L"API %s · %s", api, tag);
}

/* ------------------------------------------------------------------ */
/* 命令行构造                                                          */
/* ------------------------------------------------------------------ */
static void BuildCmd(WCHAR* out, size_t cch)
{
    out[0] = 0;
    if (g_cur < 0 || g_cur >= g_count) return;
    WCHAR emu[MAX_PATH * 2], avd[80];
    if (!FindEmulator(emu, MAX_PATH * 2)) return;
    INSTANCE* it = &g_list[g_cur];
    AvdNameOf(it->name, avd, 80);
    StringCchPrintfW(out, cch,
        L"\"%s\" -avd %s -gpu %s -cores %d -memory %d -port %d%s%s "
        L"-netdelay none -netspeed full -no-boot-anim "
        L"-camera-back none -camera-front none -dns-server 8.8.8.8,1.1.1.1",
        emu, avd, it->gpu, it->cores, it->mem, EMU_PORT,
        it->writable ? L" -writable-system" : L"",
        /* 快照会把「启动瞬间的内存状态」整个恢复回来：属性表、mount 表、
         * surface 都是旧的。于是 build.prop 改了读不到、overlay 挂载丢了、
         * gfxstream 恢复后画面全黑。默认一律冷启动。 */
        it->quickboot ? L"" : L" -no-snapshot");
}

/* ------------------------------------------------------------------ */
/* 配置读写（自己的 INI，带 section）                                   */
/* ------------------------------------------------------------------ */
static void ConfigPath(WCHAR* out, size_t cch)
{
    PathJoin(out, cch, g_cfg.datadir, L"config.ini");
}

static void ConfigDefaults(void)
{
    if (IsPortable()) {
        ExeDir(g_cfg.datadir, MAX_PATH);            /* 便携模式：数据就在包内 */
    } else {
        WCHAR local[MAX_PATH];
        GetEnvPath(L"LOCALAPPDATA", local, MAX_PATH);
        if (!local[0]) GetEnvPath(L"USERPROFILE", local, MAX_PATH);
        PathJoin(g_cfg.datadir, MAX_PATH, local, L"AospX86Player");
    }
    g_cfg.lastInst[0] = 0;
}

static void ConfigLoad(void)
{
    ConfigDefaults();
    WCHAR p[MAX_PATH * 2], def[MAX_PATH];
    ConfigPath(p, MAX_PATH * 2);
    if (!FileExists(p)) return;

    StringCchCopyW(def, MAX_PATH, g_cfg.datadir);
    GetPrivateProfileStringW(L"general", L"datadir", def, g_cfg.datadir, MAX_PATH, p);
    GetPrivateProfileStringW(L"general", L"last_instance", L"", g_cfg.lastInst, 64, p);
}

static void ConfigSave(void)
{
    MakeDirs(g_cfg.datadir);
    WCHAR p[MAX_PATH * 2];
    ConfigPath(p, MAX_PATH * 2);
    WritePrivateProfileStringW(L"general", L"datadir", g_cfg.datadir, p);
    WritePrivateProfileStringW(L"general", L"last_instance", g_cfg.lastInst, p);
}

/* ------------------------------------------------------------------ */
/* 界面：基础控件                                                      */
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

/* 实例下拉框：名称 · API/tag；(未建目录) 提示 */
static void FillInstCombo(void)
{
    SendMessageW(g_cbInst, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < g_count; ++i) {
        WCHAR brief[64], buf[192], dir[MAX_PATH * 2];
        InstBrief(&g_list[i], brief, 64);
        AvdDirOf(g_list[i].name, dir, MAX_PATH * 2);
        StringCchPrintfW(buf, 192, L"%s   ·   %s%s",
                         g_list[i].name, brief, DirExists(dir) ? L"" : L"   ［未建分区］");
        SendMessageW(g_cbInst, CB_ADDSTRING, 0, (LPARAM)buf);
    }
    if (g_cur >= 0) SendMessageW(g_cbInst, CB_SETCURSEL, g_cur, 0);
}

/* 界面参数 → 当前实例（改动即时落到 instances.ini） */
static void UiToCur(void)
{
    if (g_cur < 0 || g_cur >= g_count) return;
    INSTANCE* it = &g_list[g_cur];

    WCHAR s[64];
    ComboText(g_cbCores, s, 64);
    int c = _wtoi(s);
    if (c > 0) it->cores = c;

    ComboText(g_cbMem, s, 64);
    int m = _wtoi(s);
    if (m > 0) it->mem = m;

    int i = (int)SendMessageW(g_cbRes, CB_GETCURSEL, 0, 0);
    if (i >= 0 && i < RES_COUNT) {
        it->width = kResW[i];
        it->height = kResH[i];
        it->dpi = (it->width >= 1920) ? 320 : 240;
    }

    i = (int)SendMessageW(g_cbGpu, CB_GETCURSEL, 0, 0);
    if (i >= 0 && i < GPU_COUNT) StringCchCopyW(it->gpu, 32, kGpuEmuId[i]);

    it->writable = (int)SendMessageW(g_chkWritable, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0;
    it->quickboot = (int)SendMessageW(g_chkQuick, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0;

    SaveInstance(g_cur);
}

/* 当前实例 → 界面 */
static void CurToUi(void)
{
    WCHAR s[64];
    SetWindowTextW(g_edData, g_cfg.datadir);
    FillInstCombo();

    if (g_cur < 0 || g_cur >= g_count) return;
    INSTANCE* it = &g_list[g_cur];

    StringCchPrintfW(s, 64, L"%d", it->cores); ComboSelect(g_cbCores, s);
    StringCchPrintfW(s, 64, L"%d", it->mem);   ComboSelect(g_cbMem, s);

    int ri = 0;
    for (int i = 0; i < RES_COUNT; ++i) if (kResW[i] == it->width && kResH[i] == it->height) ri = i;
    SendMessageW(g_cbRes, CB_SETCURSEL, ri, 0);

    ComboFill(g_cbGpu, kGpuEmu, GPU_COUNT);
    for (int i = 0; i < GPU_COUNT; ++i)
        if (!_wcsicmp(kGpuEmuId[i], it->gpu)) { SendMessageW(g_cbGpu, CB_SETCURSEL, i, 0); break; }

    SendMessageW(g_chkWritable, BM_SETCHECK,
                 it->writable ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_chkQuick, BM_SETCHECK,
                 it->quickboot ? BST_CHECKED : BST_UNCHECKED, 0);
}

static void UpdateEnable(void)
{
    BOOL has  = (g_cur >= 0 && g_cur < g_count);
    BOOL idle = !g_injecting;
    EnableWindow(g_btnStart, has && !g_running && idle);
    EnableWindow(g_btnStop,  g_running && idle);
    EnableWindow(g_btnWipe,  has && !g_running && idle);
    EnableWindow(g_btnDel,   has && !g_running && idle);
    EnableWindow(g_btnNew,   !g_running && idle);
    EnableWindow(g_btnAdb,   idle);
    EnableWindow(g_cbInst,   !g_running && idle);
    EnableWindow(g_cbCores,  !g_running && idle);
    EnableWindow(g_cbMem,    !g_running && idle);
    EnableWindow(g_cbRes,    !g_running && idle);
    EnableWindow(g_cbGpu,    !g_running && idle);
    EnableWindow(g_chkWritable, !g_running && idle);
    EnableWindow(g_chkQuick,    !g_running && idle);
}

static void RefreshStatus(void)
{
    WCHAR emu[MAX_PATH], adb[MAX_PATH], st[1024], info[220];
    BOOL he = FindEmulator(emu, MAX_PATH);
    BOOL ha = FindAdb(adb, MAX_PATH);

    if (g_cur >= 0 && g_cur < g_count) {
        WCHAR brief[64];
        InstBrief(&g_list[g_cur], brief, 64);
        StringCchPrintfW(info, 220, L"当前实例 %s（%s）· 共 %d 个",
                         g_list[g_cur].name, brief, g_count);
    } else {
        StringCchPrintfW(info, 220, L"还没有实例 · 点「新建实例」");
    }

    StringCchPrintfW(st, 1024,
        L"引擎 %s ｜ %s ｜ ADB %s ｜ %s ｜ 状态：%s",
        he ? L"已就绪" : L"未安装",
        info,
        ha ? L"已就绪" : L"未安装",
        IsPortable() ? L"便携离线" : L"缺少运行时",
        g_running ? L"运行中" : L"空闲");
    SetWindowTextW(g_status, st);
}

static void Layout(int cx, int cy)
{
    const int M = 14, GAP = 8, ROW = 28;
    int x = M, w = cx - 2 * M;
    int y = 10;

    HWND gb2 = GetDlgItem(g_main, 101);
    int gh = 172;
    if (gb2) MoveWindow(gb2, x, y, w, gh, TRUE);

    int left = x + 16, right = x + w - 16;
    int lw = 88, ctl = left + 96;
    int editW = right - ctl - 84;
    if (editW < 240) editW = 240;

    int ry = y + 28;
    MoveWindow(g_lblData, left, ry + 4, lw, 20, TRUE);
    MoveWindow(g_edData,  ctl,  ry, editW, ROW - 4, TRUE);
    MoveWindow(g_btnData, right - 76, ry, 76, ROW - 4, TRUE);
    ry += ROW + 8;

    /* 实例行：下拉框 + 新建 + 删除 */
    {
        int nw = 104, dw = 84, gap = 8;
        int cbW = right - ctl - nw - dw - gap * 2;
        if (cbW < 160) cbW = 160;
        MoveWindow(g_lblInst, left, ry + 4, lw, 20, TRUE);
        MoveWindow(g_cbInst,  ctl,  ry, cbW, 220, TRUE);
        MoveWindow(g_btnNew,  ctl + cbW + gap, ry, nw, ROW - 4, TRUE);
        MoveWindow(g_btnDel,  ctl + cbW + gap + nw + gap, ry, dw, ROW - 4, TRUE);
    }
    ry += ROW + 8;

    int c1 = left, c2 = left + 96, c3 = left + 230, c4 = left + 326, c5 = left + 520, c6 = left + 620;
    MoveWindow(g_lblCores, c1, ry + 4, 84, 20, TRUE);
    MoveWindow(g_cbCores, c2, ry, 88, 200, TRUE);
    MoveWindow(g_lblMem,   c3, ry + 4, 88, 20, TRUE);
    MoveWindow(g_cbMem,    c4, ry, 110, 200, TRUE);
    MoveWindow(g_lblRes,   c5, ry + 4, 88, 20, TRUE);
    MoveWindow(g_cbRes,    c6, ry, 130, 200, TRUE);
    ry += ROW + 8;

    MoveWindow(g_lblGpu, left, ry + 4, 88, 20, TRUE);
    MoveWindow(g_cbGpu,  left + 96, ry, 250, 200, TRUE);
    MoveWindow(g_chkWritable, left + 356, ry + 3, 232, 24, TRUE);
    MoveWindow(g_chkQuick,    left + 596, ry + 3, 260, 24, TRUE);
    y += gh + GAP;

    /* 按钮行 */
    const int bh = 32, bg = 8;
    int bx = x, by = y;
    MoveWindow(g_btnStart, bx, by, 150, bh, TRUE); bx += 150 + bg;
    MoveWindow(g_btnStop,  bx, by, 100, bh, TRUE); bx += 100 + bg;
    MoveWindow(g_btnAdb,   bx, by, 110, bh, TRUE); bx += 110 + bg;
    MoveWindow(g_btnWipe,  bx, by, 110, bh, TRUE); bx += 110 + bg;
    MoveWindow(g_btnOpen,  bx, by, 120, bh, TRUE);
    y = by + bh + 10;

    MoveWindow(g_status, x, y, w, 20, TRUE);
    y += 24;

    int logh = cy - y - M;
    if (logh < 80) logh = 80;
    MoveWindow(g_log, x, y, w, logh, TRUE);
}

/* ------------------------------------------------------------------ */
/* 新建实例对话框（纯 Win32，不依赖资源文件）                          */
/* ------------------------------------------------------------------ */
static HWND g_dlg, g_dlgName, g_dlgImg, g_dlgCores, g_dlgMem, g_dlgRes;
static BOOL g_dlgAlive = FALSE;

static HWND DlgMk(const WCHAR* cls, const WCHAR* text, DWORD style, int id, HWND parent)
{
    HWND h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, g_inst, NULL);
    if (h && g_font) SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);
    return h;
}

static void DlgBuild(HWND h)
{
    const int M = 18, ROW = 30, LW = 78;
    int y = 16;

    HWND l1 = DlgMk(L"STATIC", L"实例名称", SS_LEFT, IDD_LNAME, h);
    MoveWindow(l1, M, y + 5, LW, 20, TRUE);
    g_dlgName = DlgMk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, IDD_NAME, h);
    MoveWindow(g_dlgName, M + LW + 8, y, 300, ROW - 6, TRUE);
    y += ROW + 6;

    HWND l2 = DlgMk(L"STATIC", L"系统镜像", SS_LEFT, IDD_LIMG, h);
    MoveWindow(l2, M, y + 5, LW, 20, TRUE);
    g_dlgImg = DlgMk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, IDD_IMG, h);
    MoveWindow(g_dlgImg, M + LW + 8, y, 380, 260, TRUE);
    SendMessageW(g_dlgImg, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < g_avCount; ++i)
        SendMessageW(g_dlgImg, CB_ADDSTRING, 0, (LPARAM)g_avLabel[i]);
    SendMessageW(g_dlgImg, CB_SETCURSEL, 0, 0);
    y += ROW + 6;

    HWND l3 = DlgMk(L"STATIC", L"CPU / 内存", SS_LEFT, IDD_LPERF, h);
    MoveWindow(l3, M, y + 5, LW, 20, TRUE);
    g_dlgCores = DlgMk(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDD_CORES, h);
    MoveWindow(g_dlgCores, M + LW + 8, y, 88, 200, TRUE);
    ComboFill(g_dlgCores, kCoresItems, CORES_COUNT);
    ComboSelect(g_dlgCores, L"4");

    g_dlgMem = DlgMk(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDD_MEM, h);
    MoveWindow(g_dlgMem, M + LW + 8 + 96, y, 110, 200, TRUE);
    ComboFill(g_dlgMem, kMemItems, MEM_COUNT);
    ComboSelect(g_dlgMem, L"4096");

    HWND unit = DlgMk(L"STATIC", L"MB", SS_LEFT, 0, h);
    MoveWindow(unit, M + LW + 8 + 96 + 116, y + 5, 40, 20, TRUE);
    y += ROW + 6;

    HWND l4 = DlgMk(L"STATIC", L"分辨率", SS_LEFT, IDD_LRES, h);
    MoveWindow(l4, M, y + 5, LW, 20, TRUE);
    g_dlgRes = DlgMk(L"COMBOBOX", L"", CBS_DROPDOWNLIST, IDD_RES, h);
    MoveWindow(g_dlgRes, M + LW + 8, y, 160, 200, TRUE);
    ComboFill(g_dlgRes, kResLabel, RES_COUNT);
    SendMessageW(g_dlgRes, CB_SETCURSEL, 0, 0);
    y += ROW + 12;

    HWND tip = DlgMk(L"STATIC",
        L"每个实例都是独立分区：自己的系统镜像、自己的用户数据与快照，\r\n"
        L"互不覆盖。实例名只用英文/数字/下划线（中文会被替换成 _）。",
        SS_LEFT, IDD_TIP, h);
    MoveWindow(tip, M, y, 500, 44, TRUE);
    y += 50;

    HWND ok = DlgMk(L"BUTTON", L"创建", BS_DEFPUSHBUTTON, IDD_OK, h);
    HWND cn = DlgMk(L"BUTTON", L"取消", BS_PUSHBUTTON, IDD_CANCEL, h);
    MoveWindow(ok, 500 - M - 100, y, 100, 32, TRUE);
    MoveWindow(cn, 500 - M - 100 - 108, y, 100, 32, TRUE);

    SetWindowTextW(g_dlgName, L"");
    SetFocus(g_dlgName);
}

static void DlgAccept(HWND h)
{
    WCHAR raw[64], name[64], api[16], tag[32], tmp[128];
    GetWindowTextW(g_dlgName, raw, 64);
    SanitizeName(raw, name, 64);

    int ii = (int)SendMessageW(g_dlgImg, CB_GETCURSEL, 0, 0);
    if (ii < 0 || ii >= g_avCount) {
        MessageBoxW(h, L"请选择系统镜像。", APP_TITLE, MB_ICONWARNING);
        return;
    }
    if (InstIndexByName(name) >= 0) {
        StringCchPrintfW(tmp, 128, L"实例名「%s」已存在，换一个名字。", name);
        MessageBoxW(h, tmp, APP_TITLE, MB_ICONWARNING);
        SetFocus(g_dlgName);
        return;
    }

    WCHAR cs[64], ms[64];
    ComboText(g_dlgCores, cs, 64);
    ComboText(g_dlgMem, ms, 64);
    int cores = _wtoi(cs); if (cores <= 0) cores = 4;
    int mem = _wtoi(ms);   if (mem <= 0) mem = 4096;

    int ri = (int)SendMessageW(g_dlgRes, CB_GETCURSEL, 0, 0);
    if (ri < 0 || ri >= RES_COUNT) ri = 0;
    int dpi = (kResW[ri] >= 1920) ? 320 : 240;

    if (!CreateInstance(name, g_avId[ii], cores, mem, kResW[ri], kResH[ri], dpi, L"host")) {
        MessageBoxW(h, L"创建实例失败（可能已达上限或磁盘不可写），详见主窗口日志。",
                    APP_TITLE, MB_ICONERROR);
        return;
    }

    ParseImageId(g_avId[ii], api, 16, tag, 32);
    Log(L"\r\n[实例] 已创建：%s（API %s · %s，%d 核 / %d MB / %dx%d）\r\n",
        name, api, tag, cores, mem, kResW[ri], kResH[ri]);
    {
        WCHAR dir[MAX_PATH * 2];
        AvdDirOf(name, dir, MAX_PATH * 2);
        Log(L"       分区目录：%s\r\n", dir);
    }

    g_dlgAlive = FALSE;
    DestroyWindow(h);
}

static LRESULT CALLBACK DlgProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        DlgBuild(h);
        return 0;

    case WM_ERASEBKGND: {
        RECT rc;
        GetClientRect(h, &rc);
        FillRect((HDC)wp, &rc, g_faceBrush);
        return 1;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        SetBkMode(dc, TRANSPARENT);
        return (LRESULT)g_faceBrush;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDD_OK && HIWORD(wp) == BN_CLICKED) { DlgAccept(h); return 0; }
        if (LOWORD(wp) == IDD_CANCEL) { g_dlgAlive = FALSE; DestroyWindow(h); return 0; }
        return 0;

    case WM_CLOSE:
        g_dlgAlive = FALSE;
        DestroyWindow(h);
        return 0;

    case WM_DESTROY:
        g_dlgName = g_dlgImg = g_dlgCores = g_dlgMem = g_dlgRes = NULL;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void DoNewInstance(void)
{
    ScanImages();
    if (g_avCount <= 0) {
        WCHAR sdk[MAX_PATH * 2], tip[1024];
        SdkRoot(sdk, MAX_PATH * 2);
        StringCchPrintfW(tip, 1024,
            L"没有扫描到可用的系统镜像。\n\n"
            L"程序会读取：\n%s\\system-images\\android-<API>\\<tag>\\x86_64\\system.img\n\n"
            L"请把完整的镜像目录放进去（至少要有 system.img / vendor.img / "
            L"kernel-ranchu / ramdisk.img）。", sdk);
        MessageBoxW(g_main, tip, APP_TITLE, MB_ICONWARNING);
        return;
    }
    if (g_count >= MAX_INST) {
        MessageBoxW(g_main, L"实例数量已达上限（64 个）。", APP_TITLE, MB_ICONINFORMATION);
        return;
    }

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DlgProc;
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wc.lpszClassName = L"AOSP13InstDlgWnd";
    RegisterClassExW(&wc);

    int dw = 520, dh = 400;
    RECT mr;
    GetWindowRect(g_main, &mr);
    int x = mr.left + ((mr.right - mr.left) - dw) / 2;
    int y = mr.top + ((mr.bottom - mr.top) - dh) / 2;

    EnableWindow(g_main, FALSE);
    g_dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"AOSP13InstDlgWnd", L"新建实例（新建一个独立分区）",
                            WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                            x, y, dw, dh, g_main, NULL, g_inst, NULL);
    if (!g_dlg) { EnableWindow(g_main, TRUE); return; }

    /* 默认名：inst1、inst2… 自动避开重名 */
    {
        WCHAR cand[64];
        for (int n = 1; n < 1000; ++n) {
            StringCchPrintfW(cand, 64, L"inst%d", n);
            if (InstIndexByName(cand) < 0) break;
        }
        SetWindowTextW(g_dlgName, cand);
        SendMessageW(g_dlgName, EM_SETSEL, 0, -1);
    }

    g_dlgAlive = TRUE;
    MSG m;
    while (g_dlgAlive && GetMessageW(&m, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(g_dlg, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }

    EnableWindow(g_main, TRUE);
    SetActiveWindow(g_main);
    if (g_dlg) { DestroyWindow(g_dlg); g_dlg = NULL; }

    /* 刷新界面到新实例 */
    CurToUi();
    UpdateEnable();
    RefreshStatus();
    ConfigSave();
}

static void DoDelInstance(void)
{
    if (g_cur < 0 || g_cur >= g_count) return;
    INSTANCE* it = &g_list[g_cur];

    WCHAR tip[768], dir[MAX_PATH * 2];
    AvdDirOf(it->name, dir, MAX_PATH * 2);
    StringCchPrintfW(tip, 768,
        L"确定删除实例「%s」吗？\n\n"
        L"该分区里的所有用户数据（已装 App、设置、文件、快照）都会被删除，"
        L"系统镜像本身不受影响。\n\n%s",
        it->name, dir);
    if (MessageBoxW(g_main, tip, APP_TITLE, MB_ICONWARNING | MB_YESNO) != IDYES) return;

    Log(L"\r\n[实例] 正在删除：%s\r\n", it->name);
    RemoveInstance(g_cur);
    if (g_count > 0 && g_cur >= 0) StringCchCopyW(g_cfg.lastInst, 64, g_list[g_cur].name);
    else g_cfg.lastInst[0] = 0;
    ConfigSave();
    Log(L"[实例] 已删除。剩余 %d 个。\r\n", g_count);

    CurToUi();
    UpdateEnable();
    RefreshStatus();
}

/* ------------------------------------------------------------------ */
/* 动作                                                                */
/* ------------------------------------------------------------------ */
static void ShellOpen(const WCHAR* target)
{
    ShellExecuteW(g_main, L"open", target, NULL, NULL, SW_SHOWNORMAL);
}

static void DoStart(void)
{
    if (g_cur < 0 || g_cur >= g_count) {
        MessageBoxW(g_main, L"还没有实例。\n\n先点「新建实例」，选一套系统镜像，"
                            L"程序会为它建一个独立分区。", APP_TITLE, MB_ICONINFORMATION);
        return;
    }
    UiToCur();
    ConfigSave();

    WCHAR emu[MAX_PATH];
    if (!FindEmulator(emu, MAX_PATH)) {
        Log(L"[错误] 未检测到 Android Emulator（runtime\\android-sdk\\emulator\\emulator.exe）。\r\n");
        MessageBoxW(g_main,
            L"未检测到 Android SDK Emulator。\n\n"
            L"本版本为纯离线版，不提供联网下载。请使用完整便携包。",
            APP_TITLE, MB_ICONWARNING);
        return;
    }

    INSTANCE* it = &g_list[g_cur];
    if (!EnsureAvdOf(g_cur)) {
        WCHAR sdk[MAX_PATH * 2], tip[1024], dir[MAX_PATH * 2];
        SdkRoot(sdk, MAX_PATH * 2);
        InstImageDir(it->image, dir, MAX_PATH * 2);
        StringCchPrintfW(tip, 1024,
            L"实例「%s」绑定的系统镜像不存在：\n\n%s system.img\n\n"
            L"请把该镜像放进 runtime\\android-sdk\\system-images，"
            L"或新建一个绑定已装镜像的实例。\n\n当前 SDK：%s",
            it->name, dir, sdk);
        MessageBoxW(g_main, tip, APP_TITLE, MB_ICONWARNING);
        return;
    }

    /* 上一次异常退出常留下 netsimd.exe，它占着 gRPC 端口，
     * 下次启动 emulator 就卡在 "netsim startup" 那一行。 */
    {
        WCHAR k[256];
        StringCchPrintfW(k, 256, L"taskkill /f /im netsimd.exe");
        RunWaitCapture(k, 8000);
        StringCchPrintfW(k, 256, L"cmd /c netstat -ano ^| findstr :%d", EMU_PORT);
        if (RunWaitCapture(k, 8000) == 0)
            Log(L"[提示] 端口 %d 已被占用，可能是上次的 emulator 没退干净；"
                L"若启动卡住，请在任务管理器结束 emulator.exe / qemu-system-x86_64.exe。\r\n", EMU_PORT);
    }

    BuildCmd(g_cmd, 4096);
    if (!g_cmd[0]) { Log(L"[错误] 命令行构造失败。\r\n"); return; }

    Log(L"\r\n===== 启动实例：%s =====", it->name);
    {
        WCHAR brief[64], dir[MAX_PATH * 2];
        InstBrief(it, brief, 64);
        AvdDirOf(it->name, dir, MAX_PATH * 2);
        Log(L"\r\n系统：%s   数据：%s\r\n", brief, dir);
    }
    Log(L"命令：%s\r\n", g_cmd);

    if (!SpawnCapture(g_cmd)) {
        Log(L"[错误] 进程创建失败（%lu）。\r\n", GetLastError());
        MessageBoxW(g_main, L"无法启动模拟器进程，请查看日志。", APP_TITLE, MB_ICONERROR);
        return;
    }
    SetWindowTextW(g_main, L"AOSP13 X86 Player — 运行中");
    UpdateEnable();
    RefreshStatus();
}

static void DoStop(void)
{
    if (!g_running) return;
    Log(L"\r\n[信息] 正在关闭模拟器…\r\n");

    WCHAR adb[MAX_PATH];
    if (FindAdb(adb, MAX_PATH)) {
        WCHAR inner[1024];
        StringCchPrintfW(inner, 1024, L"\"%s\" -s emulator-%d emu kill", adb, EMU_PORT);
        RunWaitCapture(inner, 8000);
        for (int i = 0; i < 40 && g_running; ++i) {
            Sleep(100);
            MSG msg;
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
            if (WaitForSingleObject(g_pi.hProcess, 0) == WAIT_OBJECT_0) break;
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
        Log(L"[错误] 未找到 adb.exe（runtime\\android-sdk\\platform-tools\\adb.exe）。\r\n");
        return;
    }
    StringCchPrintfW(inner, 1024, L"\"%s\" devices", adb);
    Log(L"\r\n[ADB] %s\r\n", inner);
    RunWaitCapture(inner, 20000);

    StringCchPrintfW(inner, 1024, L"\"%s\" connect 127.0.0.1:%d", adb, EMU_PORT + 1);
    RunWaitCapture(inner, 20000);
    RefreshStatus();
}

/* ------------------------------------------------------------------ */
/* ARM 注入模块已停用 / disabled (#if 0)，源码保留以便回滚              */
/* ------------------------------------------------------------------ */
#if 0
/* 递归把本地目录推到远端目录（远端自动 mkdir -p，已存在则合并） */
static int PushTree(const WCHAR* adb, const WCHAR* localDir, const WCHAR* remoteDir)
{
    WCHAR pat[MAX_PATH * 2], cmd[4096];
    StringCchPrintfW(pat, MAX_PATH * 2, L"%s\\*", localDir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;

    StringCchPrintfW(cmd, 4096, L"\"%s\" -s emulator-%d shell mkdir -p \"%s\"",
                     adb, EMU_PORT, remoteDir);
    RunWaitCapture(cmd, 20000);

    int n = 0;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        WCHAR lp[MAX_PATH * 2], rp[MAX_PATH * 2];
        StringCchPrintfW(lp, MAX_PATH * 2, L"%s\\%s", localDir, fd.cFileName);
        StringCchPrintfW(rp, MAX_PATH * 2, L"%s/%s", remoteDir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            n += PushTree(adb, lp, rp);
        } else {
            StringCchPrintfW(cmd, 4096, L"\"%s\" -s emulator-%d push \"%s\" \"%s\"",
                             adb, EMU_PORT, lp, rp);
            RunWaitCapture(cmd, 120000);
            ++n;
            if ((n % 25) == 0) Log(L"[ARM]   已推送 %d 个文件…\r\n", n);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}

/* ------------------------------------------------------------------ */
/* /system 可写化：-writable-system 只是「允许」，并不等于已经 rw。      */
/* 必须 root → 等 adbd 回来 → remount → 实测能不能写。缺一步就全是      */
/* "Read-only file system"，push 会一个文件都进不去。                   */
/* ------------------------------------------------------------------ */
static int AdbSh(const WCHAR* adb, const LPCWSTR shcmd, DWORD timeoutMs)
{
    WCHAR cmd[4096];
    StringCchPrintfW(cmd, 4096, L"\"%s\" -s emulator-%d shell \"%s\"",
                     adb, EMU_PORT, shcmd);
    return (int)RunWaitCapture(cmd, timeoutMs);
}

static BOOL WaitBootCompleted(const WCHAR* adb, int maxSec)
{
    for (int i = 0; i < maxSec; ++i) {
        Sleep(1000);
        if (AdbSh(adb, L"getprop sys.boot_completed | grep -q 1", 8000) == 0)
            return TRUE;
    }
    return FALSE;
}

static BOOL SystemRwTest(const WCHAR* adb)
{
    /* 真写一个文件才算数：mount 表里写着 rw 也可能实际写不进去 */
    return AdbSh(adb, L"touch /system/.rwtest", 20000) == 0;
}

static BOOL EnsureSystemRw(const WCHAR* adb)
{
    WCHAR cmd[4096];

    Log(L"[ARM] 1/4 申请 root…\r\n");
    StringCchPrintfW(cmd, 4096, L"\"%s\" -s emulator-%d root", adb, EMU_PORT);
    RunWaitCapture(cmd, 30000);

    /* adbd 重启期间设备会 offline，必须等它回来并确认真的是 uid=0 */
    Log(L"[ARM] 2/4 等 adbd 回来…\r\n");
    BOOL isRoot = FALSE;
    for (int i = 0; i < 40 && !isRoot; ++i) {
        Sleep(500);
        StringCchPrintfW(cmd, 4096, L"\"%s\" -s emulator-%d wait-for-device", adb, EMU_PORT);
        RunWaitCapture(cmd, 8000);
        if (AdbSh(adb, L"id | grep -q uid=0", 8000) == 0) isRoot = TRUE;
    }
    if (!isRoot) {
        Log(L"[ARM] ❌ 拿不到 root（adbd 仍是 shell 用户），这个镜像注入不了。\r\n");
        return FALSE;
    }
    Log(L"[ARM]   root 已就位。\r\n");

    Log(L"[ARM] 3/4 把 /system 挂成可写…\r\n");
    if (SystemRwTest(adb)) {
        Log(L"[ARM]   已经是 rw，跳过 remount。\r\n");
        return TRUE;
    }

    /* 顺序很重要：先直接重挂。实测这条在 emulator 上最快也最可靠，
     * 而 adb remount 只是登记 overlayfs、还要求重启，重启又被快照吃掉。 */
    AdbSh(adb, L"mount -o rw,remount /system", 20000);
    if (SystemRwTest(adb)) { Log(L"[ARM]   mount -o rw,remount /system 成功。\r\n"); return TRUE; }

    StringCchPrintfW(cmd, 4096, L"\"%s\" -s emulator-%d remount", adb, EMU_PORT);
    RunWaitCapture(cmd, 90000);
    if (SystemRwTest(adb)) { Log(L"[ARM]   adb remount 成功。\r\n"); return TRUE; }

    AdbSh(adb, L"mount -o rw,remount /", 20000);
    if (SystemRwTest(adb)) { Log(L"[ARM]   mount -o rw,remount / 成功。\r\n"); return TRUE; }

    AdbSh(adb, L"mount -o rw,remount -t ext4 /dev/block/dm-4 /system", 20000);
    if (SystemRwTest(adb)) { Log(L"[ARM]   按 dm 设备重挂成功。\r\n"); return TRUE; }

    Log(L"[ARM] ❌ /system 仍然是只读，注入已中止（没有写坏任何东西）。\r\n"
        L"       已试：mount -o rw,remount /system → adb remount → mount -o rw,remount / → dm 设备。\r\n"
        L"       剩下的可能：\r\n"
        L"       1) 勾了「系统分区可写」但这次启动是加载快照起来的，挂载状态来自快照 —— 取消勾选快速启动再启动；\r\n"
        L"       2) 这个实例的 system 镜像本身被标记只读。\r\n");
    return FALSE;
}



/* 注入 ARM 转译：自动识别两种包结构
 *   A) <运行目录>\armtrans-a13\{ndk|houdini}\payload\system   （Android 13 适配版，推荐）
 *   B) <运行目录>\armtrans\payload\system                     （旧版，Android 11 提取）
 * 统一流程：lib / lib64 / bin / etc 四棵树整推，属性由设备端脚本按模式写。 */
static void DoInjectArm(void)
{
    if (g_cur < 0 || g_cur >= g_count) {
        Log(L"[ARM] 还没有选中实例。\r\n");
        return;
    }
    INSTANCE* it = &g_list[g_cur];

    WCHAR adb[MAX_PATH];
    if (!FindAdb(adb, MAX_PATH)) {
        Log(L"[错误] 未找到 adb.exe（runtime\\android-sdk\\platform-tools\\adb.exe）。\r\n");
        return;
    }
    if (!g_running) {
        Log(L"[ARM] 请先点「启动系统」进入桌面，再执行注入。\r\n");
        return;
    }
    if (!it->writable) {
        Log(L"[ARM] 当前实例没有启用「系统分区可写」。\r\n"
            L"      勾选该选项后重新启动系统，再回来注入。\r\n");
        return;
    }

    WCHAR base[MAX_PATH * 2], ndkP[MAX_PATH * 2], houP[MAX_PATH * 2];
    WCHAR payload[MAX_PATH * 2], probe[MAX_PATH * 2];
    const WCHAR* mode = L"ndk";

    StringCchPrintfW(base, MAX_PATH * 2, L"%s\\armtrans-a13", g_cfg.datadir);
    StringCchPrintfW(ndkP, MAX_PATH * 2, L"%s\\ndk\\payload", base);
    StringCchPrintfW(houP, MAX_PATH * 2, L"%s\\houdini\\payload", base);

    StringCchPrintfW(probe, MAX_PATH * 2, L"%s\\system\\lib\\libndk_translation.so", ndkP);
    BOOL hasNdk = FileExists(probe);
    StringCchPrintfW(probe, MAX_PATH * 2, L"%s\\system\\lib\\libhoudini.so", houP);
    BOOL hasHou = FileExists(probe);

    if (hasNdk && hasHou) {
        int r = MessageBoxW(g_main,
            L"检测到两套 ARM 转译（Android 13 适配版），二选一：\n\n"
            L"【是】 = NDK Translation（AMD 机器推荐）\n"
            L"【否】 = Intel Houdini（Intel 机器推荐，兼容面更宽）\n"
            L"【取消】 = 先不装\n\n"
            L"两个不要同时装，会互相抢 native.bridge。",
            APP_TITLE, MB_ICONQUESTION | MB_YESNOCANCEL);
        if (r == IDCANCEL) return;
        if (r == IDNO) {
            StringCchCopyW(payload, MAX_PATH * 2, houP);
            mode = L"houdini";
        } else {
            StringCchCopyW(payload, MAX_PATH * 2, ndkP);
        }
    } else if (hasNdk) {
        StringCchCopyW(payload, MAX_PATH * 2, ndkP);
    } else if (hasHou) {
        StringCchCopyW(payload, MAX_PATH * 2, houP);
        mode = L"houdini";
    } else {
        /* 旧结构或用户自定义目录 */
        StringCchPrintfW(payload, MAX_PATH * 2, L"%s\\armtrans\\payload", g_cfg.datadir);
        StringCchPrintfW(probe, MAX_PATH * 2,
                         L"%s\\system\\lib\\libndk_translation.so", payload);
        if (!FileExists(probe)) {
            BROWSEINFOW bi;
            ZeroMemory(&bi, sizeof(bi));
            bi.hwndOwner = g_main;
            bi.lpszTitle = L"没在运行目录找到 armtrans-a13，请手工选择模块目录"
                           L"（解开压缩包后的 armtrans-a13 或 armtrans 文件夹）";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
            if (!pidl) return;
            WCHAR pick[MAX_PATH];
            BOOL got = SHGetPathFromIDListW(pidl, pick);
            CoTaskMemFree(pidl);
            if (!got) return;

            WCHAR t1[MAX_PATH * 2], t2[MAX_PATH * 2], t3[MAX_PATH * 2];
            StringCchPrintfW(t1, MAX_PATH * 2, L"%s\\ndk\\payload\\system\\lib\\libndk_translation.so", pick);
            StringCchPrintfW(t2, MAX_PATH * 2, L"%s\\houdini\\payload\\system\\lib\\libhoudini.so", pick);
            StringCchPrintfW(t3, MAX_PATH * 2, L"%s\\payload\\system\\lib\\libndk_translation.so", pick);
            if (FileExists(t1) && FileExists(t2)) {
                StringCchCopyW(base, MAX_PATH * 2, pick);
                StringCchPrintfW(ndkP, MAX_PATH * 2, L"%s\\ndk\\payload", base);
                StringCchPrintfW(houP, MAX_PATH * 2, L"%s\\houdini\\payload", base);
                int r = MessageBoxW(g_main,
                    L"选哪套？\n\n【是】NDK Translation（AMD）\n【否】Intel Houdini（Intel）",
                    APP_TITLE, MB_ICONQUESTION | MB_YESNO);
                if (r == IDNO) { StringCchCopyW(payload, MAX_PATH*2, houP); mode = L"houdini"; }
                else           { StringCchCopyW(payload, MAX_PATH*2, ndkP); }
            } else if (FileExists(t2)) {
                StringCchPrintfW(payload, MAX_PATH * 2, L"%s\\houdini\\payload", pick);
                mode = L"houdini";
            } else if (FileExists(t1)) {
                StringCchPrintfW(payload, MAX_PATH * 2, L"%s\\ndk\\payload", pick);
            } else if (FileExists(t3)) {
                StringCchCopyW(payload, MAX_PATH * 2, pick);
            } else {
                Log(L"[ARM] 这个目录里找不到 payload\\system\\lib\\libndk_translation.so，"
                    L"请选对目录。\r\n");
                return;
            }
        }
    }

    WCHAR tip[512];
    StringCchPrintfW(tip, 512,
        L"将把 ARM 转译（%s）写入当前实例的 /system，然后重启一次系统生效。\n\n继续吗？",
        mode);
    if (MessageBoxW(g_main, tip, APP_TITLE, MB_ICONQUESTION | MB_YESNO) != IDYES)
        return;

    Log(L"\r\n[ARM] 注入 %s 到实例「%s」…\r\n", mode, it->name);
    Log(L"[ARM] 模块：%s\r\n", payload);
    Log(L"[ARM] 过程中窗口可以移动/滚动日志，但按钮会锁住；"
        L"ndk 约 40 秒，houdini 约 1~3 分钟（文件多）。\r\n");
    g_injecting = TRUE;
    UpdateEnable();

    WCHAR cmd[4096], src[MAX_PATH * 2];

    /* 1) root + remount：必须先真正可写，否则后面每个文件都会
     *    "Read-only file system"（v1.3.2 之前的版本就是死在这一步） */
    if (!EnsureSystemRw(adb)) {
        g_injecting = FALSE;
        UpdateEnable();
        return;
    }

    /* 2) 目录准备：清掉旧的 arm 运行库，避免残留混版 */
    AdbSh(adb, L"rm -f /system/.rwtest", 10000);
    if (AdbSh(adb, L"mkdir -p /system/lib /system/lib64 /system/bin "
                   L"/system/etc/binfmt_misc /system/etc/init", 20000) != 0) {
        Log(L"[ARM] ❌ 建目录失败，/system 还是写不进去，中止。\r\n");
        g_injecting = FALSE;
        UpdateEnable();
        return;
    }
    StringCchPrintfW(cmd, 4096,
        L"\"%s\" -s emulator-%d shell rm -rf /system/lib/arm /system/lib64/arm64 "
        L"/system/bin/arm /system/bin/arm64", adb, EMU_PORT);
    RunWaitCapture(cmd, 30000);

    /* 3) 四棵树整推（lib 含 arm/ 与 *.so，bin 含 arm/ arm64/ 与可执行，etc 含规则） */
    int n = 0, t = 0;
    StringCchPrintfW(src, MAX_PATH * 2, L"%s\\system\\lib", payload);
    t = PushTree(adb, src, L"/system/lib");     n += t; Log(L"[ARM] /system/lib：%d\r\n", t);
    StringCchPrintfW(src, MAX_PATH * 2, L"%s\\system\\lib64", payload);
    if (DirExists(src)) { t = PushTree(adb, src, L"/system/lib64"); n += t; Log(L"[ARM] /system/lib64：%d\r\n", t); }
    StringCchPrintfW(src, MAX_PATH * 2, L"%s\\system\\bin", payload);
    if (DirExists(src)) { t = PushTree(adb, src, L"/system/bin"); n += t; Log(L"[ARM] /system/bin：%d\r\n", t); }
    StringCchPrintfW(src, MAX_PATH * 2, L"%s\\system\\etc", payload);
    if (DirExists(src)) { t = PushTree(adb, src, L"/system/etc"); n += t; Log(L"[ARM] /system/etc：%d\r\n", t); }
    Log(L"[ARM] 共推送 %d 个文件。\r\n", n);

    /* 4) 设备端写属性（ABI 清单 + native bridge，按模式分叉）+ 权限 + SELinux */
    {
        static const char kSh[] =
            "set -e\n"
            "MODE=${1:-ndk}\n"
            "if [ ! -f /system/build.prop.orig ]; then cp -f /system/build.prop /system/build.prop.orig; fi\n"
            "sp(){ k=$1; v=$2; "
            "if grep -q \"^$k=\" /system/build.prop; then "
            "sed -i \"s|^$k=.*|$k=$v|\" /system/build.prop; "
            "else echo \"$k=$v\" >> /system/build.prop; fi; }\n"
            "AB=x86_64,x86,arm64-v8a,armeabi-v7a,armeabi\n"
            "AB32=x86,armeabi-v7a,armeabi\n"
            "AB64=x86_64,arm64-v8a\n"
            "sp ro.product.cpu.abilist \"$AB\"\n"
            "sp ro.product.cpu.abilist32 \"$AB32\"\n"
            "sp ro.product.cpu.abilist64 \"$AB64\"\n"
            "for P in system vendor odm product system_ext; do\n"
            "  K=ro.$P.product\n"
            "  sp $K.cpu.abilist \"$AB\"\n"
            "  sp $K.cpu.abilist32 \"$AB32\"\n"
            "  sp $K.cpu.abilist64 \"$AB64\"\n"
            "done\n"
            "sp ro.dalvik.vm.isa.arm x86\n"
            "sp ro.dalvik.vm.isa.arm64 x86_64\n"
            "sp ro.enable.native.bridge.exec 1\n"
            "if [ \"$MODE\" = houdini ]; then\n"
            "  sp ro.dalvik.vm.native.bridge libhoudini.so\n"
            "  sp ro.enable.native.bridge.exec64 1\n"
            "  sp ro.vendor.enable.native.bridge.exec 1\n"
            "  sp ro.vendor.enable.native.bridge.exec64 1\n"
            "  chmod 755 /system/bin/houdini /system/bin/houdini64 2>/dev/null || true\n"
            "  chmod 644 /system/lib/libhoudini.so /system/lib64/libhoudini.so 2>/dev/null || true\n"
            "  restorecon -R /system/lib /system/lib64 /system/bin /system/etc/binfmt_misc "
            "/system/etc/init/houdini.rc 2>/dev/null || true\n"
            "else\n"
            "  sp ro.dalvik.vm.native.bridge libndk_translation.so\n"
            "  sp ro.ndk_translation.version 0.2.3\n"
            "  chmod 644 /system/lib/libndk_translation*.so 2>/dev/null || true\n"
            "  chmod 644 /system/lib64/libndk_translation*.so 2>/dev/null || true\n"
            "  chmod 755 /system/bin/arm/* /system/bin/arm64/* 2>/dev/null || true\n"
            "  chmod 755 /system/bin/ndk_translation_program_runner_binfmt_misc* 2>/dev/null || true\n"
            "  restorecon -R /system/lib /system/lib64 /system/bin/arm /system/bin/arm64 "
            "/system/etc/binfmt_misc /system/etc/init/ndk_translation.rc 2>/dev/null || true\n"
            "fi\n"
            "echo ARM_PATCH_OK\n";
        WCHAR shPath[MAX_PATH * 2];
        PathJoin(shPath, MAX_PATH * 2, g_cfg.datadir, L"armtrans_inject.sh");
        FILE* fp = NULL;
        if (_wfopen_s(&fp, shPath, L"wb") == 0 && fp) {
            fwrite(kSh, 1, sizeof(kSh) - 1, fp);
            fclose(fp);
        }
        StringCchPrintfW(cmd, 4096,
            L"\"%s\" -s emulator-%d push \"%s\" /data/local/tmp/armtrans_inject.sh",
            adb, EMU_PORT, shPath);
        RunWaitCapture(cmd, 30000);

        StringCchPrintfW(cmd, 4096,
            L"\"%s\" -s emulator-%d shell sh /data/local/tmp/armtrans_inject.sh %s",
            adb, EMU_PORT, mode);
        RunWaitCapture(cmd, 90000);
    }

    /* 5) 落地校验：没真正写进去就别报「完成」 */
    {
        BOOL okBridge = (mode[0] == L'h')
            ? (AdbSh(adb, L"test -f /system/lib/libhoudini.so", 15000) == 0)
            : (AdbSh(adb, L"test -f /system/lib/libndk_translation.so", 15000) == 0);
        BOOL okProp = (AdbSh(adb, L"grep -q 'abilist64=.*arm64-v8a' /system/build.prop", 15000) == 0);
        if (!okBridge || !okProp) {
            Log(L"[ARM] ❌ 校验没通过：%s%s\r\n",
                okBridge ? L"" : L"桥接库没落地；",
                okProp   ? L"" : L"build.prop 没改到；");
            Log(L"[ARM]   上一条 adb 报错就是原因，把日志发我。\r\n");
            g_injecting = FALSE;
            UpdateEnable();
            return;
        }
        Log(L"[ARM]   校验通过：桥接库已落地，build.prop 的 abilist 已含 arm64-v8a。\r\n");
    }

    Log(L"[ARM] 注入完成（%s）。\r\n", mode);
    Log(L"[ARM] 请「停止」再「启动系统」让它生效（abilist 是 ro 属性，不重启读不到）。\r\n");
    Log(L"[ARM] 验证：adb shell getprop ro.dalvik.vm.native.bridge\r\n");
    Log(L"[ARM]      应输出 %s\r\n", mode[0] == L'h' ? L"libhoudini.so" : L"libndk_translation.so");
    Log(L"[ARM] 验证：adb shell getprop ro.product.cpu.abilist（应含 arm64-v8a）\r\n");

    g_injecting = FALSE;
    UpdateEnable();
}

/* 卸载 ARM 转译：把 /system 恢复成注入前的样子。
 * 用到两种情况：注入后开不了机要回滚；或者想换另一套（ndk <-> houdini）。 */
static void DoRemoveArm(void)
{
    if (g_injecting) { Log(L"[ARM] 注入进行中，稍等…\r\n"); return; }
    if (g_cur < 0 || g_cur >= g_count) { Log(L"[ARM] 还没有选中实例。\r\n"); return; }
    INSTANCE* it = &g_list[g_cur];

    WCHAR adb[MAX_PATH];
    if (!FindAdb(adb, MAX_PATH)) {
        Log(L"[错误] 未找到 adb.exe。\r\n");
        return;
    }
    if (!g_running) {
        Log(L"[ARM] 请先「启动系统」进桌面，再卸载。\r\n");
        return;
    }
    if (!it->writable) {
        Log(L"[ARM] 先勾「系统分区可写」并重新启动，再卸载。\r\n");
        return;
    }
    if (MessageBoxW(g_main,
            L"把 /system 里已注入的 ARM 转译全部清掉，build.prop 恢复成注入前？\n\n"
            L"清完「停止 → 再启动」，系统就回到纯 x86_64。\n"
            L"已装的应用不受影响。",
            APP_TITLE, MB_ICONQUESTION | MB_YESNO) != IDYES)
        return;

    Log(L"\r\n[ARM] 卸载转译…\r\n");
    g_injecting = TRUE;
    UpdateEnable();

    if (!EnsureSystemRw(adb)) { g_injecting = FALSE; UpdateEnable(); return; }

    static const char kSh[] =
        "set -e\n"
        "rm -rf /system/lib/arm /system/lib64/arm64 /system/bin/arm /system/bin/arm64 2>/dev/null || true\n"
        "rm -rf /system/etc/binfmt_misc 2>/dev/null || true\n"
        "rm -f /system/lib/libndk_translation*.so /system/lib64/libndk_translation*.so 2>/dev/null || true\n"
        "rm -f /system/lib/libhoudini.so /system/lib64/libhoudini.so 2>/dev/null || true\n"
        "rm -f /system/bin/houdini /system/bin/houdini64 2>/dev/null || true\n"
        "rm -f /system/etc/init/ndk_translation.rc /system/etc/init/houdini.rc 2>/dev/null || true\n"
        "if [ -f /system/build.prop.orig ]; then\n"
        "  cp -f /system/build.prop.orig /system/build.prop\n"
        "else\n"
        "  sed -i -e '/^ro\\.dalvik\\.vm\\.native\\.bridge/d' "
        "-e '/native\\.bridge\\.exec/d' "
        "-e '/^ro\\.dalvik\\.vm\\.isa\\.arm/d' "
        "-e '/^ro\\.ndk_translation/d' "
        "-e '/\\.cpu\\.abilist=/s/,[^=]*arm64-v8a[^=]*//' /system/build.prop\n"
        "fi\n"
        "grep -c arm64-v8a /system/build.prop > /data/local/tmp/at_cnt 2>/dev/null || true\n"
        "echo ARM_REMOVE_OK\n";

    WCHAR shPath[MAX_PATH * 2], cmd[4096];
    PathJoin(shPath, MAX_PATH * 2, g_cfg.datadir, L"armtrans_remove.sh");
    FILE* fp = NULL;
    if (_wfopen_s(&fp, shPath, L"wb") == 0 && fp) {
        fwrite(kSh, 1, sizeof(kSh) - 1, fp);
        fclose(fp);
    }
    StringCchPrintfW(cmd, 4096,
        L"\"%s\" -s emulator-%d push \"%s\" /data/local/tmp/armtrans_remove.sh",
        adb, EMU_PORT, shPath);
    RunWaitCapture(cmd, 30000);
    StringCchPrintfW(cmd, 4096,
        L"\"%s\" -s emulator-%d shell sh /data/local/tmp/armtrans_remove.sh",
        adb, EMU_PORT);
    RunWaitCapture(cmd, 90000);

    {
        BOOL gone  = (AdbSh(adb, L"test ! -d /system/lib/arm", 15000) == 0);
        BOOL clean = (AdbSh(adb, L"grep -q arm64-v8a /system/build.prop", 15000) != 0);
        Log(L"[ARM] %s%s\r\n",
            gone  ? L"arm 运行库已清空。" : L"arm 运行库还在（可能被占用）。",
            clean ? L"build.prop 已不含 arm64-v8a。" : L"build.prop 仍含 arm64，可能 .orig 不存在。");
    }
    Log(L"[ARM] 卸载完成。请「停止」再「启动系统」。\r\n");

    g_injecting = FALSE;
    UpdateEnable();
}

#endif  /* ARM 注入模块结束 */

/* 重置 = 只清当前实例的数据分区与快照，其它实例不受影响 */
static void DoWipe(void)
{
    if (g_injecting) { Log(L"[ARM] 注入进行中，稍等…\r\n"); return; }
    if (g_cur < 0 || g_cur >= g_count) return;
    UiToCur(); ConfigSave();
    if (g_running) { Log(L"[错误] 请先停止模拟器。\r\n"); return; }

    WCHAR tip[512];
    StringCchPrintfW(tip, 512,
        L"确定重置实例「%s」吗？\n\n只清空这个分区的用户数据（App / 设置 / 文件 / 快照），"
        L"其它实例不动。", g_list[g_cur].name);
    if (MessageBoxW(g_main, tip, APP_TITLE, MB_ICONWARNING | MB_YESNO) != IDYES) return;

    WCHAR dir[MAX_PATH * 2], f[MAX_PATH * 2];
    AvdDirOf(g_list[g_cur].name, dir, MAX_PATH * 2);
    StringCchPrintfW(f, MAX_PATH * 2, L"%s\\userdata-qemu.img", dir); DeleteFileW(f);
    StringCchPrintfW(f, MAX_PATH * 2, L"%s\\cache.img", dir);          DeleteFileW(f);
    StringCchPrintfW(f, MAX_PATH * 2, L"%s\\snapshot.lock", dir);      DeleteFileW(f);

    WCHAR snap[MAX_PATH * 2 + 2];
    ZeroMemory(snap, sizeof(snap));
    StringCchPrintfW(snap, MAX_PATH * 2, L"%s\\snapshots", dir);
    SHFILEOPSTRUCTW op;
    ZeroMemory(&op, sizeof(op));
    op.wFunc  = FO_DELETE;
    op.pFrom  = snap;
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    SHFileOperationW(&op);

    Log(L"[信息] 已重置实例 %s（下次启动为全新分区）。\r\n", g_list[g_cur].name);
}

static void DoOpenInstDir(void)
{
    WCHAR dir[MAX_PATH * 2], root[MAX_PATH * 2];
    if (g_cur >= 0 && g_cur < g_count) {
        AvdDirOf(g_list[g_cur].name, dir, MAX_PATH * 2);
        if (DirExists(dir)) { ShellOpen(dir); return; }
    }
    InstRoot(root, MAX_PATH * 2);
    MakeDirs(root);
    ShellOpen(root);
}

static void ShowAbout(void)
{
    MessageBoxW(g_main,
        APP_VER L"  ·  Android AOSP on x86_64 PC\n\n"
        L"引擎：Android SDK Emulator（AOSP x86_64 系统镜像）\n"
        L"模型：实例 = 一个独立分区。每个实例有自己的系统镜像、\r\n"
        L"      自己的 userdata / cache / 快照 / 硬件参数，互不覆盖。\n\n"
        L"无第三方运行时依赖，单文件绿色便携；便携包内自带引擎与镜像，可完全离线。\n\n"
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
/* 主窗口过程                                                          */
/* ------------------------------------------------------------------ */
static void LogInstanceInventory(void)
{
    Log(L"实例：%d 个\r\n", g_count);
    for (int i = 0; i < g_count; ++i) {
        WCHAR brief[64], dir[MAX_PATH * 2];
        InstBrief(&g_list[i], brief, 64);
        AvdDirOf(g_list[i].name, dir, MAX_PATH * 2);
        Log(L"  %c %-12s %-18s %s\r\n",
            (i == g_cur) ? L'*' : L' ', g_list[i].name, brief,
            DirExists(dir) ? dir : L"［分区目录缺失，启动时重建］");
    }
    if (g_count == 0) Log(L"  （还没有实例，点「新建实例」）\r\n");

    ScanImages();
    Log(L"可用系统镜像：%d 套\r\n", g_avCount);
    for (int i = 0; i < g_avCount; ++i) Log(L"  %s\r\n", g_avLabel[i]);
    if (!g_avCount) Log(L"  （无，请检查 runtime\\android-sdk\\system-images）\r\n");
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        g_main = hwnd;
        g_faceBrush  = CreateSolidBrush(GetSysColor(COLOR_3DFACE));
        g_whiteBrush = CreateSolidBrush(RGB(255, 255, 255));
        BuildFonts();

        HWND gb = CreateWindowExW(0, L"BUTTON", L"  运行参数 Configuration  ",
                    WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)101, g_inst, NULL);
        SendMessageW(gb, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

        g_lblData = MkCtl(L"STATIC", L"运行目录", SS_LEFT, 0);
        g_edData  = MkCtl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, ID_ED_DATA);
        g_btnData = MkCtl(L"BUTTON", L"浏览…", BS_PUSHBUTTON, ID_BTN_DATA);

        g_lblInst = MkCtl(L"STATIC", L"实例（分区）", SS_LEFT, 0);
        g_cbInst  = MkCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, ID_CB_INST);
        g_btnNew  = MkCtl(L"BUTTON", L"新建实例…", BS_PUSHBUTTON, ID_BTN_NEW);
        g_btnDel  = MkCtl(L"BUTTON", L"删除", BS_PUSHBUTTON, ID_BTN_DEL);

        g_lblCores = MkCtl(L"STATIC", L"CPU 核心", SS_LEFT, 0);
        g_cbCores  = MkCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, ID_CB_CORES);
        ComboFill(g_cbCores, kCoresItems, CORES_COUNT);

        g_lblMem = MkCtl(L"STATIC", L"内存 (MB)", SS_LEFT, 0);
        g_cbMem  = MkCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, ID_CB_MEM);
        ComboFill(g_cbMem, kMemItems, MEM_COUNT);

        g_lblRes = MkCtl(L"STATIC", L"分辨率", SS_LEFT, 0);
        g_cbRes  = MkCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, ID_CB_RES);
        ComboFill(g_cbRes, kResLabel, RES_COUNT);

        g_lblGpu = MkCtl(L"STATIC", L"显卡", SS_LEFT, 0);
        g_cbGpu  = MkCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST, ID_CB_GPU);
        ComboFill(g_cbGpu, kGpuEmu, GPU_COUNT);

        g_btnStart  = MkCtl(L"BUTTON", L"▶  启动系统", BS_PUSHBUTTON, ID_BTN_START);
        g_btnStop   = MkCtl(L"BUTTON", L"■  停止", BS_PUSHBUTTON, ID_BTN_STOP);
        g_btnAdb    = MkCtl(L"BUTTON", L"ADB 连接", BS_PUSHBUTTON, ID_BTN_ADB);
        g_btnWipe   = MkCtl(L"BUTTON", L"重置系统", BS_PUSHBUTTON, ID_BTN_WIPE);
        g_btnOpen   = MkCtl(L"BUTTON", L"打开分区目录", BS_PUSHBUTTON, ID_BTN_OPEN);

        g_chkWritable = MkCtl(L"BUTTON", L"系统分区可写",
                              BS_AUTOCHECKBOX, ID_CHK_WRITABLE);
        g_chkQuick    = MkCtl(L"BUTTON", L"快速启动（快照）",
                              BS_AUTOCHECKBOX, ID_CHK_QUICK);

        g_status = MkCtl(L"STATIC", L"", SS_LEFT, ID_STATUS);
        if (g_fontBold) SendMessageW(g_status, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

        g_log = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                    WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                    0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_LOG, g_inst, NULL);
        SendMessageW(g_log, WM_SETFONT, (WPARAM)g_font, TRUE);
        SendMessageW(g_log, EM_SETLIMITTEXT, 0x7FFFFFF0, 0);

        ConfigLoad();
        LoadInstances();

        /* 首次运行（无实例）时，用第一套可用镜像自动建一个 default 实例，开箱可用 */
        if (g_count == 0) {
            ScanImages();
            if (g_avCount > 0) {
                CreateInstance(L"default", g_avId[0], 4, 4096, 1280, 800, 240, L"host");
            }
        }

        CurToUi();
        UpdateEnable();
        RefreshStatus();
        Layout(1080, 720);

        Log(L"AOSP13 X86 Player " APP_VER L"  —  Android AOSP on x86_64 PC\r\n");
        Log(L"模型：实例 = 独立分区（各自的系统镜像 / userdata / 快照 / 参数）\r\n");
        Log(L"运行目录：%s%s\r\n", g_cfg.datadir, IsPortable() ? L"（便携模式：使用包内运行时）" : L"");
        {
            WCHAR root[MAX_PATH * 2];
            InstRoot(root, MAX_PATH * 2);
            Log(L"分区根目录：%s\r\n", root);
        }
        if (!IsPortable())
            Log(L"[警告] 未找到 runtime\\android-sdk，纯离线版需要完整便携包才能启动。\r\n");
        LogInstanceInventory();
        Log(L"\r\n");
        return 0;
    }

    case WM_SIZE:
        if (g_log) Layout(LOWORD(lp), HIWORD(lp));
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize.x = 1020;
        mm->ptMinTrackSize.y = 620;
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

        if (id == ID_BTN_DATA && code == BN_CLICKED) {
            BROWSEINFOW bi;
            ZeroMemory(&bi, sizeof(bi));
            bi.hwndOwner = hwnd;
            bi.lpszTitle = L"选择运行目录（存放引擎、系统镜像与所有实例分区）";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
            if (pidl) {
                WCHAR path[MAX_PATH];
                if (SHGetPathFromIDListW(pidl, path)) {
                    WCHAR oldData[MAX_PATH];
                    StringCchCopyW(oldData, MAX_PATH, g_cfg.datadir);
                    StringCchCopyW(g_cfg.datadir, MAX_PATH, path);
                    if (_wcsicmp(oldData, g_cfg.datadir)) {
                        /* 换了运行目录：实例登记表跟着换 */
                        WCHAR avdRoot[MAX_PATH * 2], sdk[MAX_PATH * 2];
                        InstRoot(avdRoot, MAX_PATH * 2);
                        MakeDirs(avdRoot);
                        SetEnvironmentVariableW(L"ANDROID_AVD_HOME", avdRoot);
                        SdkRoot(sdk, MAX_PATH * 2);
                        if (DirExists(sdk)) {
                            SetEnvironmentVariableW(L"ANDROID_SDK_ROOT", sdk);
                            SetEnvironmentVariableW(L"ANDROID_HOME", sdk);
                        }
                        LoadInstances();
                        Log(L"[设置] 运行目录已切换：%s\r\n", g_cfg.datadir);
                    }
                    ConfigSave();
                    CurToUi();
                    UpdateEnable();
                    RefreshStatus();
                }
                CoTaskMemFree(pidl);
            }
            return 0;
        }

        if (id == ID_CB_INST && code == CBN_SELCHANGE) {
            int i = (int)SendMessageW(g_cbInst, CB_GETCURSEL, 0, 0);
            if (i >= 0 && i < g_count && i != g_cur) {
                UiToCur();                       /* 先存旧实例的改动 */
                g_cur = i;
                StringCchCopyW(g_cfg.lastInst, 64, g_list[i].name);
                ConfigSave();
                CurToUi();
                Log(L"[实例] 已切换：%s\r\n", g_list[i].name);
                RefreshStatus();
            }
            return 0;
        }

        switch (id) {
        case ID_BTN_NEW:   if (code == BN_CLICKED) DoNewInstance(); break;
        case ID_BTN_DEL:   if (code == BN_CLICKED) DoDelInstance(); break;
        case ID_BTN_START: if (code == BN_CLICKED) DoStart(); break;
        case ID_BTN_STOP:  if (code == BN_CLICKED) DoStop();  break;
        case ID_BTN_ADB:   if (code == BN_CLICKED) DoAdb();   break;
        case ID_BTN_WIPE:  if (code == BN_CLICKED) DoWipe();  break;
        case ID_BTN_OPEN:  if (code == BN_CLICKED) DoOpenInstDir(); break;
        case ID_CHK_QUICK:
            if (code == BN_CLICKED) { UiToCur(); ConfigSave(); }
            break;
        case ID_CHK_WRITABLE:
            if (code == BN_CLICKED) UiToCur();
            break;

        case IDM_EXIT:     PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
        case IDM_OPENDIR:  DoOpenInstDir(); break;
        case IDM_OPENCE: {
            WCHAR p[MAX_PATH * 2];
            ConfigSave();
            ConfigPath(p, MAX_PATH * 2);
            ShellOpen(p);
            break;
        }
        case IDM_CLEARLOG: SetWindowTextW(g_log, L""); break;
        case IDM_START:    DoStart(); break;
        case IDM_STOP:     DoStop();  break;
        case IDM_ADB:      DoAdb();   break;
        case IDM_NEWINST:  DoNewInstance(); break;
        case IDM_DELINST:  DoDelInstance(); break;
        case IDM_HELP:     ShowHelp(); break;
        case IDM_ABOUT:    ShowAbout(); break;
        default: break;
        }
        return 0;
    }

    case WM_CLOSE:
        if (g_running) {
            if (MessageBoxW(hwnd, L"模拟器正在运行，确定要退出吗？\n\n（会强制关闭模拟器）",
                            APP_TITLE, MB_ICONQUESTION | MB_YESNO) != IDYES)
                return 0;
            DoStop();
        }
        UiToCur();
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
    ConfigLoad();

    /* SDK 与 AVD 根都指向包内，AVD 不再散落到 %USERPROFILE% */
    {
        WCHAR sdk[MAX_PATH * 2], avdRoot[MAX_PATH * 2];
        SdkRoot(sdk, MAX_PATH * 2);
        if (DirExists(sdk)) {
            SetEnvironmentVariableW(L"ANDROID_SDK_ROOT", sdk);
            SetEnvironmentVariableW(L"ANDROID_HOME", sdk);
        }
        InstRoot(avdRoot, MAX_PATH * 2);
        MakeDirs(avdRoot);              /* 首次运行时目录还不存在，必须先建 */
        SetEnvironmentVariableW(L"ANDROID_AVD_HOME", avdRoot);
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
        L"AOSP13 X86 Player — 实例模式（每个分区一套系统）",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1100, 720,
        NULL, NULL, wc.hInstance, NULL);
    if (!hwnd) {
        MessageBoxW(NULL, L"窗口创建失败", APP_TITLE, MB_ICONERROR);
        return 1;
    }

    HMENU bar = CreateMenu();
    HMENU mFile = CreatePopupMenu();
    AppendMenuW(mFile, MF_STRING, IDM_OPENDIR, L"打开分区目录(&D)");
    AppendMenuW(mFile, MF_STRING, IDM_OPENCE, L"打开配置文件(&C)");
    AppendMenuW(mFile, MF_SEPARATOR, 0, NULL);
    AppendMenuW(mFile, MF_STRING, IDM_EXIT, L"退出(&X)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)mFile, L"文件(&F)");

    HMENU mRun = CreatePopupMenu();
    AppendMenuW(mRun, MF_STRING, IDM_START, L"启动系统(&S)\tCtrl+R");
    AppendMenuW(mRun, MF_STRING, IDM_STOP, L"停止(&T)");
    AppendMenuW(mRun, MF_STRING, IDM_ADB, L"ADB 连接(&A)");
    AppendMenuW(mRun, MF_SEPARATOR, 0, NULL);
    AppendMenuW(mRun, MF_STRING, IDM_NEWINST, L"新建实例…(&N)\tCtrl+N");
    AppendMenuW(mRun, MF_STRING, IDM_DELINST, L"删除当前实例(&D)");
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
        if (msg.message == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000)) {
            if (msg.wParam == 'R') { if (g_main) PostMessageW(g_main, WM_COMMAND, IDM_START, 0); continue; }
            if (msg.wParam == 'N') { if (g_main) PostMessageW(g_main, WM_COMMAND, IDM_NEWINST, 0); continue; }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}
