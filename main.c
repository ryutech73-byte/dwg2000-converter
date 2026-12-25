#define UNICODE
#define _UNICODE
#include <windows.h>
#include <shellapi.h>
#include <commdlg.h>
#include <process.h>
#include <wchar.h>
#include <stdio.h>
#include <stdlib.h>
#include <zlib.h>

#define ID_DWG 101
#define ID_DXF 102
#define ID_BOTH 103
#define ID_PICK 104
#define ID_INFO 105
#define ID_CLEAR 106
#define ID_OPEN 107
#define ID_LIST 108
#define ST_OK 0
#define ST_FAIL 1
#define ST_SKIP 2
#define CW_ 720
#define CH_ 600
#define BLUE RGB(0x1E, 0x5F, 0xA8)
#define GRAY_BG RGB(0xF4, 0xF6, 0xF9)
#define LINE_C RGB(0xDD, 0xE2, 0xEA)
#define INK RGB(0x11, 0x18, 0x27)
#define SUB RGB(0x64, 0x74, 0x8B)
#define GREEN RGB(0x27, 0xA0, 0x5B)
#define RED RGB(0xD0, 0x45, 0x45)
#define AMBER RGB(0xC9, 0x86, 0x1B)
#define VER L"1.3"
#define WM_LOG (WM_APP + 1)
#define WM_DONE (WM_APP + 2)
#define LEN 1024

static HWND hMain, hDwg, hDxf, hBoth, hPick, hInfo, hClear, hOpen, hList;
static HFONT hFont, hBig, hTitle, hSmall, hBold;
static wchar_t engineDir[LEN], lastDir[LEN];
static wchar_t **files;
static int count, cap, busy, ok, fail, skip, wantDwg, wantDxf;
static int mode = ID_BOTH, emptyPick;

typedef struct {
    int st;
    wchar_t path[LEN];
    wchar_t note[96];
    ULONGLONG size;
} Item;

/* 결과 한 줄을 화면 스레드로 보낸다 */
static void Log(int st, const wchar_t *note, const wchar_t *path)
{
    Item *it = (Item *)calloc(1, sizeof(Item));
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!it) return;
    it->st = st;
    wcsncpy(it->note, note, 95);
    wcsncpy(it->path, path, LEN - 1);
    if (st == ST_OK && GetFileAttributesExW(path, GetFileExInfoStandard, &fa))
        it->size = ((ULONGLONG)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    if (!PostMessageW(hMain, WM_LOG, 0, (LPARAM)it)) free(it);
}

static int IsDwg(const wchar_t *p)
{
    const wchar_t *e = wcsrchr(p, L'.');
    return e && _wcsicmp(e, L".dwg") == 0;
}

static void AddFile(const wchar_t *p)
{
    if (count == cap) {
        int n = cap ? cap * 2 : 64;
        wchar_t **f = (wchar_t **)realloc(files, n * sizeof(*f));
        if (!f) return;
        files = f;
        cap = n;
    }
    files[count++] = _wcsdup(p);
}

/* 폴더를 끌어다 놓으면 안의 DWG를 모두 찾는다. 이미 만든 _2000.dwg 는 제외 */
static void AddFolder(const wchar_t *dir, int depth)
{
    wchar_t path[LEN];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    if (depth > 8) return;
    _snwprintf(path, LEN - 1, L"%ls\\*", dir);
    path[LEN - 1] = 0;
    h = FindFirstFileW(path, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        size_t n = wcslen(fd.cFileName);
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        _snwprintf(path, LEN - 1, L"%ls\\%ls", dir, fd.cFileName);
        path[LEN - 1] = 0;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) AddFolder(path, depth + 1);
        } else if (IsDwg(path) && !(n >= 9 && _wcsicmp(fd.cFileName + n - 9, L"_2000.dwg") == 0)) {
            AddFile(path);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

/* 내장 엔진 파일: ID 200+i 리소스 = [원래 크기 4][CRC32 4][zlib 데이터] */
#include "names.h"

static int SameFile(const wchar_t *path, DWORD size, DWORD crc)
{
    static unsigned char buf[65536];
    DWORD got, total = 0;
    uLong c = crc32(0, NULL, 0);
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    while (ReadFile(h, buf, sizeof(buf), &got, NULL) && got) {
        c = crc32(c, buf, got);
        total += got;
    }
    CloseHandle(h);
    return total == size && (DWORD)c == crc;
}

static int Unpack(int id, const wchar_t *path)
{
    HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
    const unsigned char *p;
    unsigned char *out;
    DWORD size, crc, done = 0;
    uLongf n;
    wchar_t tmp[LEN];
    HANDLE h;
    int good = 0;

    if (!r) return 0;
    p = (const unsigned char *)LockResource(LoadResource(NULL, r));
    memcpy(&size, p, 4);
    memcpy(&crc, p + 4, 4);
    if (SameFile(path, size, crc)) return 1;
    out = (unsigned char *)malloc(size);
    if (!out) return 0;
    n = size;
    if (uncompress(out, &n, p + 8, SizeofResource(NULL, r) - 8) == Z_OK && n == size) {
        _snwprintf(tmp, LEN - 1, L"%ls.%lu.tmp", path, GetCurrentProcessId());
        tmp[LEN - 1] = 0;
        h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            good = WriteFile(h, out, size, &done, NULL) && done == size;
            CloseHandle(h);
            if (good) good = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING);
            if (!good) DeleteFileW(tmp);
        }
    }
    free(out);
    return good || SameFile(path, size, crc);
}

static int PrepareEngine(void)
{
    wchar_t tmp[MAX_PATH + 1], path[LEN];
    int i;
    if (!GetTempPathW(MAX_PATH, tmp)) return 0;
    _snwprintf(path, LEN - 1, L"%lsDWG2000Conv", tmp);
    path[LEN - 1] = 0;
    CreateDirectoryW(path, NULL);
    _snwprintf(engineDir, LEN - 1, L"%lsDWG2000Conv\\%ls\\", tmp, VER);
    engineDir[LEN - 1] = 0;
    CreateDirectoryW(engineDir, NULL);
    for (i = 0; i < ENGINE_COUNT; i++) {
        _snwprintf(path, LEN - 1, L"%ls%ls", engineDir, engineNames[i]);
        path[LEN - 1] = 0;
        if (!Unpack(200 + i, path)) return 0;
    }
    return 1;
}

static void Convert(const wchar_t *tool, const wchar_t *src, const wchar_t *dst)
{
    wchar_t exe[LEN], cmd[LEN * 4];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    WIN32_FILE_ATTRIBUTE_DATA fa;

    if (GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES) {
        skip++;
        Log(ST_SKIP, L"이미 있음", dst);
        return;
    }
    _snwprintf(exe, LEN - 1, L"%ls%ls", engineDir, tool);
    exe[LEN - 1] = 0;
    _snwprintf(cmd, LEN * 4 - 1, L"\"%ls\" --as r2000 -o \"%ls\" \"%ls\"", exe, dst, src);
    cmd[LEN * 4 - 1] = 0;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        fail++;
        Log(ST_FAIL, L"엔진 실행 불가", dst);
        return;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (code == 0 && GetFileAttributesExW(dst, GetFileExInfoStandard, &fa) && (fa.nFileSizeLow || fa.nFileSizeHigh)) {
        ok++;
        Log(ST_OK, L"", dst);
        return;
    }
    DeleteFileW(dst); /* 이번 실행에서 생긴 불완전한 결과만 지움 */
    fail++;
    Log(ST_FAIL, L"변환 안 됨", dst);
}

static unsigned __stdcall Work(void *arg)
{
    int i;
    wchar_t dst[LEN];
    if (!PrepareEngine()) {
        fail += count;
        Log(ST_FAIL, L"백신 차단 여부 확인", L"변환 엔진을 임시 폴더에 풀지 못했습니다");
        PostMessageW(hMain, WM_DONE, 0, 0);
        return 0;
    }
    for (i = 0; i < count; i++) {
        const wchar_t *src = files[i];
        int stem;
        if (!IsDwg(src)) {
            fail++;
            Log(ST_FAIL, L"DWG 파일 아님", src);
            continue;
        }
        stem = (int)(wcsrchr(src, L'.') - src);
        if (wantDwg) {
            _snwprintf(dst, LEN - 1, L"%.*ls_2000.dwg", stem, src);
            dst[LEN - 1] = 0;
            Convert(L"dwgrewrite.exe", src, dst);
        }
        if (wantDxf) {
            _snwprintf(dst, LEN - 1, L"%.*ls_2000.dxf", stem, src);
            dst[LEN - 1] = 0;
            Convert(L"dwg2dxf.exe", src, dst);
        }
    }
    PostMessageW(hMain, WM_DONE, 0, 0);
    return 0;
}

static void Clear(void)
{
    int i;
    for (i = 0; i < count; i++) free(files[i]);
    count = 0;
}

static void Repaint(void)
{
    InvalidateRect(hMain, NULL, FALSE);
    InvalidateRect(hPick, NULL, FALSE);
    InvalidateRect(hClear, NULL, FALSE);
    InvalidateRect(hOpen, NULL, FALSE);
}

static void Start(void)
{
    uintptr_t t;
    if (!count) {
        emptyPick = 1;
        Repaint();
        return;
    }
    emptyPick = 0;
    busy = 1;
    ok = fail = skip = 0;
    wantDwg = mode == ID_DWG || mode == ID_BOTH;
    wantDxf = mode == ID_DXF || mode == ID_BOTH;
    SendMessageW(hList, LB_RESETCONTENT, 0, 0);
    EnableWindow(hPick, FALSE);
    EnableWindow(hClear, FALSE);
    Repaint();
    t = _beginthreadex(NULL, 0, Work, NULL, 0, NULL);
    if (t) {
        CloseHandle((HANDLE)t);
    } else {
        busy = 0;
        EnableWindow(hPick, TRUE);
        EnableWindow(hClear, TRUE);
        Repaint();
    }
}

static void OnDrop(HDROP d)
{
    UINT i, n = DragQueryFileW(d, 0xFFFFFFFF, NULL, 0);
    wchar_t p[LEN];
    if (!busy) {
        Clear();
        for (i = 0; i < n; i++) {
            DWORD at;
            if (!DragQueryFileW(d, i, p, LEN)) continue;
            at = GetFileAttributesW(p);
            if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY)) AddFolder(p, 0);
            else AddFile(p);
        }
        Start();
    }
    DragFinish(d);
}

static void OnPick(void)
{
    static wchar_t buf[32768];
    OPENFILENAMEW of;
    if (busy) return;
    buf[0] = 0;
    ZeroMemory(&of, sizeof(of));
    of.lStructSize = sizeof(of);
    of.hwndOwner = hMain;
    of.lpstrFilter = L"DWG 도면 (*.dwg)\0*.dwg\0";
    of.lpstrFile = buf;
    of.nMaxFile = 32768;
    of.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST;
    if (!GetOpenFileNameW(&of)) return;
    Clear();
    if (buf[wcslen(buf) + 1] == 0) {
        AddFile(buf);
    } else {
        wchar_t *p = buf + wcslen(buf) + 1;
        while (*p) {
            wchar_t full[LEN];
            _snwprintf(full, LEN - 1, L"%ls\\%ls", buf, p);
            full[LEN - 1] = 0;
            AddFile(full);
            p += wcslen(p) + 1;
        }
    }
    Start();
}

static LRESULT CALLBACK InfoProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_SIZE) MoveWindow(GetDlgItem(h, 1), 0, 0, LOWORD(l), HIWORD(l), TRUE);
    return DefWindowProcW(h, m, w, l);
}

static void ShowInfo(void)
{
    static const wchar_t *head =
        L"DWG 2000 변환기 " VER L"\r\n\r\n"
        L"이 프로그램은 GNU GPL v3 로 제공되며 보증이 없습니다.\r\n\r\n"
        L"[변환 엔진] GNU LibreDWG 0.15 win32 (GPLv3)\r\n"
        L"https://github.com/LibreDWG/libredwg/releases/tag/0.15\r\n\r\n"
        L"[libwinpthread-1.dll] Git for Windows 2.46.2 32비트 공식 배포 (MinGit)\r\n"
        L"https://github.com/git-for-windows/git/releases/tag/v2.46.2.windows.1\r\n\r\n"
        L"[함께 든 라이브러리] libiconv, PCRE2, libgcc, zlib (각자의 라이선스 적용)\r\n\r\n"
        L"[LibreDWG 0.15 소스] https://github.com/LibreDWG/libredwg/tree/0.15\r\n\r\n"
        L"[변환기 소스] https://github.com/ryutech73-byte/dwg2000-converter\r\n"
        L"외부에 전달할 때는 GPLv3 에 따라 위 소스 주소를 함께 알려 주세요.\r\n\r\n"
        L"================ GPL v3 원문 ================\r\n\r\n";
    HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(300), (LPCWSTR)RT_RCDATA);
    int bytes = r ? (int)SizeofResource(NULL, r) : 0, pre = (int)wcslen(head), n = 0;
    wchar_t *s = (wchar_t *)malloc((pre + bytes + 1) * sizeof(wchar_t));
    HWND win, edit;
    if (!s) return;
    wcscpy(s, head);
    if (bytes) n = MultiByteToWideChar(CP_UTF8, 0, (const char *)LockResource(LoadResource(NULL, r)), bytes, s + pre, bytes);
    s[pre + n] = 0;
    win = CreateWindowExW(0, L"DwgInfo", L"정보 / 라이선스", WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, 640, 520, hMain, NULL, GetModuleHandleW(NULL), NULL);
    edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY, 0, 0, 624, 482, win, (HMENU)1, GetModuleHandleW(NULL), NULL);
    SendMessageW(edit, WM_SETFONT, (WPARAM)hFont, TRUE);
    {
        RECT rc;
        GetClientRect(win, &rc);
        MoveWindow(edit, 0, 0, rc.right, rc.bottom, TRUE);
    }
    SetWindowTextW(edit, s);
    free(s);
}

static HWND Make(const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, hMain, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)hFont, TRUE);
    return c;
}

static void Fill(HDC dc, int l, int t, int r, int b, COLORREF c)
{
    RECT rc = {l, t, r, b};
    HBRUSH br = CreateSolidBrush(c);
    FillRect(dc, &rc, br);
    DeleteObject(br);
}

static void Box(HDC dc, int l, int t, int r, int b, int round, COLORREF fill, COLORREF line, int style)
{
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(style, 1, line);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    RoundRect(dc, l, t, r, b, round, round);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);
}

static void Text(HDC dc, const wchar_t *s, int l, int t, int r, int b, HFONT f, COLORREF c, UINT flags)
{
    RECT rc = {l, t, r, b};
    HGDIOBJ of = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    DrawTextW(dc, s, -1, &rc, flags | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, of);
}

static void Lines(HDC dc, const POINT *p, int n, int width, COLORREF c)
{
    HPEN pen = CreatePen(PS_SOLID, width, c);
    HGDIOBJ op = SelectObject(dc, pen);
    Polyline(dc, p, n);
    SelectObject(dc, op);
    DeleteObject(pen);
}

static void Paint(HDC dc)
{
    wchar_t s[64];
    int i, x, n[3];
    static const wchar_t *label[3] = {L"성공", L"실패", L"건너뜀"};
    static const COLORREF color[3] = {GREEN, RED, AMBER};
    POINT doc[] = {{349, 176}, {349, 164}, {367, 164}, {375, 172}, {375, 202}, {349, 202}, {349, 193}};
    POINT fold[] = {{366, 165}, {366, 173}, {374, 173}};
    POINT arrow[] = {{340, 184}, {362, 184}};
    POINT head[] = {{356, 178}, {362, 184}, {356, 190}};

    Fill(dc, 0, 0, CW_, CH_, GRAY_BG);

    /* 상단 헤더 */
    Fill(dc, 0, 0, CW_, 56, BLUE);
    Text(dc, L"류테크 DWG 2000 변환기", 22, 0, 330, 56, hTitle, RGB(255, 255, 255), DT_LEFT);
    Box(dc, 314, 18, 358, 40, 20, RGB(0x46, 0x7D, 0xBA), RGB(0x46, 0x7D, 0xBA), PS_SOLID);
    Text(dc, L"v" VER, 314, 18, 358, 40, hSmall, RGB(255, 255, 255), DT_CENTER);

    /* 선택 버튼 바탕 */
    Box(dc, 180, 74, 540, 114, 12, RGB(0xE2, 0xE7, 0xEE), LINE_C, PS_SOLID);

    /* 드롭존 */
    Box(dc, 24, 130, 696, 334, 16, RGB(255, 255, 255), RGB(0x86, 0xAC, 0xD8), PS_DASH);
    Lines(dc, doc, 7, 3, BLUE);
    Lines(dc, fold, 3, 2, BLUE);
    Lines(dc, arrow, 2, 3, BLUE);
    Lines(dc, head, 3, 3, BLUE);
    Text(dc, busy ? L"변환 중입니다..." : emptyPick ? L"DWG 파일을 찾지 못했습니다" : L"DWG 파일 또는 폴더를 여기에 끌어다 놓으세요",
         32, 214, 688, 244, hBig, INK, DT_CENTER);
    Text(dc, L"원본 파일은 덮어쓰지 않고 _2000 파일로 안전하게 저장됩니다", 32, 246, 688, 268, hFont, SUB, DT_CENTER);

    /* 결과 영역 */
    Box(dc, 24, 346, 696, 532, 12, RGB(255, 255, 255), LINE_C, PS_SOLID);
    Fill(dc, 25, 383, 695, 384, LINE_C);
    n[0] = ok;
    n[1] = fail;
    n[2] = skip;
    for (i = 0, x = 42; i < 3; i++, x += 100) {
        COLORREF c = n[i] ? color[i] : RGB(0x94, 0xA3, 0xB8);
        Box(dc, x, 360, x + 9, 369, 9, c, c, PS_SOLID);
        _snwprintf(s, 63, L"%ls %d", label[i], n[i]);
        s[63] = 0;
        Text(dc, s, x + 16, 347, x + 96, 382, hFont, n[i] ? color[i] : SUB, DT_LEFT);
    }

    /* 하단 바 */
    Fill(dc, 0, 546, CW_, 547, LINE_C);
    Text(dc, L"오프라인 · GPLv3", 26, 547, 260, CH_, hFont, SUB, DT_LEFT);
}

static void DrawButton(const DRAWITEMSTRUCT *d)
{
    int id = (int)d->CtlID, seg = id == ID_DWG || id == ID_DXF || id == ID_BOTH;
    int off = (d->itemState & ODS_DISABLED) != 0, down = (d->itemState & ODS_SELECTED) != 0;
    int w = d->rcItem.right, h = d->rcItem.bottom;
    COLORREF back = RGB(255, 255, 255), fill = RGB(255, 255, 255), line = BLUE, ink = BLUE;
    wchar_t s[64];
    GetWindowTextW(d->hwndItem, s, 64);
    if (seg) {
        back = fill = line = RGB(0xE2, 0xE7, 0xEE);
        ink = RGB(0x33, 0x41, 0x55);
        if (id == mode) {
            fill = line = BLUE;
            ink = RGB(255, 255, 255);
        }
    } else if (id == ID_INFO) {
        back = fill = BLUE;
        line = ink = RGB(255, 255, 255);
        if (down) fill = RGB(0x17, 0x4C, 0x88);
    } else {
        if (id == ID_CLEAR) {
            back = GRAY_BG;
            line = RGB(0xC3, 0xCB, 0xD6);
            ink = INK;
        }
        if (id == ID_OPEN) back = GRAY_BG;
        if (down) fill = RGB(0xE4, 0xEE, 0xF9);
        if (off) {
            line = LINE_C;
            ink = RGB(0x9A, 0xA5, 0xB4);
        }
    }
    Fill(d->hDC, 0, 0, w, h, back);
    Box(d->hDC, 0, 0, w, h, 9, fill, line, PS_SOLID);
    Text(d->hDC, s, 0, 0, w, h, id == mode ? hBold : hFont, ink, DT_CENTER);
    if (d->itemState & ODS_FOCUS && !(d->itemState & ODS_NOFOCUSRECT)) {
        RECT rc = {3, 3, w - 3, h - 3};
        DrawFocusRect(d->hDC, &rc);
    }
}

static void DrawRow(const DRAWITEMSTRUCT *d)
{
    const Item *it = (const Item *)d->itemData;
    int w = d->rcItem.right, t = d->rcItem.top, b = d->rcItem.bottom, m;
    const wchar_t *name, *ext;
    wchar_t info[160];
    COLORREF c;
    POINT icon[6], line[2];

    Fill(d->hDC, 0, t, w, b, (d->itemState & ODS_SELECTED) ? RGB(0xEA, 0xF1, 0xFA) : RGB(255, 255, 255));
    if (d->itemID == (UINT)-1 || !it) return;
    m = (t + b) / 2;
    icon[0].x = 16; icon[0].y = m - 9;
    icon[1].x = 24; icon[1].y = m - 9;
    icon[2].x = 29; icon[2].y = m - 4;
    icon[3].x = 29; icon[3].y = m + 9;
    icon[4].x = 16; icon[4].y = m + 9;
    icon[5] = icon[0];
    Lines(d->hDC, icon, 6, 1, SUB);
    line[0].x = 0; line[0].y = b - 1;
    line[1].x = w; line[1].y = b - 1;
    Lines(d->hDC, line, 2, 1, RGB(0xEC, 0xEF, 0xF3));

    name = wcsrchr(it->path, L'\\');
    name = name ? name + 1 : it->path;
    ext = wcsrchr(name, L'.');
    if (it->st == ST_OK) {
        if (it->size >= 1048576)
            _snwprintf(info, 159, L"%.2f MB / %ls", (double)it->size / 1048576.0, ext ? ext + 1 : L"");
        else
            _snwprintf(info, 159, L"%.1f KB / %ls", (double)it->size / 1024.0, ext ? ext + 1 : L"");
    } else {
        _snwprintf(info, 159, L"%ls", it->note);
    }
    info[159] = 0;
    Text(d->hDC, name, 40, t, w - 232, b, hFont, INK, DT_LEFT | DT_END_ELLIPSIS);
    Text(d->hDC, info, w - 226, t, w - 82, b, hFont, SUB, DT_RIGHT | DT_END_ELLIPSIS);
    c = it->st == ST_OK ? GREEN : it->st == ST_FAIL ? RED : AMBER;
    Box(d->hDC, w - 70, m - 11, w - 12, m + 11, 8, c, c, PS_SOLID);
    Text(d->hDC, it->st == ST_OK ? L"완료" : it->st == ST_FAIL ? L"실패" : L"건너뜀",
         w - 70, m - 11, w - 12, m + 11, hSmall, RGB(255, 255, 255), DT_CENTER);
}

static void OpenFolder(void)
{
    if (lastDir[0]) ShellExecuteW(hMain, L"open", lastDir, NULL, NULL, SW_SHOWNORMAL);
}

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CREATE:
        hMain = h;
        hDwg = Make(L"BUTTON", L"DWG (2000)", BS_OWNERDRAW | WS_GROUP | WS_TABSTOP, 184, 78, 126, 32, ID_DWG);
        hDxf = Make(L"BUTTON", L"DXF (2000)", BS_OWNERDRAW | WS_TABSTOP, 310, 78, 126, 32, ID_DXF);
        hBoth = Make(L"BUTTON", L"둘 다", BS_OWNERDRAW | WS_TABSTOP, 436, 78, 100, 32, ID_BOTH);
        hPick = Make(L"BUTTON", L"파일 선택...", BS_OWNERDRAW | WS_TABSTOP, 292, 282, 136, 36, ID_PICK);
        hInfo = Make(L"BUTTON", L"정보", BS_OWNERDRAW | WS_TABSTOP, 626, 13, 72, 30, ID_INFO);
        hList = Make(L"LISTBOX", L"", WS_VSCROLL | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED, 26, 384, 668, 144, ID_LIST);
        SendMessageW(hList, LB_SETITEMHEIGHT, 0, 36);
        hClear = Make(L"BUTTON", L"목록 지우기", BS_OWNERDRAW | WS_TABSTOP, 478, 557, 108, 32, ID_CLEAR);
        hOpen = Make(L"BUTTON", L"폴더 열기", BS_OWNERDRAW | WS_TABSTOP, 596, 557, 100, 32, ID_OPEN);
        EnableWindow(hOpen, FALSE);
        DragAcceptFiles(h, TRUE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bm = CreateCompatibleBitmap(dc, CW_, CH_);
        HGDIOBJ old = SelectObject(mem, bm);
        Paint(mem);
        BitBlt(dc, 0, 0, CW_, CH_, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bm);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_DRAWITEM:
        if (((const DRAWITEMSTRUCT *)l)->CtlType == ODT_LISTBOX) DrawRow((const DRAWITEMSTRUCT *)l);
        else DrawButton((const DRAWITEMSTRUCT *)l);
        return TRUE;
    case WM_DELETEITEM:
        free((void *)((const DELETEITEMSTRUCT *)l)->itemData);
        return TRUE;
    case WM_COMMAND: {
        int id = LOWORD(w);
        if (id == ID_DWG || id == ID_DXF || id == ID_BOTH) {
            if (!busy) mode = id;
            InvalidateRect(hDwg, NULL, FALSE);
            InvalidateRect(hDxf, NULL, FALSE);
            InvalidateRect(hBoth, NULL, FALSE);
        }
        if (id == ID_PICK) OnPick();
        if (id == ID_INFO) ShowInfo();
        if (id == ID_OPEN) OpenFolder();
        if (id == ID_CLEAR && !busy) {
            SendMessageW(hList, LB_RESETCONTENT, 0, 0);
            ok = fail = skip = 0;
            emptyPick = 0;
            Repaint();
        }
        return 0;
    }
    case WM_DROPFILES:
        OnDrop((HDROP)w);
        return 0;
    case WM_LOG: {
        Item *it = (Item *)l;
        LRESULT i = SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)it);
        if (i < 0) {
            free(it);
            return 0;
        }
        SendMessageW(hList, LB_SETTOPINDEX, (WPARAM)i, 0);
        if (it->st != ST_FAIL) {
            const wchar_t *p = wcsrchr(it->path, L'\\');
            if (p) {
                int n = (int)(p - it->path) + 1;
                wcsncpy(lastDir, it->path, n);
                lastDir[n] = 0;
                EnableWindow(hOpen, TRUE);
            }
        }
        Repaint();
        return 0;
    }
    case WM_DONE:
        busy = 0;
        EnableWindow(hPick, TRUE);
        EnableWindow(hClear, TRUE);
        Repaint();
        return 0;
    case WM_CLOSE:
        if (busy) {
            MessageBoxW(h, L"변환 중입니다. 끝난 뒤에 닫아 주세요.", L"DWG 2000 변환기", MB_ICONINFORMATION);
            return 0;
        }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE prev, PWSTR cmdline, int show)
{
    WNDCLASSW wc;
    MSG msg;
    RECT r = {0, 0, CW_, CH_};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    HWND h;

    hFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"맑은 고딕");
    hTitle = CreateFontW(-22, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"맑은 고딕");
    hSmall = CreateFontW(-12, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"맑은 고딕");
    hBold = CreateFontW(-15, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"맑은 고딕");
    hBig = CreateFontW(-19, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"맑은 고딕");
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = Proc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hbrBackground = NULL;
    wc.lpszClassName = L"DwgConv2000";
    RegisterClassW(&wc);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpfnWndProc = InfoProc;
    wc.lpszClassName = L"DwgInfo";
    RegisterClassW(&wc);
    wc.lpszClassName = L"DwgConv2000";
    AdjustWindowRect(&r, style, FALSE);
    h = CreateWindowExW(0, wc.lpszClassName, L"DWG 2000 변환기", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, hi, NULL);
    ShowWindow(h, show);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(h, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return 0;
}
