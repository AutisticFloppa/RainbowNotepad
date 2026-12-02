#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <richedit.h>
#include <richole.h>
#include <tom.h>
#include <shellapi.h>
#include <wchar.h>
#include <stdlib.h>
#include <string.h>

#define APP_NAME   L"Notepad"
#define RAINBOW_N  30
#define TOM_SUSPEND (-9999995)
#define TOM_RESUME  (-9999994)
#define TIMER_ID    1
#define BAR_H       30

enum {
    IDM_NEW = 100, IDM_OPEN, IDM_SAVE, IDM_SAVEAS, IDM_EXIT,
    IDM_UNDO, IDM_REDO, IDM_CUT, IDM_COPY, IDM_PASTE, IDM_DELETE,
    IDM_FIND, IDM_FINDNEXT, IDM_REPLACE, IDM_SELALL, IDM_DATETIME,
    IDM_WRAP, IDM_FONT, IDM_RAINBOW, IDM_REMEMBER, IDM_ABOUT,
    IDC_EDIT = 200, IDC_STATUS, IDC_REMEMBER, IDC_RAINBOW
};

static const GUID MY_IID_ITextDocument =
    { 0x8CC497C0, 0xA1DF, 0x11CE, { 0x80, 0x98, 0x00, 0xAA, 0x00, 0x47, 0xBE, 0x5D } };

static HINSTANCE g_inst;
static HWND g_wnd, g_edit, g_status, g_remember, g_rainbow_btn;
static HFONT g_font;
static HMENU g_menu;
static ITextDocument *g_doc;
static wchar_t g_path[MAX_PATH];
static BOOL g_rainbow, g_persist, g_wrap = TRUE, g_painting;
static LONG g_last_first = -1;

static HWND g_find_dlg;
static FINDREPLACEW g_fr;
static wchar_t g_find_buf[256], g_repl_buf[256];
static UINT g_find_msg;

static void hsv_to_rgb(double h, double s, double v, int *r, int *g, int *b)
{
    double rr, gg, bb;
    int i = (int)(h * 6.0);
    double f = h * 6.0 - i, p = v * (1 - s), q = v * (1 - f * s), t = v * (1 - (1 - f) * s);
    switch (i % 6) {
    case 0: rr = v; gg = t; bb = p; break;
    case 1: rr = q; gg = v; bb = p; break;
    case 2: rr = p; gg = v; bb = t; break;
    case 3: rr = p; gg = q; bb = v; break;
    case 4: rr = t; gg = p; bb = v; break;
    default: rr = v; gg = p; bb = q; break;
    }
    *r = (int)(rr * 255); *g = (int)(gg * 255); *b = (int)(bb * 255);
}

static COLORREF rainbow_color(int i)
{
    int r, g, b;
    hsv_to_rgb((double)(i % RAINBOW_N) / RAINBOW_N, 0.85, 0.85, &r, &g, &b);
    return RGB(r, g, b);
}

static void settings_path(wchar_t *out, size_t n)
{
    wchar_t dir[MAX_PATH];
    DWORD len = GetEnvironmentVariableW(L"APPDATA", dir, MAX_PATH);
    if (!len || len >= MAX_PATH)
        wcscpy(dir, L".");
    wcsncat(dir, L"\\Notepad", MAX_PATH - wcslen(dir) - 1);
    CreateDirectoryW(dir, NULL);
    _snwprintf(out, n, L"%ls\\settings.ini", dir);
    out[n - 1] = 0;
}

static void save_settings(void)
{
    wchar_t p[MAX_PATH];
    settings_path(p, MAX_PATH);
    WritePrivateProfileStringW(L"rainbow", L"remember", g_persist ? L"1" : L"0", p);
    WritePrivateProfileStringW(L"rainbow", L"enabled", (g_persist && g_rainbow) ? L"1" : L"0", p);
}

static void load_settings(void)
{
    wchar_t p[MAX_PATH];
    settings_path(p, MAX_PATH);
    g_persist = GetPrivateProfileIntW(L"rainbow", L"remember", 0, p) != 0;
    g_rainbow = g_persist && GetPrivateProfileIntW(L"rainbow", L"enabled", 0, p) != 0;
}

static void update_title(void)
{
    wchar_t title[MAX_PATH + 32];
    const wchar_t *name = g_path[0] ? wcsrchr(g_path, L'\\') : NULL;
    name = name ? name + 1 : (g_path[0] ? g_path : L"Untitled");
    _snwprintf(title, MAX_PATH + 32, L"%ls%ls - %ls",
               SendMessageW(g_edit, EM_GETMODIFY, 0, 0) ? L"*" : L"", name, APP_NAME);
    SetWindowTextW(g_wnd, title);
}

static void update_status(void)
{
    DWORD start = 0;
    wchar_t s[128];
    SendMessageW(g_edit, EM_GETSEL, (WPARAM)&start, 0);
    LRESULT line = SendMessageW(g_edit, EM_LINEFROMCHAR, start, 0);
    LRESULT col = start - SendMessageW(g_edit, EM_LINEINDEX, line, 0);
    GETTEXTLENGTHEX gl = { GTL_NUMCHARS, 1200 };
    LRESULT chars = SendMessageW(g_edit, EM_GETTEXTLENGTHEX, (WPARAM)&gl, 0);
    _snwprintf(s, 128, L"  Ln %ld, Col %ld    |    %ld characters",
               (long)line + 1, (long)col + 1, (long)chars);
    SetWindowTextW(g_status, s);
}

static void rainbow_paint(void)
{
    if (g_painting)
        return;
    g_painting = TRUE;

    CHARRANGE sel;
    SendMessageW(g_edit, EM_EXGETSEL, 0, (LPARAM)&sel);
    BOOL modified = (BOOL)SendMessageW(g_edit, EM_GETMODIFY, 0, 0);
    LONG undo_res;
    if (g_doc)
        g_doc->lpVtbl->Undo(g_doc, TOM_SUSPEND, &undo_res);
    SendMessageW(g_edit, WM_SETREDRAW, FALSE, 0);

    CHARFORMAT2W cf;
    memset(&cf, 0, sizeof cf);
    cf.cbSize = sizeof cf;
    cf.dwMask = CFM_COLOR;

    if (!g_rainbow) {
        CHARRANGE all = { 0, -1 };
        SendMessageW(g_edit, EM_EXSETSEL, 0, (LPARAM)&all);
        cf.dwEffects = CFE_AUTOCOLOR;
        SendMessageW(g_edit, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    } else {
        RECT rc;
        GetClientRect(g_edit, &rc);
        POINTL pt = { 0, rc.bottom };
        LRESULT idx = SendMessageW(g_edit, EM_CHARFROMPOS, 0, (LPARAM)&pt);
        LONG first = (LONG)SendMessageW(g_edit, EM_GETFIRSTVISIBLELINE, 0, 0);
        LONG last = (LONG)SendMessageW(g_edit, EM_EXLINEFROMCHAR, 0, idx) + 1;
        LONG total = (LONG)SendMessageW(g_edit, EM_GETLINECOUNT, 0, 0);
        if (last >= total)
            last = total - 1;

        for (LONG line = first; line <= last; line++) {
            LONG start = (LONG)SendMessageW(g_edit, EM_LINEINDEX, line, 0);
            LONG len = (LONG)SendMessageW(g_edit, EM_LINELENGTH, start, 0);
            if (start < 0 || len <= 0)
                continue;
            wchar_t *buf = malloc((len + 2) * sizeof(wchar_t));
            if (!buf)
                continue;
            *(WORD *)buf = (WORD)(len > 65000 ? 65000 : len);
            LONG got = (LONG)SendMessageW(g_edit, EM_GETLINE, line, (LPARAM)buf);
            for (LONG c = 0; c < got; c++) {
                if (buf[c] == L' ' || buf[c] == L'\t' || buf[c] == L'\r' || buf[c] == L'\n')
                    continue;
                CHARRANGE r = { start + c, start + c + 1 };
                SendMessageW(g_edit, EM_EXSETSEL, 0, (LPARAM)&r);
                cf.dwEffects = 0;
                cf.crTextColor = rainbow_color((int)(line * 2 + c));
                SendMessageW(g_edit, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
            }
            free(buf);
        }
    }

    SendMessageW(g_edit, EM_EXSETSEL, 0, (LPARAM)&sel);
    SendMessageW(g_edit, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_edit, NULL, TRUE);
    if (g_doc)
        g_doc->lpVtbl->Undo(g_doc, TOM_RESUME, &undo_res);
    SendMessageW(g_edit, EM_SETMODIFY, modified, 0);
    g_last_first = (LONG)SendMessageW(g_edit, EM_GETFIRSTVISIBLELINE, 0, 0);
    g_painting = FALSE;
}

static void sync_rainbow_ui(void)
{
    CheckMenuItem(g_menu, IDM_RAINBOW, MF_BYCOMMAND | (g_rainbow ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(g_menu, IDM_REMEMBER, MF_BYCOMMAND | (g_persist ? MF_CHECKED : MF_UNCHECKED));
    SendMessageW(g_remember, BM_SETCHECK, g_persist ? BST_CHECKED : BST_UNCHECKED, 0);
    InvalidateRect(g_rainbow_btn, NULL, TRUE);
}

static void set_rainbow(BOOL on)
{
    g_rainbow = on;
    sync_rainbow_ui();
    rainbow_paint();
    update_title();
    if (g_persist)
        save_settings();
}

static void set_persist(BOOL on)
{
    g_persist = on;
    sync_rainbow_ui();
    save_settings();
}

static void draw_rainbow_button(DRAWITEMSTRUCT *d)
{
    UINT state = DFCS_BUTTONPUSH | (g_rainbow ? DFCS_PUSHED : 0);
    DrawFrameControl(d->hDC, &d->rcItem, DFC_BUTTON, state);

    const wchar_t *word = L"Rainbow";
    int n = (int)wcslen(word), total = 0, widths[16];
    HGDIOBJ old = SelectObject(d->hDC, GetStockObject(DEFAULT_GUI_FONT));
    for (int i = 0; i < n; i++) {
        SIZE sz;
        GetTextExtentPoint32W(d->hDC, word + i, 1, &sz);
        widths[i] = sz.cx;
        total += sz.cx;
    }
    SIZE ext;
    GetTextExtentPoint32W(d->hDC, L"A", 1, &ext);
    int x = d->rcItem.left + (d->rcItem.right - d->rcItem.left - total) / 2;
    int y = d->rcItem.top + (d->rcItem.bottom - d->rcItem.top - ext.cy) / 2;
    if (g_rainbow) { x++; y++; }
    SetBkMode(d->hDC, TRANSPARENT);
    for (int i = 0; i < n; i++) {
        SetTextColor(d->hDC, rainbow_color(i * RAINBOW_N / n));
        TextOutW(d->hDC, x, y, word + i, 1);
        x += widths[i];
    }
    SelectObject(d->hDC, old);
}

static void apply_font(HFONT f)
{
    if (g_font)
        DeleteObject(g_font);
    g_font = f;
    SendMessageW(g_edit, WM_SETFONT, (WPARAM)g_font, TRUE);
    rainbow_paint();
}

static void choose_font(void)
{
    LOGFONTW lf;
    GetObjectW(g_font, sizeof lf, &lf);
    CHOOSEFONTW cf;
    memset(&cf, 0, sizeof cf);
    cf.lStructSize = sizeof cf;
    cf.hwndOwner = g_wnd;
    cf.lpLogFont = &lf;
    cf.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT;
    if (ChooseFontW(&cf))
        apply_font(CreateFontIndirectW(&lf));
}

static void set_text(const wchar_t *text)
{
    SETTEXTEX st = { ST_DEFAULT, 1200 };
    g_painting = TRUE;
    SendMessageW(g_edit, EM_SETTEXTEX, (WPARAM)&st, (LPARAM)text);
    SendMessageW(g_edit, EM_EMPTYUNDOBUFFER, 0, 0);
    SendMessageW(g_edit, EM_SETMODIFY, FALSE, 0);
    g_painting = FALSE;
    rainbow_paint();
    update_title();
    update_status();
}

static BOOL read_file(const wchar_t *path)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) {
            set_text(L"");
            wcsncpy(g_path, path, MAX_PATH - 1);
            update_title();
            return TRUE;
        }
        MessageBoxW(g_wnd, L"Could not open the file.", APP_NAME, MB_ICONERROR);
        return FALSE;
    }
    DWORD size = GetFileSize(h, NULL), got = 0;
    char *raw = malloc(size + 1);
    if (!raw || !ReadFile(h, raw, size, &got, NULL)) {
        CloseHandle(h);
        free(raw);
        MessageBoxW(g_wnd, L"Could not read the file.", APP_NAME, MB_ICONERROR);
        return FALSE;
    }
    CloseHandle(h);

    char *p = raw;
    int len = (int)got;
    if (len >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) {
        p += 3;
        len -= 3;
    }
    UINT cp = CP_UTF8;
    int wlen = len ? MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, p, len, NULL, 0) : 0;
    if (len && wlen == 0) {
        cp = CP_ACP;
        wlen = MultiByteToWideChar(cp, 0, p, len, NULL, 0);
    }
    wchar_t *w = malloc((wlen + 1) * sizeof(wchar_t));
    if (!w) {
        free(raw);
        return FALSE;
    }
    if (wlen)
        MultiByteToWideChar(cp, 0, p, len, w, wlen);
    w[wlen] = 0;
    free(raw);

    set_text(w);
    free(w);
    wcsncpy(g_path, path, MAX_PATH - 1);
    update_title();
    return TRUE;
}

static BOOL write_file(const wchar_t *path)
{
    GETTEXTLENGTHEX gl = { GTL_USECRLF | GTL_NUMCHARS, 1200 };
    LONG n = (LONG)SendMessageW(g_edit, EM_GETTEXTLENGTHEX, (WPARAM)&gl, 0);
    wchar_t *w = malloc((n + 2) * sizeof(wchar_t));
    if (!w)
        return FALSE;
    GETTEXTEX gt = { (DWORD)((n + 1) * sizeof(wchar_t)), GT_USECRLF, 1200, NULL, NULL };
    SendMessageW(g_edit, EM_GETTEXTEX, (WPARAM)&gt, (LPARAM)w);
    int blen = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *out = malloc(blen);
    if (!out) {
        free(w);
        return FALSE;
    }
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, blen, NULL, NULL);
    free(w);

    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written = 0;
    BOOL ok = h != INVALID_HANDLE_VALUE && WriteFile(h, out, blen - 1, &written, NULL);
    if (h != INVALID_HANDLE_VALUE)
        CloseHandle(h);
    free(out);
    if (!ok) {
        MessageBoxW(g_wnd, L"Could not save the file.", APP_NAME, MB_ICONERROR);
        return FALSE;
    }
    wcsncpy(g_path, path, MAX_PATH - 1);
    SendMessageW(g_edit, EM_SETMODIFY, FALSE, 0);
    update_title();
    return TRUE;
}

static BOOL save_as(void)
{
    wchar_t buf[MAX_PATH];
    wcscpy(buf, g_path[0] ? g_path : L"Untitled.txt");
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = g_wnd;
    ofn.lpstrFilter = L"Text Files (*.txt)\0*.txt\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"txt";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    return GetSaveFileNameW(&ofn) && write_file(buf);
}

static BOOL do_save(void)
{
    return g_path[0] ? write_file(g_path) : save_as();
}

static BOOL confirm_discard(void)
{
    if (!SendMessageW(g_edit, EM_GETMODIFY, 0, 0))
        return TRUE;
    int r = MessageBoxW(g_wnd, L"Do you want to save your changes?", APP_NAME,
                        MB_YESNOCANCEL | MB_ICONQUESTION);
    if (r == IDYES)
        return do_save();
    return r == IDNO;
}

static void open_dialog(void)
{
    if (!confirm_discard())
        return;
    wchar_t buf[MAX_PATH] = L"";
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = g_wnd;
    ofn.lpstrFilter = L"Text Files (*.txt)\0*.txt\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn))
        read_file(buf);
}

static void set_status_text(const wchar_t *s)
{
    SetWindowTextW(g_status, s);
}

static BOOL find_next(DWORD flags)
{
    if (!g_find_buf[0])
        return FALSE;
    CHARRANGE sel;
    SendMessageW(g_edit, EM_EXGETSEL, 0, (LPARAM)&sel);
    BOOL down = (flags & FR_DOWN) != 0;

    FINDTEXTEXW ft;
    ft.lpstrText = g_find_buf;
    ft.chrg.cpMin = down ? sel.cpMax : sel.cpMin;
    ft.chrg.cpMax = down ? -1 : 0;
    LRESULT r = SendMessageW(g_edit, EM_FINDTEXTEXW, flags & (FR_DOWN | FR_MATCHCASE | FR_WHOLEWORD), (LPARAM)&ft);
    if (r < 0) {
        ft.chrg.cpMin = down ? 0 : -1;
        ft.chrg.cpMax = down ? -1 : 0;
        r = SendMessageW(g_edit, EM_FINDTEXTEXW, flags & (FR_DOWN | FR_MATCHCASE | FR_WHOLEWORD), (LPARAM)&ft);
    }
    if (r < 0) {
        wchar_t msg[320];
        _snwprintf(msg, 320, L"  Cannot find \"%ls\"", g_find_buf);
        set_status_text(msg);
        return FALSE;
    }
    SendMessageW(g_edit, EM_EXSETSEL, 0, (LPARAM)&ft.chrgText);
    SendMessageW(g_edit, EM_SCROLLCARET, 0, 0);
    return TRUE;
}

static void replace_all(DWORD flags)
{
    if (!g_find_buf[0])
        return;
    int count = 0;
    LONG pos = 0, rlen = (LONG)wcslen(g_repl_buf);
    for (;;) {
        FINDTEXTEXW ft;
        ft.lpstrText = g_find_buf;
        ft.chrg.cpMin = pos;
        ft.chrg.cpMax = -1;
        if (SendMessageW(g_edit, EM_FINDTEXTEXW, FR_DOWN | (flags & (FR_MATCHCASE | FR_WHOLEWORD)), (LPARAM)&ft) < 0)
            break;
        SendMessageW(g_edit, EM_EXSETSEL, 0, (LPARAM)&ft.chrgText);
        SendMessageW(g_edit, EM_REPLACESEL, TRUE, (LPARAM)g_repl_buf);
        pos = ft.chrgText.cpMin + rlen;
        count++;
    }
    wchar_t msg[64];
    _snwprintf(msg, 64, L"  Replaced %d occurrence%ls", count, count == 1 ? L"" : L"s");
    set_status_text(msg);
}

static void replace_one(DWORD flags)
{
    CHARRANGE sel;
    SendMessageW(g_edit, EM_EXGETSEL, 0, (LPARAM)&sel);
    if (sel.cpMax > sel.cpMin) {
        wchar_t sel_text[256] = L"";
        if (sel.cpMax - sel.cpMin < 256) {
            SendMessageW(g_edit, EM_GETSELTEXT, 0, (LPARAM)sel_text);
            int same = (flags & FR_MATCHCASE) ? wcscmp(sel_text, g_find_buf) == 0
                                              : _wcsicmp(sel_text, g_find_buf) == 0;
            if (same)
                SendMessageW(g_edit, EM_REPLACESEL, TRUE, (LPARAM)g_repl_buf);
        }
    }
    find_next(flags | FR_DOWN);
}

static void show_find(BOOL replace)
{
    if (g_find_dlg) {
        SetFocus(g_find_dlg);
        return;
    }
    CHARRANGE sel;
    SendMessageW(g_edit, EM_EXGETSEL, 0, (LPARAM)&sel);
    if (sel.cpMax > sel.cpMin && sel.cpMax - sel.cpMin < 255)
        SendMessageW(g_edit, EM_GETSELTEXT, 0, (LPARAM)g_find_buf);

    memset(&g_fr, 0, sizeof g_fr);
    g_fr.lStructSize = sizeof g_fr;
    g_fr.hwndOwner = g_wnd;
    g_fr.lpstrFindWhat = g_find_buf;
    g_fr.wFindWhatLen = 256;
    g_fr.lpstrReplaceWith = g_repl_buf;
    g_fr.wReplaceWithLen = 256;
    g_fr.Flags = FR_DOWN;
    g_find_dlg = replace ? ReplaceTextW(&g_fr) : FindTextW(&g_fr);
}

static void insert_datetime(void)
{
    SYSTEMTIME st;
    wchar_t s[64];
    GetLocalTime(&st);
    _snwprintf(s, 64, L"%02d:%02d %02d/%02d/%04d", st.wHour, st.wMinute, st.wDay, st.wMonth, st.wYear);
    SendMessageW(g_edit, EM_REPLACESEL, TRUE, (LPARAM)s);
}

static void set_wrap(BOOL on)
{
    g_wrap = on;
    CheckMenuItem(g_menu, IDM_WRAP, MF_BYCOMMAND | (on ? MF_CHECKED : MF_UNCHECKED));
    SendMessageW(g_edit, EM_SETTARGETDEVICE, 0, on ? 0 : 1);
    rainbow_paint();
}

static void layout(void)
{
    RECT rc;
    GetClientRect(g_wnd, &rc);
    int w = rc.right, h = rc.bottom;
    MoveWindow(g_edit, 0, 0, w, h - BAR_H, TRUE);
    MoveWindow(g_rainbow_btn, w - 90, h - BAR_H + 3, 84, BAR_H - 6, TRUE);
    MoveWindow(g_remember, w - 180, h - BAR_H + 3, 84, BAR_H - 6, TRUE);
    MoveWindow(g_status, 0, h - BAR_H + 6, w - 190 > 0 ? w - 190 : 0, BAR_H - 6, TRUE);
}

static HMENU build_menu(void)
{
    HMENU bar = CreateMenu();

    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, IDM_NEW, L"&New\tCtrl+N");
    AppendMenuW(file, MF_STRING, IDM_OPEN, L"&Open...\tCtrl+O");
    AppendMenuW(file, MF_STRING, IDM_SAVE, L"&Save\tCtrl+S");
    AppendMenuW(file, MF_STRING, IDM_SAVEAS, L"Save &As...\tCtrl+Shift+S");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, IDM_EXIT, L"E&xit");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)file, L"&File");

    HMENU edit = CreatePopupMenu();
    AppendMenuW(edit, MF_STRING, IDM_UNDO, L"&Undo\tCtrl+Z");
    AppendMenuW(edit, MF_STRING, IDM_REDO, L"&Redo\tCtrl+Y");
    AppendMenuW(edit, MF_SEPARATOR, 0, NULL);
    AppendMenuW(edit, MF_STRING, IDM_CUT, L"Cu&t\tCtrl+X");
    AppendMenuW(edit, MF_STRING, IDM_COPY, L"&Copy\tCtrl+C");
    AppendMenuW(edit, MF_STRING, IDM_PASTE, L"&Paste\tCtrl+V");
    AppendMenuW(edit, MF_STRING, IDM_DELETE, L"De&lete\tDel");
    AppendMenuW(edit, MF_SEPARATOR, 0, NULL);
    AppendMenuW(edit, MF_STRING, IDM_FIND, L"&Find...\tCtrl+F");
    AppendMenuW(edit, MF_STRING, IDM_FINDNEXT, L"Find &Next\tF3");
    AppendMenuW(edit, MF_STRING, IDM_REPLACE, L"&Replace...\tCtrl+H");
    AppendMenuW(edit, MF_SEPARATOR, 0, NULL);
    AppendMenuW(edit, MF_STRING, IDM_SELALL, L"Select &All\tCtrl+A");
    AppendMenuW(edit, MF_STRING, IDM_DATETIME, L"Time/&Date\tF5");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)edit, L"&Edit");

    HMENU fmt = CreatePopupMenu();
    AppendMenuW(fmt, MF_STRING | MF_CHECKED, IDM_WRAP, L"&Word Wrap");
    AppendMenuW(fmt, MF_STRING, IDM_FONT, L"&Font...");
    AppendMenuW(fmt, MF_SEPARATOR, 0, NULL);
    AppendMenuW(fmt, MF_STRING, IDM_RAINBOW, L"&Rainbow Text\tCtrl+R");
    AppendMenuW(fmt, MF_STRING, IDM_REMEMBER, L"Re&member Rainbow Setting");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)fmt, L"F&ormat");

    HMENU help = CreatePopupMenu();
    AppendMenuW(help, MF_STRING, IDM_ABOUT, L"&About");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)help, L"&Help");
    return bar;
}

static void on_command(WPARAM wp)
{
    switch (LOWORD(wp)) {
    case IDM_NEW:
        if (confirm_discard()) {
            g_path[0] = 0;
            set_text(L"");
        }
        break;
    case IDM_OPEN: open_dialog(); break;
    case IDM_SAVE: do_save(); break;
    case IDM_SAVEAS: save_as(); break;
    case IDM_EXIT: SendMessageW(g_wnd, WM_CLOSE, 0, 0); break;
    case IDM_UNDO: SendMessageW(g_edit, EM_UNDO, 0, 0); break;
    case IDM_REDO: SendMessageW(g_edit, EM_REDO, 0, 0); break;
    case IDM_CUT: SendMessageW(g_edit, WM_CUT, 0, 0); break;
    case IDM_COPY: SendMessageW(g_edit, WM_COPY, 0, 0); break;
    case IDM_PASTE: SendMessageW(g_edit, WM_PASTE, 0, 0); break;
    case IDM_DELETE: SendMessageW(g_edit, WM_CLEAR, 0, 0); break;
    case IDM_SELALL: SendMessageW(g_edit, EM_SETSEL, 0, -1); break;
    case IDM_FIND: show_find(FALSE); break;
    case IDM_REPLACE: show_find(TRUE); break;
    case IDM_FINDNEXT:
        if (g_find_buf[0])
            find_next(g_fr.Flags | FR_DOWN);
        else
            show_find(FALSE);
        break;
    case IDM_DATETIME: insert_datetime(); break;
    case IDM_WRAP: set_wrap(!g_wrap); break;
    case IDM_FONT: choose_font(); break;
    case IDM_RAINBOW: set_rainbow(!g_rainbow); break;
    case IDM_REMEMBER: set_persist(!g_persist); break;
    case IDM_ABOUT:
        MessageBoxW(g_wnd, L"Notepad 1.0\nA simple text editor written in C.", APP_NAME, MB_ICONINFORMATION);
        break;
    case IDC_RAINBOW:
        if (HIWORD(wp) == BN_CLICKED)
            set_rainbow(!g_rainbow);
        break;
    case IDC_REMEMBER:
        if (HIWORD(wp) == BN_CLICKED)
            set_persist(SendMessageW(g_remember, BM_GETCHECK, 0, 0) == BST_CHECKED);
        break;
    case IDC_EDIT:
        if (HIWORD(wp) == EN_CHANGE && !g_painting) {
            rainbow_paint();
            update_title();
            update_status();
        }
        break;
    }
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g_find_msg && g_find_msg) {
        FINDREPLACEW *fr = (FINDREPLACEW *)lp;
        if (fr->Flags & FR_DIALOGTERM) {
            g_find_dlg = NULL;
        } else if (fr->Flags & FR_FINDNEXT) {
            find_next(fr->Flags);
        } else if (fr->Flags & FR_REPLACE) {
            replace_one(fr->Flags);
        } else if (fr->Flags & FR_REPLACEALL) {
            replace_all(fr->Flags);
        }
        return 0;
    }

    switch (msg) {
    case WM_CREATE:
        g_wnd = hwnd;
        return 0;
    case WM_SIZE:
        if (g_edit) {
            layout();
            rainbow_paint();
        }
        return 0;
    case WM_SETFOCUS:
        SetFocus(g_edit);
        return 0;
    case WM_COMMAND:
        on_command(wp);
        return 0;
    case WM_NOTIFY:
        if (((NMHDR *)lp)->code == EN_SELCHANGE)
            update_status();
        return 0;
    case WM_DRAWITEM:
        if (wp == IDC_RAINBOW) {
            draw_rainbow_button((DRAWITEMSTRUCT *)lp);
            return TRUE;
        }
        break;
    case WM_TIMER:
        if (wp == TIMER_ID && g_rainbow && !g_painting &&
            SendMessageW(g_edit, EM_GETFIRSTVISIBLELINE, 0, 0) != g_last_first)
            rainbow_paint();
        return 0;
    case WM_DROPFILES: {
        wchar_t path[MAX_PATH];
        if (DragQueryFileW((HDROP)wp, 0, path, MAX_PATH) && confirm_discard())
            read_file(path);
        DragFinish((HDROP)wp);
        return 0;
    }
    case WM_CLOSE:
        if (confirm_discard())
            DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_ID);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    (void)prev; (void)cmd;
    g_inst = inst;

    if (!LoadLibraryW(L"Msftedit.dll")) {
        MessageBoxW(NULL, L"Could not load the Rich Edit control.", APP_NAME, MB_ICONERROR);
        return 1;
    }
    g_find_msg = RegisterWindowMessageW(FINDMSGSTRINGW);

    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wc.lpszClassName = L"NotepadWindow";
    RegisterClassW(&wc);

    g_menu = build_menu();
    g_wnd = CreateWindowExW(WS_EX_ACCEPTFILES, L"NotepadWindow", APP_NAME, WS_OVERLAPPEDWINDOW,
                            CW_USEDEFAULT, CW_USEDEFAULT, 900, 650, NULL, g_menu, inst, NULL);

    g_edit = CreateWindowExW(WS_EX_CLIENTEDGE, MSFTEDIT_CLASS, L"",
                             WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE |
                             ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_NOHIDESEL | ES_WANTRETURN,
                             0, 0, 0, 0, g_wnd, (HMENU)IDC_EDIT, inst, NULL);
    g_status = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                               0, 0, 0, 0, g_wnd, (HMENU)IDC_STATUS, inst, NULL);
    g_remember = CreateWindowExW(0, L"BUTTON", L"Remember", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                 0, 0, 0, 0, g_wnd, (HMENU)IDC_REMEMBER, inst, NULL);
    g_rainbow_btn = CreateWindowExW(0, L"BUTTON", L"Rainbow", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                    0, 0, 0, 0, g_wnd, (HMENU)IDC_RAINBOW, inst, NULL);

    HFONT ui = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    SendMessageW(g_status, WM_SETFONT, (WPARAM)ui, TRUE);
    SendMessageW(g_remember, WM_SETFONT, (WPARAM)ui, TRUE);

    IRichEditOle *ole = NULL;
    if (SendMessageW(g_edit, EM_GETOLEINTERFACE, 0, (LPARAM)&ole) && ole) {
        ole->lpVtbl->QueryInterface(ole, &MY_IID_ITextDocument, (void **)&g_doc);
        ole->lpVtbl->Release(ole);
    }

    SendMessageW(g_edit, EM_SETEVENTMASK, 0, ENM_CHANGE | ENM_SELCHANGE);
    SendMessageW(g_edit, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
    SendMessageW(g_edit, EM_EXLIMITTEXT, 0, 0x7FFFFFF0);
    apply_font(CreateFontW(-16, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY,
                           FIXED_PITCH | FF_MODERN, L"Consolas"));
    SendMessageW(g_edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(6, 6));
    SendMessageW(g_edit, EM_SETTARGETDEVICE, 0, 0);

    load_settings();
    sync_rainbow_ui();

    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc > 1)
        read_file(argv[1]);
    if (argv)
        LocalFree(argv);

    layout();
    update_title();
    update_status();
    SetTimer(g_wnd, TIMER_ID, 120, NULL);

    ACCEL keys[] = {
        { FCONTROL | FVIRTKEY, 'N', IDM_NEW },
        { FCONTROL | FVIRTKEY, 'O', IDM_OPEN },
        { FCONTROL | FVIRTKEY, 'S', IDM_SAVE },
        { FCONTROL | FSHIFT | FVIRTKEY, 'S', IDM_SAVEAS },
        { FCONTROL | FVIRTKEY, 'F', IDM_FIND },
        { FCONTROL | FVIRTKEY, 'H', IDM_REPLACE },
        { FCONTROL | FVIRTKEY, 'R', IDM_RAINBOW },
        { FVIRTKEY, VK_F3, IDM_FINDNEXT },
        { FVIRTKEY, VK_F5, IDM_DATETIME },
    };
    HACCEL accel = CreateAcceleratorTableW(keys, sizeof keys / sizeof keys[0]);

    ShowWindow(g_wnd, show);
    UpdateWindow(g_wnd);
    SetFocus(g_edit);
    rainbow_paint();

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        if (g_find_dlg && IsDialogMessageW(g_find_dlg, &m))
            continue;
        if (TranslateAcceleratorW(g_wnd, accel, &m))
            continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return (int)m.wParam;
}
