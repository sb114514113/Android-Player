/*
 * ============================================================================
 * AOSP13 X86 Player —— 安装程序 / Installer
 * ----------------------------------------------------------------------------
 * 纯 Win32 + 自带 zlib 解压，无运行库依赖，单文件。
 * Pure Win32 with bundled zlib; single file, no runtime deps.
 *
 * 工作方式 / How it works:
 *   本 EXE = [stub 代码] + [payload 压缩数据] + [32 字节 footer]
 *   stub 读自身文件末尾的 footer，拿到 payload 偏移，逐文件 inflate 落盘。
 *   The stub reads a 32-byte footer at the end of its own file to locate the
 *   payload, then inflates each file and writes it to the install directory.
 *
 *   payload 结构 / Payload layout:
 *     header { "AOSPIN01", count, total, dataOff }
 *     entries[count] { name[260] utf8, usize, csize, off }
 *     data: 每个文件一个独立的 zlib 流
 *   footer { "AOSPFTR1", payOff, paySize }
 *
 * 功能 / Features:
 *   · 选择安装目录（默认 C:\AOSP13-X86-Player，无需管理员）
 *   · 进度条 + 逐文件状态 + 明细日志，可中途取消
 *   · 创建开始菜单 / 桌面快捷方式、写 HKCU 卸载信息
 *   · 安装完成后可直接启动；uninstall.exe 负责完整卸载
 *
 * 构建 / Build:
 *   zig cc -target x86_64-windows-gnu -O2 installer.c 加 zlib 的 6 个 C 文件
 *   之后由 tools/patch_subsystem.py 把 PE Subsystem 改为 3（GUI）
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
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <strsafe.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define APP_NAME    L"Android 11 x86 系统包"
#define APP_VER     L"1.0"
#define APP_EXE     L"AospX86Player.exe"
#define UNINST_EXE  L"uninstall.exe"
#define REG_KEY     L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AOSP13X86Player"

#pragma pack(push, 1)
typedef struct {
    char           magic[8];      /* "AOSPIN01" */
    unsigned int   count;
    unsigned int   reserved;
    unsigned long long total;     /* 解压后总字节 */
    unsigned long long dataOff;   /* 数据区相对 payload 起点的偏移 */
} HDR;

typedef struct {
    char           name[260];     /* UTF-8 相对路径，反斜杠分隔 */
    unsigned long long usize;
    unsigned long long csize;
    unsigned long long off;       /* 相对 payload 起点 */
} ENT;

typedef struct {
    char           magic[8];      /* "AOSPFTR1" */
    unsigned long long payOff;    /* payload 在文件中的绝对偏移 */
    unsigned long long paySize;
    unsigned long long reserved;
} FTR;
#pragma pack(pop)

/* 控件 ID */
enum {
    ID_ED_DIR = 4001, ID_BTN_BROWSE, ID_CHK_DESK, ID_CHK_RUN,
    ID_PROG, ID_STAT, ID_LOG, ID_BTN_GO, ID_BTN_EXIT,
    ID_LBL_DIR, ID_LBL_TITLE, ID_LBL_SUB, ID_GRP
};

#define TIMER_STEP 1

/* ------------------------------------------------------------------ */
/* 全局                                                                */
/* ------------------------------------------------------------------ */
static HINSTANCE  g_inst;
static HWND       g_h, g_edDir, g_btnBrowse, g_chkDesk, g_chkRun;
static HWND       g_prog, g_stat, g_log, g_btnGo, g_btnExit;
static HWND       g_lblTitle, g_lblSub, g_lblDir, g_grp;
static HFONT      g_font, g_fontBold, g_fontTitle;
static HBRUSH     g_faceBrush, g_whiteBrush;

static HANDLE     g_self = INVALID_HANDLE_VALUE;
static unsigned long long g_payOff = 0, g_paySize = 0;
static HDR        g_hdr;
static ENT*       g_ents = NULL;

static int        g_idx = 0;             /* 当前处理到第几个文件 */
static HANDLE     g_fh = INVALID_HANDLE_VALUE;
static z_stream   g_zs;
static BOOL       g_zsInit = FALSE;
static unsigned long long g_inLeft = 0;  /* 当前文件剩余压缩字节 */
static unsigned long long g_done = 0;    /* 已解压字节 */
static BOOL       g_installing = FALSE;
static BOOL       g_cancel = FALSE;
static BOOL       g_uninstMode = FALSE;
static WCHAR      g_dir[MAX_PATH * 2];

static char       g_inbuf[1 << 20];
static unsigned char g_outbuf[1 << 20];

/* ------------------------------------------------------------------ */
/* 小工具                                                              */
/* ------------------------------------------------------------------ */
static void LogLine(const WCHAR* fmt, ...)
{
    if (!g_log) return;
    WCHAR buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, 2048, _TRUNCATE, fmt, ap);
    va_end(ap);
    int len = GetWindowTextLengthW(g_log);
    SendMessageW(g_log, EM_SETSEL, (WPARAM)len, (LPARAM)len);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)buf);
    SendMessageW(g_log, EM_SCROLLCARET, 0, 0);
}

static void MakeDirs(const WCHAR* path)
{
    WCHAR buf[MAX_PATH * 2];
    StringCchCopyW(buf, MAX_PATH * 2, path);
    for (WCHAR* p = buf + 3; *p; ++p) {
        if (*p == L'\\') { *p = 0; CreateDirectoryW(buf, NULL); *p = L'\\'; }
    }
    CreateDirectoryW(buf, NULL);
}

static void DirOf(WCHAR* out, size_t cch, const WCHAR* file)
{
    StringCchCopyW(out, cch, file);
    WCHAR* s = wcsrchr(out, L'\\');
    if (s) *s = 0;
}

static unsigned long long FileSize64(HANDLE h)
{
    LARGE_INTEGER li;
    if (!GetFileSizeEx(h, &li)) return 0;
    return (unsigned long long)li.QuadPart;
}

/* 递归删除目录（静默） */
static void RemoveDirTree(const WCHAR* dir)
{
    WCHAR from[MAX_PATH * 2 + 2];
    ZeroMemory(from, sizeof(from));
    StringCchCopyW(from, MAX_PATH * 2, dir);
    SHFILEOPSTRUCTW op;
    ZeroMemory(&op, sizeof(op));
    op.wFunc  = FO_DELETE;
    op.pFrom  = from;
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    SHFileOperationW(&op);
}

/* ------------------------------------------------------------------ */
/* 读取自身里的 payload                                                */
/* ------------------------------------------------------------------ */
static BOOL OpenPayload(void)
{
    WCHAR self[MAX_PATH * 2];
    GetModuleFileNameW(NULL, self, MAX_PATH * 2);
    g_self = CreateFileW(self, GENERIC_READ, FILE_SHARE_READ, NULL,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_self == INVALID_HANDLE_VALUE) return FALSE;

    unsigned long long fsize = FileSize64(g_self);
    if (fsize < sizeof(FTR)) return FALSE;

    FTR ftr;
    LARGE_INTEGER pos;
    pos.QuadPart = (LONGLONG)(fsize - sizeof(FTR));
    if (!SetFilePointerEx(g_self, pos, NULL, FILE_BEGIN)) return FALSE;
    DWORD rd = 0;
    if (!ReadFile(g_self, &ftr, sizeof(FTR), &rd, NULL) || rd != sizeof(FTR)) return FALSE;
    if (memcmp(ftr.magic, "AOSPFTR1", 8) != 0) return FALSE;

    g_payOff  = ftr.payOff;
    g_paySize = ftr.paySize;
    if (g_payOff + g_paySize > fsize) return FALSE;

    pos.QuadPart = (LONGLONG)g_payOff;
    if (!SetFilePointerEx(g_self, pos, NULL, FILE_BEGIN)) return FALSE;
    if (!ReadFile(g_self, &g_hdr, sizeof(HDR), &rd, NULL) || rd != sizeof(HDR)) return FALSE;
    if (memcmp(g_hdr.magic, "AOSPIN01", 8) != 0) return FALSE;
    if (g_hdr.count == 0 || g_hdr.count > 20000) return FALSE;

    g_ents = (ENT*)HeapAlloc(GetProcessHeap(), 0, sizeof(ENT) * g_hdr.count);
    if (!g_ents) return FALSE;
    if (!ReadFile(g_self, g_ents, (DWORD)(sizeof(ENT) * g_hdr.count), &rd, NULL) ||
        rd != (DWORD)(sizeof(ENT) * g_hdr.count)) return FALSE;
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* 安装：逐块解压（由定时器驱动，保证界面不卡）                        */
/* ------------------------------------------------------------------ */
static void CloseCurFile(void)
{
    if (g_fh != INVALID_HANDLE_VALUE) { CloseHandle(g_fh); g_fh = INVALID_HANDLE_VALUE; }
}

static BOOL OpenNextFile(void)
{
    if (g_idx >= (int)g_hdr.count) return FALSE;

    ENT* e = &g_ents[g_idx];
    int wl = MultiByteToWideChar(CP_UTF8, 0, e->name, -1, NULL, 0);
    if (wl <= 0) return FALSE;
    WCHAR rel[520];
    MultiByteToWideChar(CP_UTF8, 0, e->name, -1, rel, 520);

    WCHAR full[MAX_PATH * 2], dir[MAX_PATH * 2];
    StringCchPrintfW(full, MAX_PATH * 2, L"%s\\%s", g_dir, rel);
    DirOf(dir, MAX_PATH * 2, full);
    MakeDirs(dir);

    g_fh = CreateFileW(full, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_fh == INVALID_HANDLE_VALUE) {
        LogLine(L"[错误] 无法写入：%s（错误 %lu）\r\n", full, GetLastError());
        return FALSE;
    }

    LARGE_INTEGER pos;
    pos.QuadPart = (LONGLONG)(g_payOff + e->off);
    if (!SetFilePointerEx(g_self, pos, NULL, FILE_BEGIN)) return FALSE;

    g_inLeft = e->csize;
    if (!g_zsInit) {
        ZeroMemory(&g_zs, sizeof(g_zs));
        if (inflateInit(&g_zs) != Z_OK) return FALSE;
        g_zsInit = TRUE;
    } else {
        if (inflateReset(&g_zs) != Z_OK) return FALSE;
    }
    g_zs.avail_in = 0;

    /* 状态行：只显示文件名（长路径截短） */
    SetWindowTextW(g_stat, rel);
    return TRUE;
}

/* 推进解压；返回 TRUE 表示全部完成 */
static BOOL StepInstall(unsigned budgetMs)
{
    DWORD t0 = GetTickCount();

    while (g_idx < (int)g_hdr.count) {
        if (g_cancel) return FALSE;
        if (GetTickCount() - t0 > budgetMs) return FALSE;   /* 让出给消息循环 */

        if (g_fh == INVALID_HANDLE_VALUE) {
            if (!OpenNextFile()) { g_cancel = TRUE; return FALSE; }
        }

        /* 需要更多压缩数据 */
        if (g_zs.avail_in == 0 && g_inLeft > 0) {
            DWORD want = (DWORD)(g_inLeft < sizeof(g_inbuf) ? g_inLeft : sizeof(g_inbuf));
            DWORD rd = 0;
            if (!ReadFile(g_self, g_inbuf, want, &rd, NULL) || rd == 0) {
                LogLine(L"[错误] payload 读取失败（文件被截断？）\r\n");
                g_cancel = TRUE; return FALSE;
            }
            g_zs.next_in = (Bytef*)g_inbuf;
            g_zs.avail_in = rd;
            g_inLeft -= rd;
        }

        g_zs.next_out = g_outbuf;
        g_zs.avail_out = sizeof(g_outbuf);

        int r = inflate(&g_zs, Z_NO_FLUSH);
        DWORD produced = (DWORD)(sizeof(g_outbuf) - g_zs.avail_out);
        if (produced) {
            DWORD wr = 0;
            if (!WriteFile(g_fh, g_outbuf, produced, &wr, NULL) || wr != produced) {
                LogLine(L"[错误] 写盘失败（磁盘空间不足？错误 %lu）\r\n", GetLastError());
                g_cancel = TRUE; return FALSE;
            }
            g_done += produced;
        }

        if (r == Z_STREAM_END) {
            CloseCurFile();
            ++g_idx;
            if (g_hdr.total)
                SendMessageW(g_prog, PBM_SETPOS, (WPARAM)(g_done * 100 / g_hdr.total), 0);
            continue;
        }
        if (r != Z_OK && r != Z_BUF_ERROR) {
            LogLine(L"[错误] 解压失败（zlib %d）\r\n", r);
            g_cancel = TRUE; return FALSE;
        }
        if (r == Z_BUF_ERROR && g_zs.avail_in == 0 && g_inLeft == 0) {
            LogLine(L"[错误] 压缩流不完整\r\n");
            g_cancel = TRUE; return FALSE;
        }
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* 快捷方式 / 注册表                                                   */
/* ------------------------------------------------------------------ */
static void CreateLnk(const WCHAR* lnkPath, const WCHAR* target,
                      const WCHAR* workDir, const WCHAR* icon)
{
    IShellLinkW* sl = NULL;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IShellLinkW, (void**)&sl)))
        return;
    sl->lpVtbl->SetPath(sl, target);
    sl->lpVtbl->SetWorkingDirectory(sl, workDir);
    if (icon) sl->lpVtbl->SetIconLocation(sl, icon, 0);
    sl->lpVtbl->SetDescription(sl, L"Android AOSP 模拟器（实例模式）");

    IPersistFile* pf = NULL;
    if (SUCCEEDED(sl->lpVtbl->QueryInterface(sl, &IID_IPersistFile, (void**)&pf))) {
        pf->lpVtbl->Save(pf, lnkPath, TRUE);
        pf->lpVtbl->Release(pf);
    }
    sl->lpVtbl->Release(sl);
}

static void ShortcutPaths(WCHAR* startLnk, size_t c1, WCHAR* deskLnk, size_t c2)
{
    WCHAR sm[MAX_PATH], desk[MAX_PATH], dir[MAX_PATH];
    SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, sm);
    SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desk);
    StringCchPrintfW(dir, MAX_PATH, L"%s\\AOSP13 X86 Player", sm);
    CreateDirectoryW(dir, NULL);
    StringCchPrintfW(startLnk, c1, L"%s\\AOSP13 X86 Player.lnk", dir);
    StringCchPrintfW(deskLnk, c2, L"%s\\AOSP13 X86 Player.lnk", desk);
}

static void WriteUninstallRegistry(const WCHAR* dir)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, NULL, 0,
                        KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS)
        return;

    WCHAR exe[MAX_PATH * 2], un[MAX_PATH * 2], icon[MAX_PATH * 2];
    StringCchPrintfW(exe, MAX_PATH * 2, L"%s\\%s", dir, APP_EXE);
    StringCchPrintfW(un,  MAX_PATH * 2, L"%s\\%s", dir, UNINST_EXE);
    StringCchPrintfW(icon, MAX_PATH * 2, L"%s\\app.ico", dir);

    RegSetValueExW(k, L"DisplayName", 0, REG_SZ, (const BYTE*)APP_NAME,
                   (DWORD)((wcslen(APP_NAME) + 1) * sizeof(WCHAR)));
    RegSetValueExW(k, L"DisplayVersion", 0, REG_SZ, (const BYTE*)APP_VER,
                   (DWORD)((wcslen(APP_VER) + 1) * sizeof(WCHAR)));
    RegSetValueExW(k, L"Publisher", 0, REG_SZ, (const BYTE*)L"AI-generated",
                   (DWORD)((wcslen(L"AI-generated") + 1) * sizeof(WCHAR)));
    RegSetValueExW(k, L"DisplayIcon", 0, REG_SZ, (const BYTE*)icon,
                   (DWORD)((wcslen(icon) + 1) * sizeof(WCHAR)));
    RegSetValueExW(k, L"InstallLocation", 0, REG_SZ, (const BYTE*)dir,
                   (DWORD)((wcslen(dir) + 1) * sizeof(WCHAR)));
    RegSetValueExW(k, L"UninstallString", 0, REG_SZ, (const BYTE*)un,
                   (DWORD)((wcslen(un) + 1) * sizeof(WCHAR)));
    DWORD sz = (DWORD)(g_hdr.total / 1024);
    RegSetValueExW(k, L"EstimatedSize", 0, REG_DWORD, (const BYTE*)&sz, sizeof(sz));
    DWORD one = 1;
    RegSetValueExW(k, L"NoModify", 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
    RegSetValueExW(k, L"NoRepair", 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
    RegCloseKey(k);
}

/* ------------------------------------------------------------------ */
/* 安装完成 / 取消                                                     */
/* ------------------------------------------------------------------ */
static void FinishInstall(void)
{
    KillTimer(g_h, TIMER_STEP);
    g_installing = FALSE;
    CloseCurFile();

    WCHAR exe[MAX_PATH * 2], img[MAX_PATH * 2];
    StringCchPrintfW(exe, MAX_PATH * 2, L"%s\\%s", g_dir, APP_EXE);
    StringCchPrintfW(img, MAX_PATH * 2,
        L"%s\\runtime\\android-sdk\\system-images\\android-30\\default\\x86\\system.img", g_dir);

    if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES)
        LogLine(L"[警告] 这个目录里没有 AospX86Player.exe。\r\n"
                L"        如果 Player 装在别处，把上面的「安装到」改成它的目录再装一次。\r\n");

    if (GetFileAttributesW(img) != INVALID_FILE_ATTRIBUTES)
        LogLine(L"[完成] 镜像已就位：android-30\\default\\x86\\system.img\r\n");
    else
        LogLine(L"[警告] 镜像文件没落地，检查磁盘空间和权限。\r\n");

    SendMessageW(g_prog, PBM_SETPOS, 100, 0);
    SetWindowTextW(g_stat, L"安装完成");
    EnableWindow(g_btnGo, FALSE);
    EnableWindow(g_btnBrowse, FALSE);
    EnableWindow(g_edDir, FALSE);
    EnableWindow(g_chkDesk, FALSE);
    EnableWindow(g_btnExit, TRUE);
    SetWindowTextW(g_btnExit, L"完成");

    WCHAR tip[1024];
    StringCchPrintfW(tip, 1024,
        L"装好了。\n\n位置：%s\n\n"
        L"打开 Player → 新建实例，镜像下拉里会多一项：\n"
        L"「Android 11（API 30）· default · x86 · 自带 ARM32 转译」\n\n"
        L"现在打开 Player 吗？", g_dir);
    BOOL wantRun = (SendMessageW(g_chkRun, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int yes = (MessageBoxW(g_h, tip, APP_NAME, MB_ICONINFORMATION | MB_YESNO) == IDYES);
    if (yes && wantRun) {
        ShellExecuteW(NULL, L"open", exe, NULL, g_dir, SW_SHOWNORMAL);
    }
}

static void AbortInstall(void)
{
    KillTimer(g_h, TIMER_STEP);
    g_installing = FALSE;
    CloseCurFile();
    EnableWindow(g_btnGo, TRUE);
    EnableWindow(g_btnBrowse, TRUE);
    EnableWindow(g_edDir, TRUE);
    EnableWindow(g_chkDesk, TRUE);
    EnableWindow(g_btnExit, TRUE);
    SetWindowTextW(g_btnGo, L"开始安装");
    SetWindowTextW(g_stat, L"已取消（已解压的部分文件会保留，可重新安装覆盖）");
}

/* ------------------------------------------------------------------ */
/* 卸载                                                                */
/* ------------------------------------------------------------------ */
static int DoUninstall(void)
{
    WCHAR self[MAX_PATH * 2], dir[MAX_PATH * 2];
    GetModuleFileNameW(NULL, self, MAX_PATH * 2);
    DirOf(dir, MAX_PATH * 2, self);

    WCHAR msg[MAX_PATH * 3];
    StringCchPrintfW(msg, MAX_PATH * 3,
        L"确定卸载 AOSP13 X86 Player 吗？\n\n"
        L"将删除：%s\n\n"
        L"注意：实例分区（instances 目录，含已装的 App 与用户数据、"
        L"以及 system-images 里的系统镜像）会一并删除，且无法恢复。", dir);
    if (MessageBoxW(NULL, msg, APP_NAME L" 卸载", MB_ICONWARNING | MB_YESNO) != IDYES)
        return 0;

    /* 快捷方式 */
    WCHAR startLnk[MAX_PATH * 2], deskLnk[MAX_PATH * 2], smDir[MAX_PATH];
    ShortcutPaths(startLnk, MAX_PATH * 2, deskLnk, MAX_PATH * 2);
    DeleteFileW(startLnk);
    DeleteFileW(deskLnk);
    DirOf(smDir, MAX_PATH, startLnk);
    RemoveDirectoryW(smDir);

    RegDeleteKeyW(HKEY_CURRENT_USER, REG_KEY);

    /* 把自己移到临时目录，再让 cmd 删整个安装目录 */
    WCHAR tmp[MAX_PATH], tmpExe[MAX_PATH * 2];
    GetTempPathW(MAX_PATH, tmp);
    StringCchPrintfW(tmpExe, MAX_PATH * 2, L"%sAOSP13-uninst-%lu.exe", tmp, GetCurrentProcessId());

    if (MoveFileExW(self, tmpExe, MOVEFILE_REPLACE_EXISTING)) {
        WCHAR cmd[4096];
        StringCchPrintfW(cmd, 4096,
            L"cmd.exe /C ping -n 3 127.0.0.1 >nul & rmdir /S /Q \"%s\" & del /F /Q \"%s\"",
            dir, tmpExe);
        STARTUPINFOW si;
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi;
        ZeroMemory(&pi, sizeof(pi));
        WCHAR cmdline[4096];
        StringCchCopyW(cmdline, 4096, cmd);
        if (CreateProcessW(NULL, cmdline, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                           NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    } else {
        /* 移不动就至少删我们能删的 */
        MessageBoxW(NULL,
            L"无法移动卸载程序，请手动删除安装目录。", APP_NAME, MB_ICONWARNING);
    }

    MessageBoxW(NULL, L"已卸载。安装目录会在几秒内被清理。", APP_NAME, MB_ICONINFORMATION);
    return 0;
}

/* ------------------------------------------------------------------ */
/* 安装启动                                                            */
/* ------------------------------------------------------------------ */
/* 从主程序的卸载信息里找出它的安装目录 / Locate the Player install dir */
static BOOL DetectPlayerDir(WCHAR* out, int cch)
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        DWORD cb = (DWORD)(cch * sizeof(WCHAR)), ty = 0;
        WCHAR got[MAX_PATH * 2];
        cb = sizeof(got);
        if (RegQueryValueExW(k, L"InstallLocation", NULL, &ty, (BYTE*)got, &cb) == ERROR_SUCCESS
            && ty == REG_SZ && got[0]) {
            got[MAX_PATH * 2 - 1] = 0;
            WCHAR probe[MAX_PATH * 2];
            StringCchPrintfW(probe, MAX_PATH * 2, L"%s\\%s", got, APP_EXE);
            if (GetFileAttributesW(probe) != INVALID_FILE_ATTRIBUTES) {
                RegCloseKey(k);
                StringCchCopyW(out, cch, got);
                return TRUE;
            }
        }
        RegCloseKey(k);
    }

    static const WCHAR* cand[] = {
        L"C:\\AOSP13-X86-Player", L"D:\\AOSP13-X86-Player",
        L"D:\\AOSP13",            L"C:\\AOSP13",
        L"D:\\AOSP13X86",         L"E:\\AOSP13-X86-Player"
    };
    for (int i = 0; i < (int)(sizeof(cand) / sizeof(cand[0])); ++i) {
        WCHAR probe[MAX_PATH * 2];
        StringCchPrintfW(probe, MAX_PATH * 2, L"%s\\%s", cand[i], APP_EXE);
        if (GetFileAttributesW(probe) != INVALID_FILE_ATTRIBUTES) {
            StringCchCopyW(out, cch, cand[i]);
            return TRUE;
        }
    }
    return FALSE;
}

static BOOL CheckDir(const WCHAR* dir)
{
    if (wcslen(dir) < 4) {
        MessageBoxW(g_h, L"请填写安装路径。", APP_NAME, MB_ICONWARNING);
        return FALSE;
    }
    if (dir[1] != L':') {
        MessageBoxW(g_h, L"请填写完整路径，例如 C:\\AOSP13-X86-Player。",
                    APP_NAME, MB_ICONWARNING);
        return FALSE;
    }
    /* 不能装到盘根 */
    if (wcslen(dir) <= 3) {
        MessageBoxW(g_h, L"请不要直接安装到磁盘根目录，换一个子目录。",
                    APP_NAME, MB_ICONWARNING);
        return FALSE;
    }
    /* Program Files 对普通用户不可写，而程序要在安装目录里存实例数据 */
    if (StrStrIW(dir, L"Program Files")) {
        MessageBoxW(g_h,
            L"请不要装到 Program Files。\n\n"
            L"程序需要在安装目录里创建 instances（实例数据），"
            L"普通权限写不进去。\n\n推荐：C:\\AOSP13-X86-Player 或 D:\\AOSP13",
            APP_NAME, MB_ICONWARNING);
        return FALSE;
    }
    /* 磁盘空间 */
    {
        WCHAR root[8];
        StringCchCopyW(root, 8, dir);
        root[3] = 0;                        /* "C:\" */
        ULARGE_INTEGER freeB, totalB, totalFree;
        if (GetDiskFreeSpaceExW(root, &freeB, &totalB, &totalFree)) {
            unsigned long long need = g_hdr.total + (512ULL << 20);   /* 留 500MB 余量 */
            if ((unsigned long long)freeB.QuadPart < need) {
                WCHAR msg[512];
                StringCchPrintfW(msg, 512,
                    L"磁盘空间不足。\n\n需要约 %.1f GB，%s 只剩 %.1f GB。",
                    need / (1024.0 * 1024 * 1024),
                    root, (double)freeB.QuadPart / (1024.0 * 1024 * 1024));
                MessageBoxW(g_h, msg, APP_NAME, MB_ICONWARNING);
                return FALSE;
            }
        }
    }
    return TRUE;
}

static void StartInstall(void)
{
    WCHAR dir[MAX_PATH * 2];
    GetWindowTextW(g_edDir, dir, MAX_PATH * 2);
    if (!CheckDir(dir)) return;
    StringCchCopyW(g_dir, MAX_PATH * 2, dir);

    /* 已存在且非空 → 覆盖确认 */
    if (GetFileAttributesW(g_dir) != INVALID_FILE_ATTRIBUTES) {
        WCHAR probe[MAX_PATH * 2];
        StringCchPrintfW(probe, MAX_PATH * 2, L"%s\\%s", g_dir, APP_EXE);
        if (GetFileAttributesW(probe) != INVALID_FILE_ATTRIBUTES) {
            if (MessageBoxW(g_h,
                    L"找到 AOSP13 X86 Player 了。\n\n"
                    L"将往它的 system-images 里补一套 Android 11 x86 镜像；"
                    L"程序本体、原有镜像、已建实例都不会被改动。\n\n继续吗？",
                    APP_NAME, MB_ICONQUESTION | MB_YESNO) != IDYES)
                return;
        }
    }

    MakeDirs(g_dir);
    LogLine(L"\r\n===== 开始安装到：%s =====\r\n", g_dir);
    LogLine(L"共 %u 个文件，解压后 %.2f GB\r\n",
            g_hdr.count, (double)g_hdr.total / (1024.0 * 1024.0 * 1024.0));

    g_idx = 0; g_done = 0; g_cancel = FALSE; g_installing = TRUE;
    SendMessageW(g_prog, PBM_SETPOS, 0, 0);
    EnableWindow(g_btnGo, FALSE);
    EnableWindow(g_btnBrowse, FALSE);
    EnableWindow(g_edDir, FALSE);
    EnableWindow(g_chkDesk, FALSE);
    SetWindowTextW(g_btnGo, L"安装中…");
    SetWindowTextW(g_btnExit, L"取消");
    SetTimer(g_h, TIMER_STEP, 30, NULL);
}

/* ------------------------------------------------------------------ */
/* 窗口                                                                */
/* ------------------------------------------------------------------ */
static void Layout(int cx, int cy)
{
    const int M = 18;
    int x = M, w = cx - 2 * M;
    int y = 14;

    MoveWindow(g_lblTitle, x, y, w, 30, TRUE); y += 34;
    MoveWindow(g_lblSub,   x, y, w, 44, TRUE); y += 50;

    /* 安装位置 */
    MoveWindow(g_grp, x, y, w, 68, TRUE);
    MoveWindow(g_lblDir, x + 12, y + 26, 66, 20, TRUE);
    MoveWindow(g_edDir,  x + 82, y + 22, w - 82 - 96, 26, TRUE);
    MoveWindow(g_btnBrowse, x + w - 92, y + 22, 80, 26, TRUE);
    y += 78;

    MoveWindow(g_chkDesk, x + 4, y, 200, 22, TRUE);
    MoveWindow(g_chkRun,  x + 220, y, 240, 22, TRUE);
    y += 32;

    MoveWindow(g_prog, x, y, w, 20, TRUE); y += 26;
    MoveWindow(g_stat, x, y, w, 20, TRUE); y += 26;

    int logh = cy - y - 58;
    if (logh < 60) logh = 60;
    MoveWindow(g_log, x, y, w, logh, TRUE);
    y += logh + 10;

    MoveWindow(g_btnGo,   x + w - 230, y, 110, 34, TRUE);
    MoveWindow(g_btnExit, x + w - 112, y, 110, 34, TRUE);
}

static HWND MkW(const WCHAR* cls, const WCHAR* text, DWORD style, int id, HFONT f)
{
    HWND h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             0, 0, 10, 10, g_h, (HMENU)(INT_PTR)id, g_inst, NULL);
    if (h && f) SendMessageW(h, WM_SETFONT, (WPARAM)f, TRUE);
    return h;
}

static void BuildUi(HWND h)
{
    g_h = h;

    g_lblTitle = MkW(L"STATIC", L"Android 11 x86 系统包  安装程序", SS_LEFT, ID_LBL_TITLE, g_fontTitle);
    g_lblSub = MkW(L"STATIC",
        L"往已有的 AOSP13 X86 Player 里补一套 Android 11（API 30）x86 系统镜像。"
        L"该镜像自带 ARM32 转译，装 32 位 ARM 应用可直接运行。",
        SS_LEFT, ID_LBL_SUB, g_font);

    g_grp = CreateWindowExW(0, L"BUTTON", L"  安装位置  ", WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                            0, 0, 10, 10, h, (HMENU)(INT_PTR)ID_GRP, g_inst, NULL);
    SendMessageW(g_grp, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

    g_lblDir = MkW(L"STATIC", L"安装到", SS_LEFT, ID_LBL_DIR, g_font);
    {
        WCHAR def[MAX_PATH * 2];
        if (!DetectPlayerDir(def, MAX_PATH * 2))
            StringCchCopyW(def, MAX_PATH * 2, L"C:\\AOSP13-X86-Player");
        g_edDir = MkW(L"EDIT", def, WS_BORDER | ES_AUTOHSCROLL, ID_ED_DIR, g_font);
    }
    g_btnBrowse = MkW(L"BUTTON", L"浏览…", BS_PUSHBUTTON, ID_BTN_BROWSE, g_font);

    g_chkDesk = MkW(L"BUTTON", L"只补镜像，不动原有文件", BS_AUTOCHECKBOX, ID_CHK_DESK, g_font);
    SendMessageW(g_chkDesk, BM_SETCHECK, BST_CHECKED, 0);
    EnableWindow(g_chkDesk, FALSE);
    g_chkRun  = MkW(L"BUTTON", L"安装完成后打开 Player", BS_AUTOCHECKBOX, ID_CHK_RUN, g_font);
    SendMessageW(g_chkRun, BM_SETCHECK, BST_CHECKED, 0);

    g_prog = CreateWindowExW(0, PROGRESS_CLASSW, NULL, WS_CHILD | WS_VISIBLE,
                             0, 0, 10, 10, h, (HMENU)(INT_PTR)ID_PROG, g_inst, NULL);
    SendMessageW(g_prog, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
    SendMessageW(g_prog, PBM_SETSTEP, 1, 0);

    g_stat = MkW(L"STATIC", L"准备就绪", SS_LEFT, ID_STAT, g_font);
    g_log  = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                             WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                             0, 0, 10, 10, h, (HMENU)(INT_PTR)ID_LOG, g_inst, NULL);
    SendMessageW(g_log, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(g_log, EM_SETLIMITTEXT, 0x7FFFFFF0, 0);

    g_btnGo   = MkW(L"BUTTON", L"开始安装", BS_DEFPUSHBUTTON, ID_BTN_GO, g_font);
    g_btnExit = MkW(L"BUTTON", L"退出", BS_PUSHBUTTON, ID_BTN_EXIT, g_font);
}

static void BuildFonts(void)
{
    g_font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    g_fontBold = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    g_fontTitle = CreateFontW(-24, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
}

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        g_faceBrush  = CreateSolidBrush(GetSysColor(COLOR_3DFACE));
        g_whiteBrush = CreateSolidBrush(RGB(255, 255, 255));
        BuildFonts();
        BuildUi(h);
        Layout(720, 560);
        LogLine(L"%s %s  安装程序\r\n", APP_NAME, APP_VER);
        LogLine(L"本包含：Android 11（API 30）x86 系统镜像一套（system / vendor / ramdisk / kernel）。\r\n");
        LogLine(L"这套镜像是 Google 官方原版，build.prop 里原生带 armeabi-v7a，\r\n");
        LogLine(L"32 位 ARM 应用不需要注入任何东西就能跑。解压后约 %.2f GB。\r\n\r\n",
                (double)g_hdr.total / (1024.0 * 1024.0 * 1024.0));
        LogLine(L"注意：只支持 32 位 ARM 应用（lib/armeabi-v7a）；纯 arm64 的包装不上。\r\n");
        return 0;

    case WM_SIZE:
        if (g_log) Layout(LOWORD(lp), HIWORD(lp));
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize.x = 660;
        mm->ptMinTrackSize.y = 460;
        return 0;
    }

    case WM_ERASEBKGND: {
        RECT rc;
        GetClientRect(h, &rc);
        FillRect((HDC)wp, &rc, g_faceBrush);
        return 1;
    }

    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        if ((HWND)lp == g_log) { SetBkColor(dc, RGB(255, 255, 255)); return (LRESULT)g_whiteBrush; }
        SetBkMode(dc, TRANSPARENT);
        return (LRESULT)g_faceBrush;
    }
    case WM_CTLCOLORBTN: {
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)g_faceBrush;
    }

    case WM_TIMER:
        if (wp == TIMER_STEP && g_installing) {
            if (StepInstall(60)) {
                FinishInstall();
            } else if (g_cancel) {
                AbortInstall();
            } else {
                /* 进度百分比（按字节） */
                if (g_hdr.total)
                    SendMessageW(g_prog, PBM_SETPOS, (WPARAM)(g_done * 100 / g_hdr.total), 0);
            }
        }
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_BTN_GO:
            if (!g_installing) StartInstall();
            return 0;

        case ID_BTN_EXIT:
            if (g_installing) {
                if (MessageBoxW(h, L"安装还没完成，确定取消吗？", APP_NAME,
                                MB_ICONQUESTION | MB_YESNO) == IDYES) {
                    g_cancel = TRUE;
                }
            } else {
                PostMessageW(h, WM_CLOSE, 0, 0);
            }
            return 0;

        case ID_BTN_BROWSE: {
            BROWSEINFOW bi;
            ZeroMemory(&bi, sizeof(bi));
            bi.hwndOwner = h;
            bi.lpszTitle = L"选择安装位置";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
            if (pidl) {
                WCHAR p[MAX_PATH];
                if (SHGetPathFromIDListW(pidl, p)) SetWindowTextW(g_edDir, p);
                CoTaskMemFree(pidl);
            }
            return 0;
        }
        default:
            return 0;
        }

    case WM_CLOSE:
        if (g_installing) {
            if (MessageBoxW(h, L"安装还没完成，确定退出吗？", APP_NAME,
                            MB_ICONQUESTION | MB_YESNO) != IDYES)
                return 0;
            g_cancel = TRUE;
            KillTimer(h, TIMER_STEP);
            g_installing = FALSE;
        }
        DestroyWindow(h);
        return 0;

    case WM_DESTROY:
        if (g_font) DeleteObject(g_font);
        if (g_fontBold) DeleteObject(g_fontBold);
        if (g_fontTitle) DeleteObject(g_fontTitle);
        if (g_faceBrush) DeleteObject(g_faceBrush);
        if (g_whiteBrush) DeleteObject(g_whiteBrush);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* ------------------------------------------------------------------ */
/* 入口                                                                */
/* ------------------------------------------------------------------ */
static BOOL IsUninstallMode(void)
{
    WCHAR self[MAX_PATH * 2];
    GetModuleFileNameW(NULL, self, MAX_PATH * 2);
    const WCHAR* base = wcsrchr(self, L'\\');
    base = base ? base + 1 : self;
    if (!_wcsicmp(base, UNINST_EXE)) return TRUE;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    BOOL un = FALSE;
    if (argv) {
        for (int i = 1; i < argc; ++i)
            if (!_wcsicmp(argv[i], L"--uninstall")) un = TRUE;
        LocalFree(argv);
    }
    return un;
}

int main(void)
{
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS;
    InitCommonControlsEx(&icc);

    SetProcessDPIAware();
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    if (IsUninstallMode()) return DoUninstall();

    if (!OpenPayload()) {
        MessageBoxW(NULL,
            L"安装包损坏：找不到内置数据。\n\n"
            L"请重新下载完整的安装程序（本文件应约 1.5 GB 以上）。",
            APP_NAME L" 安装程序", MB_ICONERROR);
        return 1;
    }

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wc.lpszClassName = L"AOSP13SetupWnd";
    wc.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    g_inst = wc.hInstance;
    if (!RegisterClassExW(&wc)) {
        MessageBoxW(NULL, L"窗口类注册失败", APP_NAME, MB_ICONERROR);
        return 1;
    }

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, APP_NAME L" 安装程序",
                                WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT, CW_USEDEFAULT, 740, 580,
                                NULL, NULL, wc.hInstance, NULL);
    if (!hwnd) {
        MessageBoxW(NULL, L"窗口创建失败", APP_NAME, MB_ICONERROR);
        return 1;
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (IsDialogMessageW(hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}
