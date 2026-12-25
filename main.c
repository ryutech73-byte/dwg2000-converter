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
#define VER L"1.2"
#define WM_LOG (WM_APP + 1)
#define WM_DONE (WM_APP + 2)
#define LEN 1024

static HWND hMain, hDwg, hDxf, hBoth, hPick, hDrop, hList;
static HFONT hFont, hBig;
static wchar_t engineDir[LEN];
static wchar_t **files;
static int count, cap, busy, ok, fail, skip, wantDwg, wantDxf;

static void Log(const wchar_t *head, const wchar_t *path)
{
    wchar_t *s = (wchar_t *)malloc((LEN + 128) * sizeof(wchar_t));
    if (!s) return;
    _snwprintf(s, LEN + 127, L"%ls  %ls", head, path);
    s[LEN + 127] = 0;
    PostMessageW(hMain, WM_LOG, 0, (LPARAM)s);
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
        Log(L"건너뜀 (이미 있음)", dst);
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
        Log(L"실패 (엔진 실행 불가)", dst);
        return;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (code == 0 && GetFileAttributesExW(dst, GetFileExInfoStandard, &fa) && (fa.nFileSizeLow || fa.nFileSizeHigh)) {
        ok++;
        Log(L"성공", dst);
        return;
    }
    DeleteFileW(dst); /* 이번 실행에서 생긴 불완전한 결과만 지움 */
    fail++;
    Log(L"실패", dst);
}

static unsigned __stdcall Work(void *arg)
{
    int i;
    wchar_t dst[LEN];
    if (!PrepareEngine()) {
        fail += count;
        Log(L"실패", L"변환 엔진을 임시 폴더에 풀지 못했습니다 (백신 차단 여부를 확인해 주세요)");
        PostMessageW(hMain, WM_DONE, 0, 0);
        return 0;
    }
    for (i = 0; i < count; i++) {
        const wchar_t *src = files[i];
        int stem;
        if (!IsDwg(src)) {
            fail++;
            Log(L"실패 (DWG 파일 아님)", src);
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

static void Start(void)
{
    uintptr_t t;
    if (!count) {
        SetWindowTextW(hDrop, L"\n\nDWG 파일을 찾지 못했습니다");
        return;
    }
    busy = 1;
    ok = fail = skip = 0;
    wantDwg = SendMessageW(hDwg, BM_GETCHECK, 0, 0) == BST_CHECKED || SendMessageW(hBoth, BM_GETCHECK, 0, 0) == BST_CHECKED;
    wantDxf = SendMessageW(hDxf, BM_GETCHECK, 0, 0) == BST_CHECKED || SendMessageW(hBoth, BM_GETCHECK, 0, 0) == BST_CHECKED;
    SendMessageW(hList, LB_RESETCONTENT, 0, 0);
    SetWindowTextW(hDrop, L"\n\n변환 중입니다...");
    EnableWindow(hPick, FALSE);
    t = _beginthreadex(NULL, 0, Work, NULL, 0, NULL);
    if (t) {
        CloseHandle((HANDLE)t);
    } else {
        busy = 0;
        EnableWindow(hPick, TRUE);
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

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CREATE:
        hMain = h;
        hDwg = Make(L"BUTTON", L"DWG(2000)", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 28, 14, 115, 24, ID_DWG);
        hDxf = Make(L"BUTTON", L"DXF(2000)", BS_AUTORADIOBUTTON, 152, 14, 110, 24, ID_DXF);
        hBoth = Make(L"BUTTON", L"둘 다", BS_AUTORADIOBUTTON, 272, 14, 72, 24, ID_BOTH);
        hPick = Make(L"BUTTON", L"파일 선택...", BS_PUSHBUTTON | WS_GROUP | WS_TABSTOP, 362, 10, 110, 30, ID_PICK);
        Make(L"BUTTON", L"정보", BS_PUSHBUTTON | WS_TABSTOP, 482, 10, 82, 30, ID_INFO);
        hDrop = Make(L"STATIC", L"\n\n여기에 DWG 파일이나 폴더를 끌어다 놓으세요", SS_CENTER | WS_BORDER, 16, 50, 548, 130, 0);
        SendMessageW(hDrop, WM_SETFONT, (WPARAM)hBig, TRUE);
        hList = Make(L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | WS_HSCROLL | LBS_NOINTEGRALHEIGHT, 16, 192, 548, 212, 0);
        SendMessageW(hList, LB_SETHORIZONTALEXTENT, 1600, 0);
        SendMessageW(hBoth, BM_SETCHECK, BST_CHECKED, 0);
        DragAcceptFiles(h, TRUE);
        return 0;
    case WM_COMMAND:
        if (LOWORD(w) == ID_PICK) OnPick();
        if (LOWORD(w) == ID_INFO) ShowInfo();
        return 0;
    case WM_DROPFILES:
        OnDrop((HDROP)w);
        return 0;
    case WM_LOG: {
        wchar_t *s = (wchar_t *)l;
        LRESULT i = SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)s);
        SendMessageW(hList, LB_SETTOPINDEX, (WPARAM)i, 0);
        free(s);
        return 0;
    }
    case WM_DONE: {
        wchar_t s[256];
        busy = 0;
        EnableWindow(hPick, TRUE);
        _snwprintf(s, 255, L"\n성공 %d건 / 실패 %d건 / 건너뜀 %d건\n\n다음 파일을 끌어다 놓으세요", ok, fail, skip);
        s[255] = 0;
        SetWindowTextW(hDrop, s);
        return 0;
    }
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
    RECT r = {0, 0, 580, 420};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    HWND h;

    hFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"맑은 고딕");
    hBig = CreateFontW(-19, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"맑은 고딕");
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = Proc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"DwgConv2000";
    RegisterClassW(&wc);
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
