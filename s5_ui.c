/*
 * s5_ui.c — Win32 GUI shell for the s5 SOCKS5-over-TLS client.
 *
 * The window follows the same two-over-one layout as the wireframe:
 *
 *   ┌──────────────────────────┬──────────────────────────┐
 *   │ config editor            │ live counters            │
 *   │ local addr/port          │   local sessions         │
 *   │ server addr/port         │   remote sessions        │
 *   │ auth key                 │   kernel CPU %           │
 *   │ [Save] [Restart]  state  │   pid / listener / uptime│
 *   ├──────────────────────────┴──────────────────────────┤
 *   │ run log (collapsed by default; click/toggle to open)│
 *   └─────────────────────────────────────────────────────┘
 *
 * The shell owns one s5.exe child process. The config editor reads and
 * atomically writes cfg.json in the same directory. The counters are sampled
 * from the OS (GetExtendedTcpTable for connections owned by the child PID, and
 * GetProcessTimes for its CPU use), so the console kernel needs no changes.
 *
 * No external UI toolkit, no C++ runtime: plain Win32 + comctl32 + cJSON.
 *
 * Layout is computed in "design pixels" (96 dpi) and scaled by the window DPI,
 * so the same numbers keep the inputs aligned on every monitor.
 */

#define WINVER          0x0A00
#define _WIN32_WINNT    0x0A00
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS

#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <commctrl.h>
#include <richedit.h>
#include <objbase.h>
#include <strsafe.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <errno.h>

#include "cJSON.h"

#define PATH_W      1024
#define APP_NAME    L"s5 客户端"
#define APP_CLASS   L"s5ui_mainwnd"
#define APP_MUTEX   L"Local\\s5ui_single_instance"
#define REG_KEY     L"Software\\s5ui"

/* ------------------------------------------------------------------ */
/* resource / control ids                                              */
/* ------------------------------------------------------------------ */

#define IDI_APP_ICON    101

enum {
    IDC_EDIT_SERVER_ADDR = 1001,
    IDC_EDIT_SERVER_PORT,
    IDC_EDIT_LOCAL_ADDR,
    IDC_EDIT_LOCAL_PORT,
    IDC_EDIT_AUTH,

    IDC_CHK_SHOWKEY = 1010,
    IDC_BTN_SAVE,
    IDC_BTN_RESTART,
    IDC_LBL_HINT,

    IDC_BTN_START = 1020,
    IDC_BTN_STOP,
    IDC_BTN_LOG_TOGGLE,

    IDC_LOG_EDIT = 1060,
    IDC_BTN_LOG_CLEAR,
    IDC_BTN_LOG_COPY,
    IDC_CHK_AUTOSCROLL,

    IDC_LBL_CFG_BASE = 1070     /* 1070 .. 1074 */
};

#define IDT_STATUS      1
#define STAT_TILES      3
#define STAT_FOOT_ROWS  3

/* Compact layout metrics in 96-dpi design pixels. Cards are sized to their
 * content. The log card is always present as a one-line bar; when expanded it
 * absorbs every extra pixel of window height. */
#define UI_HEADER_H     56
#define UI_MARGIN       12
#define UI_GAP          12
#define UI_PAD          16
#define UI_TITLE_H      20
#define UI_ROW_CFG      36
#define UI_EDIT_H       26
#define UI_BTN_H        30
#define UI_HINT_H       18
#define UI_CHK_H        22
#define UI_LOG_HEADER   36
#define UI_LOG_BAR_H    40
#define UI_LOG_MIN_H    150
#define UI_MIN_W        780
#define UI_MIN_H_LOG    570
#define UI_MIN_H_NOLOG  460
#define UI_DEF_W        840
#define UI_DEF_H        640
#define WM_APP_LOG_DATA (WM_APP + 1)
#define WM_APP_LOG_EOF  (WM_APP + 2)

/* ------------------------------------------------------------------ */
/* palette                                                             */
/* ------------------------------------------------------------------ */

#define CLR_BG          RGB(243, 244, 246)
#define CLR_CARD        RGB(255, 255, 255)
#define CLR_BORDER      RGB(226, 232, 240)
#define CLR_TEXT        RGB(17, 24, 39)
#define CLR_MUTED       RGB(107, 114, 128)
#define CLR_ACCENT      RGB(37, 99, 235)
#define CLR_GREEN       RGB(21, 128, 61)
#define CLR_GREEN_BG    RGB(220, 252, 231)
#define CLR_AMBER       RGB(180, 83, 9)
#define CLR_AMBER_BG    RGB(254, 243, 199)
#define CLR_RED         RGB(185, 28, 28)
#define CLR_RED_BG      RGB(254, 226, 226)
#define CLR_GRAY_BG     RGB(229, 231, 235)
#define CLR_TILE        RGB(248, 250, 252)

enum { LOGK_NORMAL = 0, LOGK_MUTED, LOGK_ERROR };

typedef enum {
    RS_STOPPED = 0,
    RS_STARTING,
    RS_RUNNING,
    RS_STOPPING,
    RS_ERROR
} run_state_t;

typedef struct {
    WCHAR server_addr[128];
    int   server_port;
    WCHAR local_addr[128];
    int   local_port;
    WCHAR auth_key[256];
} ui_cfg_t;

typedef struct {
    HINSTANCE   inst;
    HWND        hwnd;
    UINT        dpi;

    HFONT       font;
    HFONT       fontBold;
    HFONT       fontSmall;
    HFONT       fontTitle;
    HFONT       fontMono;
    HFONT       fontPill;
    HFONT       fontMetric;
    HBRUSH      brBg;
    HBRUSH      brCard;
    HBRUSH      brWhite;

    RECT        rcHeader;
    RECT        rcPill;
    RECT        rcCfg;
    RECT        rcStatus;
    RECT        rcLog;
    RECT        rcStatTile[STAT_TILES];
    RECT        rcStatFoot[STAT_FOOT_ROWS];

    HWND        lblCfg[5];
    HWND        edServerAddr;
    HWND        edServerPort;
    HWND        edLocalAddr;
    HWND        edLocalPort;
    HWND        edAuthKey;
    HWND        chkShowKey;
    HWND        btnSave;
    HWND        btnRestart;
    HWND        lblHint;

    HWND        btnStart;
    HWND        btnStop;
    HWND        btnLogToggle;

    HWND        logEdit;
    HWND        btnLogClear;
    HWND        btnLogCopy;
    HWND        chkAutoScroll;
    BOOL        logRich;

    BOOL        logVisible;
    BOOL        autoScroll;
    int         logH;           /* current log panel height in client pixels */
    int         compactClientH; /* client height with the log collapsed to a bar */
    int         minClientExpanded;
    int         expandedH;      /* window height to restore when the log returns */
    BOOL        dirty;
    BOOL        loading;
    BOOL        cfgMissing;

    ui_cfg_t    cfg;
    ui_cfg_t    runCfg;     /* config snapshot the running kernel was started with */

    run_state_t state;
    DWORD       exitCode;
    BOOL        userStop;
    HANDLE      hProcess;
    HANDLE      hJob;
    DWORD       pid;
    ULONGLONG   startTick;

    BOOL        listenOk;
    BOOL        portBusy;
    DWORD       portOwner;
    int         localSessions;
    int         remoteSessions;

    ULONGLONG   cpuPrevKernel;
    ULONGLONG   cpuPrevUser;
    ULONGLONG   cpuPrevTick;
    double      cpuPercent;
    BOOL        cpuReady;
    int         cpuCount;

    unsigned long logLines;
    unsigned long logErrors;

    char        logPending[1024];
    int         logPendingLen;

    WCHAR       exeDir[PATH_W];
    WCHAR       exePath[PATH_W];
    WCHAR       cfgPath[PATH_W];
    WCHAR       pillText[32];
    COLORREF    hintColor;

    BOOL        hasSavedRect;
    RECT        savedRect;
    HICON       hIcon;
} app_t;

static app_t g;

/* ------------------------------------------------------------------ */
/* forward declarations                                               */
/* ------------------------------------------------------------------ */

static void layout_ui(void);
static void refresh_status(void);
static void log_append_w(const WCHAR *s, int kind);
static void start_kernel(void);
static void stop_kernel(BOOL user);
static void read_cfg_file(void);
static BOOL save_cfg_file(void);

/* ------------------------------------------------------------------ */
/* small helpers                                                      */
/* ------------------------------------------------------------------ */

static int DS(int v)
{
    return MulDiv(v, (int)g.dpi, 96);
}

static void fmtw(WCHAR *buf, size_t n, const WCHAR *f, ...)
{
    va_list ap;
    va_start(ap, f);
    StringCchVPrintfW(buf, n, f, ap);
    va_end(ap);
}

static void set_text(HWND h, const WCHAR *s)
{
    WCHAR cur[512];

    if (!h || !s)
        return;
    if (GetWindowTextW(h, cur, (int)(sizeof(cur) / sizeof(cur[0]))) > 0 &&
        wcscmp(cur, s) == 0)
        return;
    SetWindowTextW(h, s);
}

static void show_if(HWND h, BOOL visible)
{
    if (h && (IsWindowVisible(h) != !!visible))
        ShowWindow(h, visible ? SW_SHOW : SW_HIDE);
}

/* Move without letting each control repaint mid-layout; one full redraw at
 * the end of layout_ui() keeps transparent statics from leaving trails. */
static void move_ctl(HWND h, int x, int y, int w, int hgt)
{
    if (!h)
        return;
    if (w < 0)
        w = 0;
    if (hgt < 0)
        hgt = 0;
    SetWindowPos(h, NULL, x, y, w, hgt,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
}

static void trim_w(WCHAR *s)
{
    WCHAR *p = s;
    size_t n;

    while (*p == L' ' || *p == L'\t' || *p == L'\r' || *p == L'\n')
        p++;
    if (p != s)
        memmove(s, p, (wcslen(p) + 1) * sizeof(WCHAR));
    n = wcslen(s);
    while (n > 0 && (s[n - 1] == L' ' || s[n - 1] == L'\t' ||
                     s[n - 1] == L'\r' || s[n - 1] == L'\n'))
        s[--n] = 0;
}

static BOOL file_exists(const WCHAR *path)
{
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static char *read_all(const WCHAR *path, DWORD *outn)
{
    HANDLE h;
    LARGE_INTEGER sz;
    char *buf;
    DWORD got = 0;

    *outn = 0;
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return NULL;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > (1 << 20)) {
        CloseHandle(h);
        return NULL;
    }
    buf = (char *)malloc((size_t)sz.QuadPart + 1);
    if (!buf) {
        CloseHandle(h);
        return NULL;
    }
    if (!ReadFile(h, buf, (DWORD)sz.QuadPart, &got, NULL)) {
        free(buf);
        CloseHandle(h);
        return NULL;
    }
    buf[got] = 0;
    *outn = got;
    CloseHandle(h);
    return buf;
}

static BOOL write_all(const WCHAR *path, const char *data, DWORD n)
{
    WCHAR tmp[PATH_W];
    HANDLE h;
    DWORD wr = 0;
    BOOL ok;

    if (FAILED(StringCchPrintfW(tmp, PATH_W, L"%ls.tmp", path)))
        return FALSE;

    h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;

    ok = WriteFile(h, data, n, &wr, NULL) && wr == n;
    FlushFileBuffers(h);
    CloseHandle(h);
    if (ok)
        ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok)
        DeleteFileW(tmp);
    return ok;
}

static void u8_to_w(const char *s, WCHAR *out, size_t n)
{
    if (!out || n == 0)
        return;
    out[0] = 0;
    if (!s)
        return;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, out, (int)n)) {
        if (!MultiByteToWideChar(CP_ACP, 0, s, -1, out, (int)n))
            out[0] = 0;
    }
}

static char *w_to_u8(const WCHAR *s)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    char *b;

    if (n <= 0)
        n = 1;
    b = (char *)malloc((size_t)n);
    if (b)
        WideCharToMultiByte(CP_UTF8, 0, s, -1, b, n, NULL, NULL);
    return b;
}

static BOOL valid_ipv4(const WCHAR *s)
{
    IN_ADDR a;

    if (!s || !*s)
        return FALSE;
    return InetPtonW(AF_INET, s, &a) == 1;
}

static BOOL parse_port(const WCHAR *s, int *out)
{
    WCHAR *end = NULL;
    long v;

    if (!s || !*s)
        return FALSE;
    errno = 0;
    v = wcstol(s, &end, 10);
    while (end && (*end == L' ' || *end == L'\t'))
        end++;
    if (errno != 0 || !end || *end != 0)
        return FALSE;
    if (v < 1 || v > 65535)
        return FALSE;
    *out = (int)v;
    return TRUE;
}

static int text_width(HDC dc, HFONT f, const WCHAR *s)
{
    HGDIOBJ old = SelectObject(dc, f);
    SIZE sz = {0, 0};

    GetTextExtentPoint32W(dc, s, (int)wcslen(s), &sz);
    SelectObject(dc, old);
    return sz.cx;
}

static void fill_round_rect(HDC dc, RECT r, int radius, COLORREF fill, COLORREF border)
{
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(dc, b);
    HGDIOBJ op = SelectObject(dc, p);

    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);

    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

static void draw_text(HDC dc, const WCHAR *s, RECT r, HFONT f, COLORREF c, UINT flags)
{
    SelectObject(dc, f);
    SetTextColor(dc, c);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s, -1, &r, flags);
}

static void draw_card(HDC dc, const RECT *r, const WCHAR *title, const WCHAR *suffix)
{
    int p = DS(UI_PAD);
    RECT tr;
    int tw;

    fill_round_rect(dc, *r, DS(10), CLR_CARD, CLR_BORDER);

    tr.left = r->left + p;
    tr.top = r->top + p;
    tr.right = r->right - p;
    tr.bottom = r->top + p + DS(UI_TITLE_H);
    draw_text(dc, title, tr, g.fontBold, CLR_TEXT,
              DT_LEFT | DT_SINGLELINE | DT_VCENTER);

    if (suffix && *suffix) {
        tw = text_width(dc, g.fontBold, title);
        tr.left += tw + DS(8);
        draw_text(dc, suffix, tr, g.fontSmall, CLR_MUTED,
                  DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    }
}

/* ------------------------------------------------------------------ */
/* config file                                                        */
/* ------------------------------------------------------------------ */

static void cfg_defaults(ui_cfg_t *c)
{
    StringCchCopyW(c->server_addr, 128, L"193.200.130.101");
    c->server_port = 33524;
    StringCchCopyW(c->local_addr, 128, L"127.0.0.1");
    c->local_port = 49988;
    StringCchCopyW(c->auth_key, 256, L"auth_for_tanx");
}

static void cfg_from_json(const cJSON *root, ui_cfg_t *c)
{
    const cJSON *o;
    char *s;

    cfg_defaults(c);
    if (!root)
        return;

    o = cJSON_GetObjectItemCaseSensitive(root, "server_addr");
    s = cJSON_GetStringValue((cJSON *)o);
    if (cJSON_IsString(o) && s && *s)
        u8_to_w(s, c->server_addr, 128);

    o = cJSON_GetObjectItemCaseSensitive(root, "server_port");
    if (cJSON_IsNumber(o))
        c->server_port = (int)o->valuedouble;

    o = cJSON_GetObjectItemCaseSensitive(root, "local_addr");
    s = cJSON_GetStringValue((cJSON *)o);
    if (cJSON_IsString(o) && s && *s)
        u8_to_w(s, c->local_addr, 128);

    o = cJSON_GetObjectItemCaseSensitive(root, "local_port");
    if (cJSON_IsNumber(o))
        c->local_port = (int)o->valuedouble;

    o = cJSON_GetObjectItemCaseSensitive(root, "auth_key");
    s = cJSON_GetStringValue((cJSON *)o);
    if (cJSON_IsString(o) && s)
        u8_to_w(s, c->auth_key, 256);
}

static void fill_edits_from(const ui_cfg_t *c)
{
    WCHAR b[32];

    g.loading = TRUE;
    SetWindowTextW(g.edServerAddr, c->server_addr);
    fmtw(b, 32, L"%d", c->server_port);
    SetWindowTextW(g.edServerPort, b);
    SetWindowTextW(g.edLocalAddr, c->local_addr);
    fmtw(b, 32, L"%d", c->local_port);
    SetWindowTextW(g.edLocalPort, b);
    SetWindowTextW(g.edAuthKey, c->auth_key);
    g.loading = FALSE;
    g.dirty = FALSE;
}

static void cfg_to_edits(void)
{
    fill_edits_from(&g.cfg);
}

static BOOL read_edits(ui_cfg_t *c, WCHAR *err, size_t errn, HWND *focus)
{
    WCHAR b[256];
    int port;
    int bytes;

    *focus = NULL;
    memset(c, 0, sizeof(*c));

    GetWindowTextW(g.edServerAddr, c->server_addr, 128);
    trim_w(c->server_addr);
    if (!valid_ipv4(c->server_addr)) {
        StringCchCopyW(err, errn,
                       L"服务器地址必须是 IPv4 字面量（例如 203.0.113.10），内核不支持域名");
        *focus = g.edServerAddr;
        return FALSE;
    }

    GetWindowTextW(g.edServerPort, b, 32);
    trim_w(b);
    if (!parse_port(b, &port)) {
        StringCchCopyW(err, errn, L"服务器端口必须是 1 ~ 65535 之间的整数");
        *focus = g.edServerPort;
        return FALSE;
    }
    c->server_port = port;

    GetWindowTextW(g.edLocalAddr, c->local_addr, 128);
    trim_w(c->local_addr);
    if (!valid_ipv4(c->local_addr)) {
        StringCchCopyW(err, errn, L"本地监听地址必须是 IPv4 字面量，例如 127.0.0.1");
        *focus = g.edLocalAddr;
        return FALSE;
    }

    GetWindowTextW(g.edLocalPort, b, 32);
    trim_w(b);
    if (!parse_port(b, &port)) {
        StringCchCopyW(err, errn, L"本地端口必须是 1 ~ 65535 之间的整数");
        *focus = g.edLocalPort;
        return FALSE;
    }
    c->local_port = port;

    if (c->local_port == c->server_port) {
        StringCchCopyW(err, errn, L"本地端口不能与服务器端口相同");
        *focus = g.edLocalPort;
        return FALSE;
    }

    GetWindowTextW(g.edAuthKey, c->auth_key, 256);
    bytes = WideCharToMultiByte(CP_UTF8, 0, c->auth_key, -1, NULL, 0, NULL, NULL) - 1;
    if (bytes < 1 || bytes > 127) {
        fmtw(err, errn, L"预共享密钥需为 1 ~ 127 字节（当前 %d 字节）", bytes);
        *focus = g.edAuthKey;
        return FALSE;
    }
    return TRUE;
}

static void set_hint(const WCHAR *text, COLORREF color)
{
    g.hintColor = color;
    set_text(g.lblHint, text);
    InvalidateRect(g.lblHint, NULL, TRUE);
}

static void read_cfg_file(void)
{
    char *txt;
    DWORD n = 0;
    cJSON *root;

    g.cfgMissing = !file_exists(g.cfgPath);
    if (!g.cfgMissing) {
        txt = read_all(g.cfgPath, &n);
        if (txt) {
            root = cJSON_Parse(txt);
            if (root) {
                cfg_from_json(root, &g.cfg);
                cJSON_Delete(root);
            } else {
                cfg_defaults(&g.cfg);
                g.cfgMissing = TRUE;
            }
            free(txt);
        } else {
            cfg_defaults(&g.cfg);
            g.cfgMissing = TRUE;
        }
    } else {
        cfg_defaults(&g.cfg);
    }

    cfg_to_edits();
    if (g.cfgMissing) {
        set_hint(L"cfg.json 不存在，保存后会创建", CLR_AMBER);
    } else if (!valid_ipv4(g.cfg.server_addr) || !valid_ipv4(g.cfg.local_addr) ||
               g.cfg.server_port < 1 || g.cfg.server_port > 65535 ||
               g.cfg.local_port < 1 || g.cfg.local_port > 65535) {
        set_hint(L"cfg.json 中有无效项，请修正后保存", CLR_RED);
    } else {
        set_hint(L"已与 cfg.json 同步", CLR_MUTED);
    }
}

static cJSON *load_cfg_json(void)
{
    char *txt;
    DWORD n = 0;
    cJSON *root = NULL;

    txt = read_all(g.cfgPath, &n);
    if (txt) {
        root = cJSON_Parse(txt);
        free(txt);
    }
    if (!root)
        root = cJSON_CreateObject();
    return root;
}

static void json_set_str(cJSON *root, const char *key, const WCHAR *val)
{
    char *u8 = w_to_u8(val);

    cJSON_DeleteItemFromObjectCaseSensitive(root, key);
    cJSON_AddItemToObject(root, key, cJSON_CreateString(u8 ? u8 : ""));
    free(u8);
}

static void json_set_num(cJSON *root, const char *key, double val)
{
    cJSON_DeleteItemFromObjectCaseSensitive(root, key);
    cJSON_AddItemToObject(root, key, cJSON_CreateNumber(val));
}

static BOOL save_cfg_file(void)
{
    ui_cfg_t c;
    WCHAR err[256];
    HWND focus = NULL;
    cJSON *root;
    char *txt;
    size_t len;
    BOOL ok;

    if (!read_edits(&c, err, 256, &focus)) {
        set_hint(err, CLR_RED);
        if (focus) {
            SetFocus(focus);
            SendMessageW(focus, EM_SETSEL, 0, -1);
        }
        return FALSE;
    }

    root = load_cfg_json();
    if (!root)
        return FALSE;

    json_set_str(root, "server_addr", c.server_addr);
    json_set_num(root, "server_port", (double)c.server_port);
    json_set_str(root, "local_addr", c.local_addr);
    json_set_num(root, "local_port", (double)c.local_port);
    json_set_str(root, "auth_key", c.auth_key);

    txt = cJSON_Print(root);
    cJSON_Delete(root);
    if (!txt) {
        set_hint(L"生成 cfg.json 失败", CLR_RED);
        return FALSE;
    }

    len = strlen(txt);
    {
        char *with_nl = (char *)malloc(len + 3);
        if (!with_nl) {
            cJSON_free(txt);
            return FALSE;
        }
        memcpy(with_nl, txt, len);
        with_nl[len] = '\r';
        with_nl[len + 1] = '\n';
        with_nl[len + 2] = 0;
        cJSON_free(txt);
        ok = write_all(g.cfgPath, with_nl, (DWORD)(len + 2));
        free(with_nl);
    }

    if (!ok) {
        set_hint(L"写入 cfg.json 失败（检查目录权限）", CLR_RED);
        return FALSE;
    }

    g.cfg = c;
    g.cfgMissing = FALSE;
    g.dirty = FALSE;
    set_hint(L"已保存到 cfg.json", CLR_GREEN);

    {
        WCHAR line[320];
        fmtw(line, 320, L"配置已保存：%ls:%d → %ls:%d",
             c.server_addr, c.server_port, c.local_addr, c.local_port);
        log_append_w(line, LOGK_MUTED);
    }

    refresh_status();
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* log panel                                                          */
/* ------------------------------------------------------------------ */

static void log_scroll_end(void)
{
    int n;

    if (!g.logEdit)
        return;
    n = GetWindowTextLengthW(g.logEdit);
    SendMessageW(g.logEdit, EM_SETSEL, (WPARAM)n, (LPARAM)n);
    SendMessageW(g.logEdit, EM_SCROLLCARET, 0, 0);
    SendMessageW(g.logEdit, WM_VSCROLL, SB_BOTTOM, 0);
}

static void log_clear_all(void)
{
    if (!g.logEdit)
        return;
    SetWindowTextW(g.logEdit, L"");
    g.logLines = 0;
    g.logErrors = 0;
    InvalidateRect(g.hwnd, &g.rcLog, FALSE);
}

static void log_append_w(const WCHAR *s, int kind)
{
    WCHAR line[1200];
    int n;
    int top;

    if (!g.logEdit || !s)
        return;

    if (kind == LOGK_ERROR)
        g.logErrors++;

    if (g.logLines > 6000) {
        SetWindowTextW(g.logEdit, L"");
        g.logLines = 0;
        s = L"（日志过长，已清理早期内容）";
        kind = LOGK_MUTED;
    }

    top = (int)SendMessageW(g.logEdit, EM_GETFIRSTVISIBLELINE, 0, 0);
    n = GetWindowTextLengthW(g.logEdit);
    SendMessageW(g.logEdit, EM_SETSEL, (WPARAM)n, (LPARAM)n);

    if (g.logRich) {
        CHARFORMAT2W cf;
        memset(&cf, 0, sizeof(cf));
        cf.cbSize = sizeof(cf);
        cf.dwMask = CFM_COLOR;
        cf.crTextColor = (kind == LOGK_ERROR)   ? CLR_RED
                         : (kind == LOGK_MUTED) ? CLR_MUTED
                                                : CLR_TEXT;
        SendMessageW(g.logEdit, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    }

    StringCchPrintfW(line, 1200, L"%ls\r\n", s);
    SendMessageW(g.logEdit, EM_REPLACESEL, FALSE, (LPARAM)line);
    g.logLines++;
    {
        RECT hr = g.rcLog;
        hr.bottom = hr.top + DS(g.logVisible ? UI_LOG_HEADER : UI_LOG_BAR_H);
        InvalidateRect(g.hwnd, &hr, FALSE);
    }

    if (g.autoScroll) {
        log_scroll_end();
    } else {
        int now = (int)SendMessageW(g.logEdit, EM_GETFIRSTVISIBLELINE, 0, 0);
        SendMessageW(g.logEdit, EM_LINESCROLL, 0, top - now);
    }
}

static void log_line_from_ansi(const char *s)
{
    WCHAR w[1200];
    int kind = LOGK_NORMAL;

    u8_to_w(s, w, 1200);   /* kernel output is ASCII; fallback path is harmless */

    if (strstr(s, "[pERR]") || strstr(s, "[err]"))
        kind = LOGK_ERROR;
    else if (strstr(s, "[pDBG]") || strstr(s, "[dbg]"))
        kind = LOGK_MUTED;

    log_append_w(w, kind);
}

static void log_feed(const char *p, int n)
{
    int i;

    for (i = 0; i < n; i++) {
        char c = p[i];

        if (c == '\n') {
            g.logPending[g.logPendingLen] = 0;
            log_line_from_ansi(g.logPending);
            g.logPendingLen = 0;
        } else if (c == '\r') {
            /* skip */
        } else {
            if (g.logPendingLen < (int)sizeof(g.logPending) - 1) {
                g.logPending[g.logPendingLen++] = c;
            } else {
                g.logPending[sizeof(g.logPending) - 1] = 0;
                log_line_from_ansi(g.logPending);
                g.logPendingLen = 0;
            }
        }
    }
}

static void log_copy(void)
{
    int n = GetWindowTextLengthW(g.logEdit);
    HGLOBAL mem;
    WCHAR *dst;

    if (n <= 0)
        return;
    if (!OpenClipboard(g.hwnd))
        return;
    EmptyClipboard();
    mem = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)(n + 1) * sizeof(WCHAR));
    if (mem) {
        dst = (WCHAR *)GlobalLock(mem);
        if (dst) {
            GetWindowTextW(g.logEdit, dst, n + 1);
            GlobalUnlock(mem);
            if (!SetClipboardData(CF_UNICODETEXT, mem))
                GlobalFree(mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

/* ------------------------------------------------------------------ */
/* networking / status                                                */
/* ------------------------------------------------------------------ */

static const WCHAR *state_label(void)
{
    switch (g.state) {
    case RS_STARTING: return L"启动中";
    case RS_RUNNING:  return L"运行中";
    case RS_STOPPING: return L"停止中";
    case RS_ERROR:    return L"异常退出";
    default:          return L"已停止";
    }
}

static COLORREF state_fg(void)
{
    switch (g.state) {
    case RS_RUNNING:  return CLR_GREEN;
    case RS_ERROR:    return CLR_RED;
    case RS_STARTING:
    case RS_STOPPING: return CLR_AMBER;
    default:          return CLR_MUTED;
    }
}

static COLORREF state_bg(void)
{
    switch (g.state) {
    case RS_RUNNING:  return CLR_GREEN_BG;
    case RS_ERROR:    return CLR_RED_BG;
    case RS_STARTING:
    case RS_STOPPING: return CLR_AMBER_BG;
    default:          return CLR_GRAY_BG;
    }
}

static void query_net(void)
{
    DWORD size = 0;
    DWORD rc;
    MIB_TCPTABLE_OWNER_PID *table;
    const ui_cfg_t *c = g.hProcess ? &g.runCfg : &g.cfg;
    int lport = c->local_port;
    int sport = c->server_port;
    IN_ADDR saddr;
    BOOL haveSaddr;

    g.listenOk = FALSE;
    g.portBusy = FALSE;
    g.portOwner = 0;
    g.localSessions = 0;
    g.remoteSessions = 0;

    haveSaddr = InetPtonW(AF_INET, c->server_addr, &saddr) == 1;

    if (lport <= 0 || lport > 65535)
        return;

    rc = GetExtendedTcpTable(NULL, &size, FALSE, AF_INET,
                             TCP_TABLE_OWNER_PID_ALL, 0);
    if (rc != ERROR_INSUFFICIENT_BUFFER || size == 0)
        return;

    table = (MIB_TCPTABLE_OWNER_PID *)malloc(size);
    if (!table)
        return;

    if (GetExtendedTcpTable(table, &size, FALSE, AF_INET,
                            TCP_TABLE_OWNER_PID_ALL, 0) == NO_ERROR) {
        DWORD i;
        for (i = 0; i < table->dwNumEntries; i++) {
            MIB_TCPROW_OWNER_PID *r = &table->table[i];
            int lp = (int)ntohs((u_short)r->dwLocalPort);
            int rp = (int)ntohs((u_short)r->dwRemotePort);

            if (r->dwState == MIB_TCP_STATE_LISTEN && lp == lport) {
                if (g.pid && r->dwOwningPid == g.pid) {
                    g.listenOk = TRUE;
                } else if (r->dwOwningPid != g.pid) {
                    g.portBusy = TRUE;
                    g.portOwner = r->dwOwningPid;
                }
            }

            if (g.pid && r->dwOwningPid == g.pid &&
                r->dwState == MIB_TCP_STATE_ESTAB) {
                if (lp == lport)
                    g.localSessions++;
                if (rp == sport && haveSaddr &&
                    r->dwRemoteAddr == saddr.S_un.S_addr)
                    g.remoteSessions++;
            }
        }
    }
    free(table);
}

/* Keep the s5.exe process CPU percentage (0..100 of the whole machine, like
 * Task Manager). The timer calls this once a second; the first call after a
 * start only records a baseline. */
static void cpu_reset_baseline(void)
{
    FILETIME ftCreate, ftExit, ftKernel, ftUser;
    ULARGE_INTEGER k, u;

    g.cpuPercent = 0.0;
    g.cpuReady = FALSE;
    g.cpuPrevKernel = 0;
    g.cpuPrevUser = 0;
    g.cpuPrevTick = 0;

    if (!g.hProcess)
        return;
    if (!GetProcessTimes(g.hProcess, &ftCreate, &ftExit, &ftKernel, &ftUser))
        return;

    k.LowPart = ftKernel.dwLowDateTime;
    k.HighPart = ftKernel.dwHighDateTime;
    u.LowPart = ftUser.dwLowDateTime;
    u.HighPart = ftUser.dwHighDateTime;
    g.cpuPrevKernel = k.QuadPart;
    g.cpuPrevUser = u.QuadPart;
    g.cpuPrevTick = GetTickCount64();
    g.cpuReady = TRUE;
}

static void update_cpu(void)
{
    FILETIME ftCreate, ftExit, ftKernel, ftUser;
    ULARGE_INTEGER k, u;
    ULONGLONG now, dk, du, dt;
    int cpus = g.cpuCount > 0 ? g.cpuCount : 1;

    if (!g.hProcess || !g.cpuReady) {
        g.cpuPercent = 0.0;
        return;
    }
    if (!GetProcessTimes(g.hProcess, &ftCreate, &ftExit, &ftKernel, &ftUser)) {
        g.cpuPercent = 0.0;
        return;
    }

    k.LowPart = ftKernel.dwLowDateTime;
    k.HighPart = ftKernel.dwHighDateTime;
    u.LowPart = ftUser.dwLowDateTime;
    u.HighPart = ftUser.dwHighDateTime;
    now = GetTickCount64();

    if (g.cpuPrevTick && now > g.cpuPrevTick) {
        dk = (k.QuadPart > g.cpuPrevKernel) ? k.QuadPart - g.cpuPrevKernel : 0;
        du = (u.QuadPart > g.cpuPrevUser) ? u.QuadPart - g.cpuPrevUser : 0;
        dt = now - g.cpuPrevTick;
        if (dt) {
            g.cpuPercent = 100.0 * (double)(dk + du) /
                           ((double)dt * 10000.0 * (double)cpus);
            if (g.cpuPercent < 0.0)
                g.cpuPercent = 0.0;
            if (g.cpuPercent > 100.0)
                g.cpuPercent = 100.0;
        }
    }

    g.cpuPrevKernel = k.QuadPart;
    g.cpuPrevUser = u.QuadPart;
    g.cpuPrevTick = now;
}

static void poll_process(void)
{
    DWORD code = 0;

    if (!g.hProcess)
        return;
    if (!GetExitCodeProcess(g.hProcess, &code))
        return;
    if (code == STILL_ACTIVE)
        return;

    CloseHandle(g.hProcess);
    g.hProcess = NULL;
    g.exitCode = code;
    g.pid = 0;
    g.listenOk = FALSE;
    g.localSessions = 0;
    g.remoteSessions = 0;
    g.cpuPercent = 0.0;
    g.cpuReady = FALSE;
    g.state = g.userStop ? RS_STOPPED : (code == 0 ? RS_STOPPED : RS_ERROR);

    {
        WCHAR line[256];
        if (code == 0)
            fmtw(line, 256, L"内核进程已退出（代码 0）");
        else
            fmtw(line, 256, L"内核进程异常退出，退出代码 %lu", code);
        log_append_w(line, code == 0 ? LOGK_MUTED : LOGK_ERROR);
    }

    if (g.state == RS_ERROR)
        FlashWindowEx(&(FLASHWINFO){ sizeof(FLASHWINFO), g.hwnd,
                                     FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0 });
    refresh_status();
}

static void refresh_status(void)
{
    WCHAR title[160];
    RECT hr;

    if (!g.hwnd)
        return;

    fmtw(title, 160, L"%ls — %ls%ls", APP_NAME, state_label(),
         g.dirty ? L" *" : L"");
    set_text(g.hwnd, title);

    if (wcscmp(g.pillText, state_label()) != 0) {
        StringCchCopyW(g.pillText, 32, state_label());
        layout_ui();
    }
    InvalidateRect(g.hwnd, &g.rcPill, FALSE);
    InvalidateRect(g.hwnd, &g.rcStatus, FALSE);
    hr = g.rcLog;
    hr.bottom = hr.top + DS(g.logVisible ? UI_LOG_HEADER : UI_LOG_BAR_H);
    InvalidateRect(g.hwnd, &hr, FALSE);

    EnableWindow(g.btnStart, g.hProcess == NULL);
    EnableWindow(g.btnStop, g.hProcess != NULL);
    set_text(g.btnLogToggle, g.logVisible ? L"收起日志" : L"展开日志");
}

/* ------------------------------------------------------------------ */
/* child process                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    HWND   hwnd;
    HANDLE rd;
} reader_arg_t;

static DWORD WINAPI reader_thread(LPVOID param)
{
    reader_arg_t *a = (reader_arg_t *)param;
    char buf[4096];

    for (;;) {
        DWORD n = 0;
        char *copy;

        if (!ReadFile(a->rd, buf, sizeof(buf), &n, NULL) || n == 0)
            break;
        copy = (char *)malloc(n);
        if (!copy)
            continue;
        memcpy(copy, buf, n);
        if (!PostMessageW(a->hwnd, WM_APP_LOG_DATA, (WPARAM)n, (LPARAM)copy))
            free(copy);
    }
    CloseHandle(a->rd);
    PostMessageW(a->hwnd, WM_APP_LOG_EOF, 0, 0);
    free(a);
    return 0;
}

static void ensure_job(void)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;

    if (g.hJob)
        return;
    g.hJob = CreateJobObjectW(NULL, NULL);
    if (!g.hJob)
        return;
    memset(&info, 0, sizeof(info));
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(g.hJob, JobObjectExtendedLimitInformation,
                            &info, sizeof(info));
}

static void start_kernel(void)
{
    SECURITY_ATTRIBUTES sa;
    HANDLE rd = NULL, wr = NULL, nul = INVALID_HANDLE_VALUE;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    WCHAR cmd[PATH_W * 2];
    reader_arg_t *arg;
    HANDLE th;

    if (g.hProcess)
        return;

    if (!file_exists(g.exePath)) {
        WCHAR msg[PATH_W + 128];
        fmtw(msg, PATH_W + 128,
             L"找不到内核程序：\n%ls\n\n请把 s5ui.exe 与 s5.exe 放在同一目录后重试。",
             g.exePath);
        MessageBoxW(g.hwnd, msg, APP_NAME, MB_OK | MB_ICONERROR);
        return;
    }

    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    if (!CreatePipe(&rd, &wr, &sa, 0))
        return;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    nul = CreateFileW(L"\\\\.\\NUL", GENERIC_READ | GENERIC_WRITE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                      OPEN_EXISTING, 0, NULL);

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nul;
    si.hStdOutput = wr;
    si.hStdError = wr;

    if (FAILED(StringCchPrintfW(cmd, PATH_W * 2, L"\"%ls\"", g.exePath))) {
        CloseHandle(rd);
        CloseHandle(wr);
        if (nul != INVALID_HANDLE_VALUE)
            CloseHandle(nul);
        return;
    }

    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessW(g.exePath, cmd, NULL, NULL, TRUE,
                        CREATE_NO_WINDOW, NULL, g.exeDir, &si, &pi)) {
        WCHAR msg[256];
        fmtw(msg, 256, L"启动 s5.exe 失败，错误码 %lu", GetLastError());
        MessageBoxW(g.hwnd, msg, APP_NAME, MB_OK | MB_ICONERROR);
        log_append_w(msg, LOGK_ERROR);
        CloseHandle(rd);
        CloseHandle(wr);
        if (nul != INVALID_HANDLE_VALUE)
            CloseHandle(nul);
        return;
    }

    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE)
        CloseHandle(nul);
    CloseHandle(pi.hThread);

    ensure_job();
    if (g.hJob)
        AssignProcessToJobObject(g.hJob, pi.hProcess);

    arg = (reader_arg_t *)malloc(sizeof(*arg));
    if (arg) {
        arg->hwnd = g.hwnd;
        arg->rd = rd;
        th = CreateThread(NULL, 0, reader_thread, arg, 0, NULL);
        if (th) {
            CloseHandle(th);
        } else {
            CloseHandle(rd);
            free(arg);
        }
    } else {
        CloseHandle(rd);
    }

    g.hProcess = pi.hProcess;
    g.pid = pi.dwProcessId;
    g.startTick = GetTickCount64();
    g.userStop = FALSE;
    g.state = RS_STARTING;
    g.listenOk = FALSE;
    g.localSessions = 0;
    g.remoteSessions = 0;
    cpu_reset_baseline();
    g.runCfg = g.cfg;

    {
        WCHAR line[320];
        fmtw(line, 320, L"──── 启动内核 · %ls:%d → %ls:%d ────",
             g.runCfg.local_addr, g.runCfg.local_port,
             g.runCfg.server_addr, g.runCfg.server_port);
        log_append_w(line, LOGK_MUTED);
    }

    refresh_status();
}

static void stop_kernel(BOOL user)
{
    DWORD code = 0;

    if (!g.hProcess) {
        g.state = RS_STOPPED;
        refresh_status();
        return;
    }

    g.userStop = user;
    g.state = RS_STOPPING;
    refresh_status();
    log_append_w(user ? L"正在停止内核…" : L"正在结束内核…", LOGK_MUTED);

    TerminateProcess(g.hProcess, 0);
    WaitForSingleObject(g.hProcess, 3000);

    GetExitCodeProcess(g.hProcess, &code);
    CloseHandle(g.hProcess);
    g.hProcess = NULL;
    g.pid = 0;
    g.exitCode = code;
    g.listenOk = FALSE;
    g.localSessions = 0;
    g.remoteSessions = 0;
    g.cpuPercent = 0.0;
    g.cpuReady = FALSE;
    g.state = RS_STOPPED;

    log_append_w(L"内核已停止", LOGK_MUTED);
    refresh_status();

    if (g.hJob) {
        CloseHandle(g.hJob);
        g.hJob = NULL;
    }
}

/* ------------------------------------------------------------------ */
/* fonts / controls / layout                                          */
/* ------------------------------------------------------------------ */

static HFONT mkfont(const WCHAR *face, int pt, int weight)
{
    return CreateFontW(-MulDiv(pt, (int)g.dpi, 72), 0, 0, 0, weight,
                       FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}

static void create_fonts(void)
{
    if (g.font)
        DeleteObject(g.font);
    if (g.fontBold)
        DeleteObject(g.fontBold);
    if (g.fontSmall)
        DeleteObject(g.fontSmall);
    if (g.fontTitle)
        DeleteObject(g.fontTitle);
    if (g.fontMono)
        DeleteObject(g.fontMono);
    if (g.fontPill)
        DeleteObject(g.fontPill);
    if (g.fontMetric)
        DeleteObject(g.fontMetric);

    g.font      = mkfont(L"Microsoft YaHei UI", 9, FW_NORMAL);
    g.fontBold  = mkfont(L"Microsoft YaHei UI", 9, FW_SEMIBOLD);
    g.fontSmall = mkfont(L"Microsoft YaHei UI", 8, FW_NORMAL);
    g.fontTitle = mkfont(L"Microsoft YaHei UI", 13, FW_BOLD);
    g.fontMono  = mkfont(L"Consolas", 9, FW_NORMAL);
    g.fontPill  = mkfont(L"Microsoft YaHei UI", 9, FW_SEMIBOLD);
    g.fontMetric = mkfont(L"Microsoft YaHei UI", 24, FW_BOLD);
}

static HWND mk_static(const WCHAR *text, DWORD style, int id)
{
    HWND h = CreateWindowExW(0, L"STATIC", text,
                             WS_CHILD | WS_VISIBLE | style,
                             0, 0, 10, 10, g.hwnd, (HMENU)(INT_PTR)id,
                             g.inst, NULL);
    SendMessageW(h, WM_SETFONT, (WPARAM)g.font, TRUE);
    return h;
}

static HWND mk_edit(int id, DWORD extra)
{
    HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                             ES_AUTOHSCROLL | extra,
                             0, 0, 10, 10, g.hwnd, (HMENU)(INT_PTR)id,
                             g.inst, NULL);
    SendMessageW(h, WM_SETFONT, (WPARAM)g.font, TRUE);
    SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                 MAKELPARAM(DS(7), DS(7)));
    return h;
}

static HWND mk_button(const WCHAR *text, int id, DWORD extra)
{
    HWND h = CreateWindowExW(0, L"BUTTON", text,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                             BS_PUSHBUTTON | extra,
                             0, 0, 10, 10, g.hwnd, (HMENU)(INT_PTR)id,
                             g.inst, NULL);
    SendMessageW(h, WM_SETFONT, (WPARAM)g.font, TRUE);
    return h;
}

static HWND mk_check(const WCHAR *text, int id)
{
    HWND h = CreateWindowExW(0, L"BUTTON", text,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                             0, 0, 10, 10, g.hwnd, (HMENU)(INT_PTR)id,
                             g.inst, NULL);
    SendMessageW(h, WM_SETFONT, (WPARAM)g.font, TRUE);
    return h;
}

static HWND create_log_edit(void)
{
    HWND h = NULL;
    HMODULE rich;

    rich = LoadLibraryW(L"Msftedit.dll");
    if (rich) {
        h = CreateWindowExW(0, L"RICHEDIT50W", L"",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                            ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL |
                            WS_VSCROLL,
                            0, 0, 10, 10, g.hwnd,
                            (HMENU)(INT_PTR)IDC_LOG_EDIT, g.inst, NULL);
    }
    if (h) {
        g.logRich = TRUE;
    } else {
        rich = LoadLibraryW(L"Riched20.dll");
        if (rich) {
            h = CreateWindowExW(0, L"RICHEDIT20W", L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL |
                                WS_VSCROLL,
                                0, 0, 10, 10, g.hwnd,
                                (HMENU)(INT_PTR)IDC_LOG_EDIT, g.inst, NULL);
        }
        if (h)
            g.logRich = TRUE;
    }
    if (!h) {
        h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                            ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL |
                            WS_VSCROLL,
                            0, 0, 10, 10, g.hwnd,
                            (HMENU)(INT_PTR)IDC_LOG_EDIT, g.inst, NULL);
        g.logRich = FALSE;
    }

    SendMessageW(h, WM_SETFONT, (WPARAM)g.fontMono, TRUE);
    if (g.logRich) {
        SendMessageW(h, EM_SETBKGNDCOLOR, 0, (LPARAM)CLR_CARD);
        SendMessageW(h, EM_EXLIMITTEXT, 0, (LPARAM)0x7FFFFFF0);
    } else {
        SendMessageW(h, EM_SETLIMITTEXT, 0x7FFFFFF0, 0);
    }
    SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                 MAKELPARAM(DS(6), DS(6)));
    return h;
}

static const WCHAR *kCfgLabels[5] = {
    L"本地地址",
    L"本地端口",
    L"服务器地址",
    L"服务器端口",
    L"预共享密钥"
};

static void create_children(void)
{
    int i;

    for (i = 0; i < 5; i++) {
        g.lblCfg[i] = mk_static(kCfgLabels[i],
                                SS_RIGHT | SS_CENTERIMAGE,
                                IDC_LBL_CFG_BASE + i);
    }

    g.edServerAddr = mk_edit(IDC_EDIT_SERVER_ADDR, 0);
    SendMessageW(g.edServerAddr, EM_SETLIMITTEXT, 127, 0);
    g.edServerPort = mk_edit(IDC_EDIT_SERVER_PORT, ES_NUMBER);
    SendMessageW(g.edServerPort, EM_SETLIMITTEXT, 5, 0);
    g.edLocalAddr = mk_edit(IDC_EDIT_LOCAL_ADDR, 0);
    SendMessageW(g.edLocalAddr, EM_SETLIMITTEXT, 127, 0);
    g.edLocalPort = mk_edit(IDC_EDIT_LOCAL_PORT, ES_NUMBER);
    SendMessageW(g.edLocalPort, EM_SETLIMITTEXT, 5, 0);
    g.edAuthKey = mk_edit(IDC_EDIT_AUTH, ES_PASSWORD);
    SendMessageW(g.edAuthKey, EM_SETLIMITTEXT, 127, 0);
    SendMessageW(g.edAuthKey, EM_SETPASSWORDCHAR, 0x25CF, 0);

    g.chkShowKey = mk_check(L"显示密钥", IDC_CHK_SHOWKEY);

    g.lblHint = mk_static(L"", SS_LEFT | SS_ENDELLIPSIS,
                          IDC_LBL_HINT);
    SendMessageW(g.lblHint, WM_SETFONT, (WPARAM)g.fontSmall, TRUE);

    g.btnSave = mk_button(L"保存配置", IDC_BTN_SAVE, 0);
    g.btnRestart = mk_button(L"重启内核", IDC_BTN_RESTART, 0);

    g.btnStart = mk_button(L"启动", IDC_BTN_START, 0);
    g.btnStop = mk_button(L"停止", IDC_BTN_STOP, 0);
    g.btnLogToggle = mk_button(L"展开日志", IDC_BTN_LOG_TOGGLE, 0);

    g.logEdit = create_log_edit();
    g.btnLogClear = mk_button(L"清空", IDC_BTN_LOG_CLEAR, 0);
    g.btnLogCopy = mk_button(L"复制", IDC_BTN_LOG_COPY, 0);
    g.chkAutoScroll = mk_check(L"自动滚动", IDC_CHK_AUTOSCROLL);
    SendMessageW(g.chkAutoScroll, BM_SETCHECK,
                 g.autoScroll ? BST_CHECKED : BST_UNCHECKED, 0);
}

static void layout_ui(void)
{
    RECT rc;
    int W, H;
    int m, headerH, gap, p, titleH, rowCfg, editH, btnH, hintH, chkH;
    int top, bottom, cardsTop, cardsBottom, cardH, cfgContent;
    int logTop, logH = 0, totalW, cfgW;
    int cx, cw, y, lw, editX, editW;
    int bw, footerH, fy, bh, bx, by, pillW;
    int logBarH, logHeaderH;
    HDC dc;
    int i;

    if (!g.hwnd)
        return;
    GetClientRect(g.hwnd, &rc);
    W = rc.right;
    H = rc.bottom;
    if (W <= 0 || H <= 0)
        return;

    m = DS(UI_MARGIN);
    headerH = DS(UI_HEADER_H);
    gap = DS(UI_GAP);
    p = DS(UI_PAD);
    titleH = DS(UI_TITLE_H);
    rowCfg = DS(UI_ROW_CFG);
    editH = DS(UI_EDIT_H);
    btnH = DS(UI_BTN_H);
    hintH = DS(UI_HINT_H);
    chkH = DS(UI_CHK_H);
    footerH = btnH;

    SetRect(&g.rcHeader, 0, 0, W, headerH);

    top = headerH + m;
    bottom = H - m;

    /* The two cards are content-sized. The log card is always present as a
     * bar; when expanded it receives every extra pixel of height. */
    cfgContent = p + titleH + DS(10) + 5 * rowCfg + DS(2) + hintH +
                 DS(8) + chkH + DS(10) + btnH + p;
    cardH = cfgContent;

    cardsTop = top;
    cardsBottom = cardsTop + cardH;
    logTop = cardsBottom + gap;
    logBarH = DS(UI_LOG_BAR_H);
    logHeaderH = DS(UI_LOG_HEADER);
    g.compactClientH = logTop + logBarH + m;
    g.minClientExpanded = g.compactClientH - logBarH + DS(UI_LOG_MIN_H);

    totalW = W - 2 * m;
    cfgW = (int)(totalW * 0.46);
    if (cfgW < DS(370))
        cfgW = DS(370);
    if (totalW - cfgW < DS(320))
        cfgW = totalW - DS(320);
    if (cfgW < DS(300))
        cfgW = DS(300);

    SetRect(&g.rcCfg, m, cardsTop, m + cfgW, cardsBottom);
    SetRect(&g.rcStatus, m + cfgW + gap, cardsTop, W - m, cardsBottom);

    if (g.logVisible) {
        logH = bottom - logTop;
        if (logH < DS(UI_LOG_MIN_H))
            logH = DS(UI_LOG_MIN_H);
        if (logTop + logH > H)
            logH = H - logTop;
        if (logH < 0)
            logH = 0;
    } else {
        logH = logBarH;
    }
    SetRect(&g.rcLog, m, logTop, W - m, logTop + logH);
    g.logH = logH;

    /* header: start/stop; the state pill lives in the config card */
    bh = DS(UI_BTN_H);
    by = (headerH - bh) / 2;
    bx = W - m;

    bx -= DS(74);
    move_ctl(g.btnStop, bx, by, DS(74), bh);
    bx -= DS(6) + DS(74);
    move_ctl(g.btnStart, bx, by, DS(74), bh);

    dc = GetDC(g.hwnd);
    pillW = text_width(dc, g.fontPill, state_label()) + DS(44);
    ReleaseDC(g.hwnd, dc);
    if (pillW < DS(82))
        pillW = DS(82);
    SetRect(&g.rcPill, g.rcCfg.right - p - pillW,
            g.rcCfg.top + p + (titleH - DS(26)) / 2,
            g.rcCfg.right - p,
            g.rcCfg.top + p + (titleH - DS(26)) / 2 + DS(26));

    /* config card: fixed compact row pitch */
    cx = g.rcCfg.left + p;
    cw = g.rcCfg.right - p - cx;
    lw = DS(80);
    editX = cx + lw + DS(10);
    editW = cx + cw - editX;
    fy = g.rcCfg.bottom - p - footerH;

    {
        HWND edits[5] = { g.edLocalAddr, g.edLocalPort, g.edServerAddr,
                          g.edServerPort, g.edAuthKey };

        y = g.rcCfg.top + p + titleH + DS(10);
        for (i = 0; i < 5; i++) {
            move_ctl(g.lblCfg[i], cx, y + (rowCfg - DS(20)) / 2, lw, DS(20));
            move_ctl(edits[i], editX, y + (rowCfg - editH) / 2, editW, editH);
            y += rowCfg;
        }

        move_ctl(g.lblHint, cx, y + DS(2), cw, hintH);
        move_ctl(g.chkShowKey, editX, y + DS(2) + hintH + DS(8),
                 DS(110), chkH);
    }

    bw = (cw - DS(8)) / 2;
    move_ctl(g.btnSave, cx, fy, bw, footerH);
    move_ctl(g.btnRestart, cx + bw + DS(8), fy, bw, footerH);

    /* status card: three value tiles plus three detail rows, all painted */
    {
        int sx = g.rcStatus.left + p;
        int sw = g.rcStatus.right - p - sx;
        int sy = g.rcStatus.top + p + titleH + DS(10);
        int footRowH = DS(24);
        int footY = g.rcStatus.bottom - p - footRowH * STAT_FOOT_ROWS;
        int tileGap = DS(10);
        int tileW = (sw - (STAT_TILES - 1) * tileGap) / STAT_TILES;
        int tileH = (footY - DS(12)) - sy;

        if (tileH < DS(80))
            tileH = DS(80);
        for (i = 0; i < STAT_TILES; i++) {
            int tx = sx + i * (tileW + tileGap);
            SetRect(&g.rcStatTile[i], tx, sy, tx + tileW, sy + tileH);
        }
        for (i = 0; i < STAT_FOOT_ROWS; i++)
            SetRect(&g.rcStatFoot[i], sx, footY + i * footRowH,
                    sx + sw, footY + (i + 1) * footRowH);
    }

    /* log card: header bar always; body and extra controls only when open */
    {
        RECT lr = g.rcLog;
        int headerRegion = g.logVisible ? logHeaderH : logBarH;
        int ry = lr.top + (headerRegion - DS(24)) / 2;
        int rx = lr.right - DS(14);

        rx -= DS(84);
        move_ctl(g.btnLogToggle, rx, ry, DS(84), DS(24));
        show_if(g.btnLogToggle, TRUE);

        if (g.logVisible) {
            int rx2 = rx;
            rx2 -= DS(8) + DS(52);
            move_ctl(g.btnLogClear, rx2, ry, DS(52), DS(24));
            rx2 -= DS(8) + DS(52);
            move_ctl(g.btnLogCopy, rx2, ry, DS(52), DS(24));
            rx2 -= DS(8) + DS(92);
            move_ctl(g.chkAutoScroll, rx2, ry, DS(92), DS(24));

            move_ctl(g.logEdit, lr.left + DS(12), lr.top + logHeaderH + DS(2),
                     (lr.right - lr.left) - DS(24),
                     (lr.bottom - lr.top) - logHeaderH - DS(14));

            show_if(g.logEdit, TRUE);
            show_if(g.btnLogClear, TRUE);
            show_if(g.btnLogCopy, TRUE);
            show_if(g.chkAutoScroll, TRUE);
        } else {
            show_if(g.logEdit, FALSE);
            show_if(g.btnLogClear, FALSE);
            show_if(g.btnLogCopy, FALSE);
            show_if(g.chkAutoScroll, FALSE);
        }
    }

    RedrawWindow(g.hwnd, NULL, NULL,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    if (g.logVisible && g.autoScroll)
        log_scroll_end();
}

/* ------------------------------------------------------------------ */
/* painting                                                           */
/* ------------------------------------------------------------------ */

static void paint_brand(HDC dc)
{
    int markS = DS(28);
    int markX = DS(16);
    int markY = (g.rcHeader.bottom - markS) / 2;
    RECT mr;
    RECT tr;

    SetRect(&mr, markX, markY, markX + markS, markY + markS);
    fill_round_rect(dc, mr, DS(8), CLR_ACCENT, CLR_ACCENT);
    draw_text(dc, L"s5", mr, g.fontTitle, CLR_CARD,
              DT_CENTER | DT_SINGLELINE | DT_VCENTER);

    tr.left = markX + markS + DS(10);
    tr.top = DS(8);
    tr.right = g.rcHeader.right - DS(12) - (2 * DS(74) + DS(6)) - DS(16);
    tr.bottom = tr.top + DS(20);
    if (tr.right > tr.left)
        draw_text(dc, APP_NAME, tr, g.fontTitle, CLR_TEXT,
                  DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

    tr.top = DS(28);
    tr.bottom = tr.top + DS(16);
    if (tr.right > tr.left)
        draw_text(dc, L"SOCKS5 over TLS · 本地加密隧道", tr, g.fontSmall,
                  CLR_MUTED, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
}

static void paint_pill(HDC dc)
{
    RECT r = g.rcPill;
    int d = DS(7);
    int dx = r.left + DS(12);
    int dy = (r.top + r.bottom) / 2 - d / 2;
    RECT tr;
    HBRUSH b;
    HPEN p;
    HGDIOBJ ob, op;
    COLORREF fg = state_fg();

    fill_round_rect(dc, r, (r.bottom - r.top) / 2, state_bg(), state_bg());

    b = CreateSolidBrush(fg);
    p = CreatePen(PS_NULL, 0, fg);
    ob = SelectObject(dc, b);
    op = SelectObject(dc, p);
    Ellipse(dc, dx, dy, dx + d, dy + d);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);

    SetRect(&tr, dx + d + DS(7), r.top, r.right - DS(10), r.bottom);
    draw_text(dc, state_label(), tr, g.fontPill, fg,
              DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
}

static void paint_stats(HDC dc)
{
    static const WCHAR *labels[STAT_TILES] = {
        L"本地会话", L"远端会话", L"CPU 占用率"
    };
    static const WCHAR *caps[STAT_TILES] = {
        L"本地连接", L"上游 TLS", L"s5.exe 进程"
    };
    static const WCHAR *footLabels[STAT_FOOT_ROWS] = {
        L"内核进程", L"监听地址", L"远端服务器"
    };
    WCHAR vals[STAT_TILES][64];
    WCHAR footVals[STAT_FOOT_ROWS][512];
    WCHAR up[32];
    BOOL running = g.hProcess != NULL;
    const ui_cfg_t *c = running ? &g.runCfg : &g.cfg;
    ULONGLONG secs = (GetTickCount64() - g.startTick) / 1000;
    unsigned long hh = (unsigned long)(secs / 3600);
    unsigned long mm = (unsigned long)((secs / 60) % 60);
    unsigned long ss = (unsigned long)(secs % 60);
    COLORREF tileValColor = running ? CLR_TEXT : CLR_MUTED;
    RECT r;
    int i;

    if (running) {
        fmtw(vals[0], 64, L"%d", g.localSessions);
        fmtw(vals[1], 64, L"%d", g.remoteSessions);
        fmtw(vals[2], 64, L"%.1f%%", g.cpuPercent);
    } else {
        StringCchCopyW(vals[0], 64, L"—");
        StringCchCopyW(vals[1], 64, L"—");
        StringCchCopyW(vals[2], 64, L"—");
    }

    for (i = 0; i < STAT_TILES; i++) {
        RECT tile = g.rcStatTile[i];

        fill_round_rect(dc, tile, DS(8), CLR_TILE, CLR_BORDER);

        SetRect(&r, tile.left + DS(12), tile.top + DS(10),
                tile.right - DS(12), tile.top + DS(30));
        draw_text(dc, labels[i], r, g.font, CLR_MUTED,
                  DT_LEFT | DT_SINGLELINE | DT_VCENTER);

        SetRect(&r, tile.left + DS(4), tile.top + DS(30),
                tile.right - DS(4), tile.bottom - DS(24));
        draw_text(dc, vals[i], r, g.fontMetric, tileValColor,
                  DT_CENTER | DT_SINGLELINE | DT_VCENTER);

        SetRect(&r, tile.left + DS(4), tile.bottom - DS(24),
                tile.right - DS(4), tile.bottom - DS(6));
        draw_text(dc, caps[i], r, g.fontSmall, CLR_MUTED,
                  DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    }

    fmtw(up, 32, L"%02lu:%02lu:%02lu", hh, mm, ss);
    switch (g.state) {
    case RS_RUNNING:
        fmtw(footVals[0], 512, L"运行中 · PID %lu · 已运行 %ls", g.pid, up);
        break;
    case RS_STARTING:
        fmtw(footVals[0], 512, L"启动中 · PID %lu", g.pid);
        break;
    case RS_STOPPING:
        StringCchCopyW(footVals[0], 512, L"正在停止…");
        break;
    case RS_ERROR:
        fmtw(footVals[0], 512, L"异常退出 · 代码 %lu", g.exitCode);
        break;
    default:
        StringCchCopyW(footVals[0], 512, L"已停止");
        break;
    }

    if (running) {
        if (g.listenOk)
            fmtw(footVals[1], 512, L"%ls:%d · 已监听",
                 c->local_addr, c->local_port);
        else if (g.portBusy)
            fmtw(footVals[1], 512, L"未监听 · 端口被 PID %lu 占用", g.portOwner);
        else
            fmtw(footVals[1], 512, L"%ls:%d · 等待监听…",
                 c->local_addr, c->local_port);
    } else if (g.portBusy) {
        fmtw(footVals[1], 512, L"%ls:%d · 被 PID %lu 占用",
             c->local_addr, c->local_port, g.portOwner);
    } else {
        fmtw(footVals[1], 512, L"%ls:%d · 未监听",
             c->local_addr, c->local_port);
    }
    fmtw(footVals[2], 512, L"%ls:%d", c->server_addr, c->server_port);

    {
        int labelW = DS(72);
        COLORREF colors[STAT_FOOT_ROWS];

        colors[0] = state_fg();
        colors[1] = g.listenOk ? CLR_GREEN : (g.portBusy ? CLR_RED : CLR_MUTED);
        colors[2] = running ? CLR_TEXT : CLR_MUTED;

        for (i = 0; i < STAT_FOOT_ROWS; i++) {
            RECT row = g.rcStatFoot[i];

            SetRect(&r, row.left, row.top, row.left + labelW, row.bottom);
            draw_text(dc, footLabels[i], r, g.font, CLR_MUTED,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            SetRect(&r, row.left + labelW + DS(8), row.top, row.right, row.bottom);
            draw_text(dc, footVals[i], r, g.font, colors[i],
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        }
    }
}

static void paint_ui(HDC target)
{
    RECT rc;
    int W, H;
    HDC dc;
    HBITMAP bmp;
    HGDIOBJ old;
    HBRUSH br;

    GetClientRect(g.hwnd, &rc);
    W = rc.right;
    H = rc.bottom;
    if (W <= 0 || H <= 0)
        return;

    dc = CreateCompatibleDC(target);
    bmp = CreateCompatibleBitmap(target, W, H);
    old = SelectObject(dc, bmp);

    FillRect(dc, &rc, g.brBg);

    FillRect(dc, &g.rcHeader, g.brWhite);
    {
        RECT line;
        SetRect(&line, 0, g.rcHeader.bottom - 1, W, g.rcHeader.bottom);
        br = CreateSolidBrush(CLR_BORDER);
        FillRect(dc, &line, br);
        DeleteObject(br);
    }

    paint_brand(dc);

    draw_card(dc, &g.rcCfg, L"配置", L"cfg.json");
    draw_card(dc, &g.rcStatus, L"运行状态", L"每 1 秒刷新");
    paint_stats(dc);
    paint_pill(dc);

    {
        RECT tr;
        RECT line;
        int hh = DS(g.logVisible ? UI_LOG_HEADER : UI_LOG_BAR_H);
        int reserve;
        int tw;
        WCHAR suffix[160];

        fill_round_rect(dc, g.rcLog, DS(10), CLR_CARD, CLR_BORDER);
        SetRect(&tr, g.rcLog.left + DS(UI_PAD), g.rcLog.top,
                g.rcLog.right - DS(UI_PAD), g.rcLog.top + hh);
        reserve = DS(14) + DS(84) + DS(10);
        if (g.logVisible)
            reserve += DS(8) + DS(52) + DS(8) + DS(52) + DS(8) + DS(92);
        if (tr.right - reserve > tr.left)
            tr.right -= reserve;
        draw_text(dc, L"运行日志", tr, g.fontBold, CLR_TEXT,
                  DT_LEFT | DT_SINGLELINE | DT_VCENTER);
        tw = text_width(dc, g.fontBold, L"运行日志");
        tr.left += tw + DS(8);
        fmtw(suffix, 160, L"s5 内核 stdout / stderr · %lu 行 · %lu 错误",
             (unsigned long)g.logLines, (unsigned long)g.logErrors);
        draw_text(dc, suffix, tr, g.fontSmall, CLR_MUTED,
                  DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

        if (g.logVisible) {
            SetRect(&line, g.rcLog.left + DS(12), g.rcLog.top + hh,
                    g.rcLog.right - DS(12), g.rcLog.top + hh + 1);
            br = CreateSolidBrush(CLR_BORDER);
            FillRect(dc, &line, br);
            DeleteObject(br);
        }
    }

    BitBlt(target, 0, 0, W, H, dc, 0, 0, SRCCOPY);

    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
}

/* ------------------------------------------------------------------ */
/* settings (registry)                                                */
/* ------------------------------------------------------------------ */

static void load_settings(void)
{
    HKEY k;
    DWORD v = 0, sz = 0;
    RECT r;

    /* The log starts collapsed on every launch; only auto-scroll and the
     * window position are remembered. */
    g.logVisible = FALSE;
    g.autoScroll = TRUE;
    g.hasSavedRect = FALSE;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS)
        return;

    sz = sizeof(v);
    if (RegQueryValueExW(k, L"AutoScroll", NULL, NULL, (LPBYTE)&v, &sz) == ERROR_SUCCESS)
        g.autoScroll = v != 0;

    sz = sizeof(r);
    if (RegQueryValueExW(k, L"WindowRect", NULL, NULL, (LPBYTE)&r, &sz) == ERROR_SUCCESS &&
        sz == sizeof(r) && r.right - r.left >= 700 && r.bottom - r.top >= 420) {
        g.savedRect = r;
        g.hasSavedRect = TRUE;
    }
    RegCloseKey(k);
}

static void save_settings(void)
{
    HKEY k;
    DWORD v;
    RECT r;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, NULL, 0,
                        KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS)
        return;

    if (!IsIconic(g.hwnd) && !IsZoomed(g.hwnd)) {
        GetWindowRect(g.hwnd, &r);
        RegSetValueExW(k, L"WindowRect", 0, REG_BINARY, (const BYTE *)&r, sizeof(r));
    }
    v = g.autoScroll ? 1 : 0;
    RegSetValueExW(k, L"AutoScroll", 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
    RegCloseKey(k);
}

/* ------------------------------------------------------------------ */
/* commands                                                           */
/* ------------------------------------------------------------------ */

/* Hiding the log collapses the window to its content height; showing it again
 * restores the previous expanded height. Keeps both states free of dead space. */
static void fit_window_for_log(BOOL show)
{
    RECT wr, cr, work;
    int ncH, target, compactOuter;

    if (IsZoomed(g.hwnd) || IsIconic(g.hwnd) || !g.compactClientH)
        return;

    GetWindowRect(g.hwnd, &wr);
    GetClientRect(g.hwnd, &cr);
    ncH = (wr.bottom - wr.top) - cr.bottom;
    compactOuter = g.compactClientH + ncH;

    if (!show) {
        if (wr.bottom - wr.top > compactOuter + DS(2))
            g.expandedH = wr.bottom - wr.top;
        target = compactOuter;
    } else {
        int minOuter = g.minClientExpanded + ncH;

        target = g.expandedH ? g.expandedH : DS(UI_DEF_H);
        if (target < minOuter)
            target = minOuter;
    }

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    if (wr.top + target > work.bottom)
        wr.top = work.bottom - target;
    if (wr.top < work.top)
        wr.top = work.top;

    SetWindowPos(g.hwnd, NULL, wr.left, wr.top,
                 wr.right - wr.left, target,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

static void toggle_log(void)
{
    if (g.logVisible) {
        g.logVisible = FALSE;
        layout_ui();
        fit_window_for_log(FALSE);
    } else {
        g.logVisible = TRUE;
        layout_ui();
        fit_window_for_log(TRUE);
    }
    refresh_status();
    if (g.logVisible && g.autoScroll)
        log_scroll_end();
}

static BOOL validate_edits(void)
{
    ui_cfg_t c;
    WCHAR err[256];
    HWND focus = NULL;

    if (!read_edits(&c, err, 256, &focus)) {
        set_hint(err, CLR_RED);
        if (focus) {
            SetFocus(focus);
            SendMessageW(focus, EM_SETSEL, 0, -1);
        }
        return FALSE;
    }
    return TRUE;
}

static void on_start(void)
{
    if (g.hProcess)
        return;

    if (!file_exists(g.cfgPath) || g.dirty || g.cfgMissing) {
        int r = MessageBoxW(g.hwnd,
                            L"cfg.json 尚未包含可用的当前配置，是否先保存再启动？",
                            APP_NAME, MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDCANCEL)
            return;
        if (r == IDYES) {
            if (!save_cfg_file())
                return;
        } else {
            if (g.cfgMissing || !file_exists(g.cfgPath)) {
                MessageBoxW(g.hwnd,
                            L"没有可用的 cfg.json，无法启动内核。请先保存配置。",
                            APP_NAME, MB_OK | MB_ICONWARNING);
                return;
            }
            read_cfg_file();
            refresh_status();
        }
    }
    if (!validate_edits())
        return;
    start_kernel();
}

static void on_save(void)
{
    BOOL wasRunning = g.hProcess != NULL;

    if (!save_cfg_file())
        return;

    if (wasRunning) {
        int r = MessageBoxW(g.hwnd,
                            L"配置已保存。是否重启内核让新配置生效？",
                            APP_NAME, MB_YESNO | MB_ICONQUESTION);
        if (r == IDYES) {
            stop_kernel(TRUE);
            start_kernel();
        } else {
            set_hint(L"配置已保存，重启内核后生效", CLR_AMBER);
        }
    }
}

/* Restart uses the configuration that is on disk, exactly like a manual
 * start; unsaved editor content is handled explicitly so the kernel never runs
 * a half-typed value. If the kernel is not running, Restart starts it. */
static void on_restart(void)
{
    if (g.dirty) {
        int r = MessageBoxW(g.hwnd,
                            L"有未保存的配置修改。\n\n"
                            L"是：保存后重启内核\n"
                            L"否：丢弃修改，用 cfg.json 中的配置重启\n"
                            L"取消：不重启",
                            APP_NAME, MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDCANCEL)
            return;
        if (r == IDYES) {
            if (!save_cfg_file())
                return;
        } else {
            if (g.cfgMissing || !file_exists(g.cfgPath)) {
                MessageBoxW(g.hwnd,
                            L"没有可用的 cfg.json，无法重启内核。请先保存配置。",
                            APP_NAME, MB_OK | MB_ICONWARNING);
                return;
            }
            read_cfg_file();
            refresh_status();
        }
    } else if (g.cfgMissing || !file_exists(g.cfgPath)) {
        int r = MessageBoxW(g.hwnd,
                            L"没有可用的 cfg.json。是否保存当前配置后继续？",
                            APP_NAME, MB_YESNO | MB_ICONQUESTION);
        if (r != IDYES)
            return;
        if (!save_cfg_file())
            return;
    }
    if (!validate_edits())
        return;
    if (g.hProcess)
        stop_kernel(TRUE);
    start_kernel();
}

static void on_command(WORD id, WORD code)
{
    switch (id) {
    case IDC_BTN_START:
        on_start();
        break;
    case IDC_BTN_STOP:
        stop_kernel(TRUE);
        break;
    case IDC_BTN_LOG_TOGGLE:
        toggle_log();
        break;
    case IDC_BTN_SAVE:
        on_save();
        break;
    case IDC_BTN_RESTART:
        on_restart();
        break;
    case IDC_CHK_SHOWKEY: {
        BOOL show = SendMessageW(g.chkShowKey, BM_GETCHECK, 0, 0) == BST_CHECKED;
        SendMessageW(g.edAuthKey, EM_SETPASSWORDCHAR, show ? 0 : 0x25CF, 0);
        InvalidateRect(g.edAuthKey, NULL, TRUE);
        break;
    }
    case IDC_CHK_AUTOSCROLL:
        g.autoScroll = SendMessageW(g.chkAutoScroll, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (g.autoScroll)
            log_scroll_end();
        break;
    case IDC_BTN_LOG_CLEAR:
        log_clear_all();
        refresh_status();
        break;
    case IDC_BTN_LOG_COPY:
        log_copy();
        break;
    default:
        if (id >= IDC_EDIT_SERVER_ADDR && id <= IDC_EDIT_AUTH && code == EN_CHANGE) {
            if (!g.loading) {
                g.dirty = TRUE;
                if (g.hintColor != CLR_RED)
                    set_hint(L"有未保存的修改 · Ctrl+S 保存", CLR_AMBER);
                refresh_status();
            }
        }
        break;
    }
}

/* ------------------------------------------------------------------ */
/* window procedure                                                   */
/* ------------------------------------------------------------------ */

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
        g.hwnd = hwnd;
        g.inst = ((LPCREATESTRUCTW)lParam)->hInstance;
        g.dpi = 96;
        {
            HMODULE u32 = GetModuleHandleW(L"user32.dll");
            typedef UINT(WINAPI * GetDpiForWindowFn)(HWND);
            GetDpiForWindowFn fn = (GetDpiForWindowFn)(void *)
                GetProcAddress(u32, "GetDpiForWindow");
            if (fn)
                g.dpi = fn(hwnd);
        }
        g.brBg = CreateSolidBrush(CLR_BG);
        g.brCard = CreateSolidBrush(CLR_CARD);
        g.brWhite = CreateSolidBrush(CLR_CARD);
        g.pillText[0] = 0;
        g.hintColor = CLR_MUTED;

        create_fonts();
        create_children();
        read_cfg_file();
        refresh_status();
        layout_ui();

        SetTimer(hwnd, IDT_STATUS, 1000, NULL);
        log_append_w(L"s5 客户端已就绪。点击“启动”运行内核，Ctrl+L 展开或收起日志。",
                     LOGK_MUTED);
        return 0;

    case WM_SIZE:
        layout_ui();
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO *mmi = (MINMAXINFO *)lParam;
        RECT wr, cr;
        int ncH = 0;
        int minClient = 0;

        if (GetWindowRect(hwnd, &wr) && GetClientRect(hwnd, &cr))
            ncH = (wr.bottom - wr.top) - cr.bottom;
        if (g.compactClientH > 0)
            minClient = g.logVisible ? g.minClientExpanded : g.compactClientH;
        if (minClient <= 0)
            minClient = DS(g.logVisible ? UI_MIN_H_LOG : UI_MIN_H_NOLOG);
        mmi->ptMinTrackSize.x = DS(UI_MIN_W);
        mmi->ptMinTrackSize.y = minClient + ncH;
        return 0;
    }

    case WM_SIZING: {
        /* With the log collapsed the window is only as tall as its content;
         * horizontal resizing stays free. When the log is open, the height can
         * be dragged larger and all extra space goes to log lines. */
        if (!g.logVisible && g.compactClientH > 0) {
            RECT *r = (RECT *)lParam;
            RECT wr, cr;
            int ncH = 0;
            int target;

            if (GetWindowRect(hwnd, &wr) && GetClientRect(hwnd, &cr))
                ncH = (wr.bottom - wr.top) - cr.bottom;
            target = g.compactClientH + ncH;
            if (wParam == WMSZ_TOP || wParam == WMSZ_TOPLEFT ||
                wParam == WMSZ_TOPRIGHT)
                r->top = r->bottom - target;
            else
                r->bottom = r->top + target;
        }
        return TRUE;
    }

    case WM_DPICHANGED: {
        RECT *r = (RECT *)lParam;
        g.dpi = HIWORD(wParam);
        create_fonts();
        SendMessageW(g.edServerAddr, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.edServerPort, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.edLocalAddr, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.edLocalPort, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.edAuthKey, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.lblHint, WM_SETFONT, (WPARAM)g.fontSmall, TRUE);
        SendMessageW(g.chkShowKey, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.btnSave, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.btnRestart, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.btnStart, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.btnStop, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.btnLogToggle, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.btnLogClear, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.btnLogCopy, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.chkAutoScroll, WM_SETFONT, (WPARAM)g.font, TRUE);
        SendMessageW(g.logEdit, WM_SETFONT, (WPARAM)g.fontMono, TRUE);
        {
            int i;
            for (i = 0; i < 5; i++)
                SendMessageW(g.lblCfg[i], WM_SETFONT, (WPARAM)g.font, TRUE);
        }
        SetWindowPos(hwnd, NULL, r->left, r->top,
                     r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        layout_ui();
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paint_ui(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wParam;
        int id = GetDlgCtrlID((HWND)lParam);
        COLORREF c = CLR_TEXT;

        SetBkMode(dc, OPAQUE);
        SetBkColor(dc, CLR_CARD);

        if (id == IDC_LBL_HINT) {
            c = g.hintColor;
        }

        SetTextColor(dc, c);
        return (LRESULT)g.brCard;
    }

    case WM_CTLCOLORBTN: {
        HDC dc = (HDC)wParam;
        SetBkMode(dc, TRANSPARENT);
        SetBkColor(dc, CLR_CARD);
        return (LRESULT)g.brCard;
    }

    case WM_TIMER:
        if (wParam == IDT_STATUS) {
            if (g.hProcess)
                update_cpu();
            if (g.hProcess)
                poll_process();
            query_net();
            if (g.state == RS_STARTING) {
                if (g.listenOk) {
                    g.state = RS_RUNNING;
                    {
                        WCHAR line[256];
                        fmtw(line, 256, L"本地监听已就绪：%ls:%d",
                             g.runCfg.local_addr, g.runCfg.local_port);
                        log_append_w(line, LOGK_NORMAL);
                    }
                } else if (GetTickCount64() - g.startTick > 6000) {
                    g.state = RS_RUNNING;
                    log_append_w(L"警告：6 秒内未检测到本地监听，请检查端口占用与配置",
                                 LOGK_ERROR);
                }
            }
            refresh_status();
        }
        return 0;

    case WM_APP_LOG_DATA: {
        char *p = (char *)lParam;
        log_feed(p, (int)wParam);
        free(p);
        return 0;
    }

    case WM_APP_LOG_EOF:
        return 0;

    case WM_COMMAND:
        on_command(LOWORD(wParam), HIWORD(wParam));
        return 0;

    case WM_CLOSE:
        if (g.hProcess) {
            int r = MessageBoxW(hwnd,
                                L"内核仍在运行。停止内核并退出？",
                                APP_NAME, MB_YESNO | MB_ICONQUESTION);
            if (r != IDYES)
                return 0;
            stop_kernel(TRUE);
        }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, IDT_STATUS);
        if (g.hProcess) {
            TerminateProcess(g.hProcess, 0);
            CloseHandle(g.hProcess);
            g.hProcess = NULL;
        }
        save_settings();
        if (g.hJob) {
            CloseHandle(g.hJob);
            g.hJob = NULL;
        }
        if (g.font) DeleteObject(g.font);
        if (g.fontBold) DeleteObject(g.fontBold);
        if (g.fontSmall) DeleteObject(g.fontSmall);
        if (g.fontTitle) DeleteObject(g.fontTitle);
        if (g.fontMono) DeleteObject(g.fontMono);
        if (g.fontPill) DeleteObject(g.fontPill);
        if (g.fontMetric) DeleteObject(g.fontMetric);
        if (g.brBg) DeleteObject(g.brBg);
        if (g.brCard) DeleteObject(g.brCard);
        if (g.brWhite) DeleteObject(g.brWhite);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* ------------------------------------------------------------------ */
/* entry point                                                        */
/* ------------------------------------------------------------------ */

static void init_paths(void)
{
    WCHAR *slash;

    GetModuleFileNameW(NULL, g.exeDir, PATH_W);
    slash = wcsrchr(g.exeDir, L'\\');
    if (slash)
        *slash = 0;
    StringCchPrintfW(g.exePath, PATH_W, L"%ls\\s5.exe", g.exeDir);
    StringCchPrintfW(g.cfgPath, PATH_W, L"%ls\\cfg.json", g.exeDir);
}

static void enable_dpi_awareness(void)
{
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    typedef BOOL(WINAPI * SetDpiCtxFn)(HANDLE);

    if (u32) {
        SetDpiCtxFn fn = (SetDpiCtxFn)(void *)GetProcAddress(u32, "SetProcessDpiAwarenessContext");
        if (fn && fn((HANDLE)-4))
            return;
    }
    SetProcessDPIAware();
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    WNDCLASSEXW wc;
    MSG msg;
    HACCEL accel;
    HANDLE mutex;
    INITCOMMONCONTROLSEX icc;
    WSADATA wsa;
    int x = 0, y = 0, w, h;
    RECT work;

    (void)prev;
    (void)cmdline;

    enable_dpi_awareness();
    g.inst = inst;
    g.dpi = 96;
    {
        HDC dc = GetDC(NULL);
        if (dc) {
            g.dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
            ReleaseDC(NULL, dc);
        }
    }
    if (g.dpi < 72 || g.dpi > 480)
        g.dpi = 96;

    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    WSAStartup(MAKEWORD(2, 2), &wsa);

    init_paths();
    load_settings();
    g.cpuCount = (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (g.cpuCount < 1)
        g.cpuCount = 1;

    mutex = CreateMutexW(NULL, TRUE, APP_MUTEX);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(APP_CLASS, NULL);
        if (other) {
            ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        CloseHandle(mutex);
        WSACleanup();
        CoUninitialize();
        return 0;
    }

    g.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                                0, 0, LR_DEFAULTSIZE);
    if (!g.hIcon)
        g.hIcon = LoadIconW(NULL, IDI_APPLICATION);

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hIcon = g.hIcon;
    wc.hIconSm = g.hIcon;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = APP_CLASS;
    if (!RegisterClassExW(&wc)) {
        WSACleanup();
        CoUninitialize();
        if (mutex)
            CloseHandle(mutex);
        return 1;
    }

    w = DS(UI_DEF_W);
    h = DS(UI_DEF_H);
    if (g.hasSavedRect) {
        x = g.savedRect.left;
        y = g.savedRect.top;
        w = g.savedRect.right - g.savedRect.left;
        h = g.savedRect.bottom - g.savedRect.top;
        SetRect(&work, x, y, x + w, y + h);
        if (!MonitorFromRect(&work, MONITOR_DEFAULTTONULL)) {
            g.hasSavedRect = FALSE;
        }
    }
    if (!g.hasSavedRect) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        x = work.left + ((work.right - work.left) - w) / 2;
        y = work.top + ((work.bottom - work.top) - h) / 2;
    }

    g.hwnd = CreateWindowExW(0, APP_CLASS, APP_NAME,
                             WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             x, y, w, h, NULL, NULL, inst, NULL);
    if (!g.hwnd) {
        WSACleanup();
        CoUninitialize();
        if (mutex)
            CloseHandle(mutex);
        return 1;
    }

    /* WM_CREATE has laid the controls out. Every session starts with the log
     * collapsed; fit_window_for_log() derives the compact frame height (outer
     * size included) from the content. */
    layout_ui();
    fit_window_for_log(FALSE);

    if (!g.hasSavedRect) {
        RECT cur;

        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        GetWindowRect(g.hwnd, &cur);
        x = work.left + ((work.right - work.left) - (cur.right - cur.left)) / 2;
        y = work.top + ((work.bottom - work.top) - (cur.bottom - cur.top)) / 2;
        SetWindowPos(g.hwnd, NULL, x, y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    ShowWindow(g.hwnd, show == SW_SHOWMINIMIZED ? SW_SHOWMINIMIZED : SW_SHOW);
    UpdateWindow(g.hwnd);

    {
        ACCEL acc[2];
        acc[0].fVirt = FVIRTKEY | FCONTROL;
        acc[0].key = 'L';
        acc[0].cmd = IDC_BTN_LOG_TOGGLE;
        acc[1].fVirt = FVIRTKEY | FCONTROL;
        acc[1].key = 'S';
        acc[1].cmd = IDC_BTN_SAVE;
        accel = CreateAcceleratorTableW(acc, 2);
    }

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (accel && TranslateAcceleratorW(g.hwnd, accel, &msg))
            continue;
        if (IsDialogMessageW(g.hwnd, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (accel)
        DestroyAcceleratorTable(accel);
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    WSACleanup();
    CoUninitialize();
    return 0;
}
