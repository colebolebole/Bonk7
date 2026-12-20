// Bonk7 - runs Megabonk on Windows 7 through VxKex NEXT.
//
// Built without the C runtime: current MSVC runtimes no longer support Windows 7.
// DLLs that are not on the KnownDLLs list are loaded by full System32 path, because
// the game folder may contain a mod loader posing as winhttp.dll.

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <d3d11.h>
#include <dxgi1_2.h>

#define APP_NAME     L"Bonk7"
#define STEAM_APPID  L"3405340"
#define VXKEX_PAGE   L"https://github.com/YuZhouRen86/VxKex-NEXT/releases"
#define VXKEX_MIN_MS 0x00010002   // 1.2.x
#define VXKEX_MIN_LS 0x00030000   // x.x.3.0: first releases reported to run current Steam

#ifndef KEX_URL
#define KEX_FILE L"KexSetup_Release_1_2_4_2487.exe"
#define KEX_URL  L"https://github.com/YuZhouRen86/VxKex-NEXT/releases/download/1.2.4.2487/" KEX_FILE
#define KEX_SHA  "9672ec2213ba0bf311ca2e2c05ecc384d3dd8f538ae664807c33a01515f61b67"
#endif

// ---- minimal runtime ----------------------------------------------------------------

#pragma function(memset, memcpy)
void *memset(void *d, int c, size_t n) { __stosb((unsigned char *)d, (unsigned char)c, n); return d; }
void *memcpy(void *d, const void *s, size_t n) { __movsb((unsigned char *)d, (const unsigned char *)s, n); return d; }

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define COPY(dst, src) lstrcpynW(dst, src, COUNT(dst))

static const GUID kFactory1 = {0x770aae78,0xf26f,0x4dba,{0xa8,0x29,0x25,0x3c,0x83,0xd1,0xb3,0x87}};
static const GUID kFactory2 = {0x50c83a1c,0xe072,0x4c48,{0x87,0xb0,0x36,0x30,0xfa,0x36,0xa6,0xd0}};
static const GUID kLocalLow = {0xA520A1A4,0x1780,0x4FF6,{0xBD,0x18,0x16,0x73,0x43,0xC5,0xAF,0x16}};

// Appends with truncation. Returns FALSE if it did not fit.
static BOOL Append(WCHAR *dst, int cap, const WCHAR *src) {
    int n = lstrlenW(dst);
    lstrcpynW(dst + n, src, cap - n);
    return n + lstrlenW(src) < cap;
}
#define APPEND(dst, src) Append(dst, COUNT(dst), src)

static const WCHAR *FindI(const WCHAR *hay, const WCHAR *needle) {
    int n = lstrlenW(needle);
    for (; *hay; hay++)
        if (CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, hay, min(n, lstrlenW(hay)), needle, n) == CSTR_EQUAL)
            return hay;
    return NULL;
}

static BOOL IsFile(const WCHAR *p) {
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static void DirOf(WCHAR *path) {
    int i = lstrlenW(path);
    while (i > 0 && path[i] != L'\\') i--;
    path[i] = 0;
}

static HMODULE LoadSystem(const WCHAR *name) {
    WCHAR p[MAX_PATH];
    GetSystemDirectoryW(p, MAX_PATH);
    APPEND(p, L"\\");
    APPEND(p, name);
    return LoadLibraryW(p);
}

static BOOL RegStr(HKEY root, const WCHAR *key, const WCHAR *val, WCHAR *out, DWORD cch) {
    HKEY h;
    DWORD type, cb = (cch - 1) * sizeof(WCHAR);
    LONG e;
    out[0] = 0;
    if (RegOpenKeyExW(root, key, 0, KEY_READ | KEY_WOW64_64KEY, &h)) return FALSE;
    e = RegQueryValueExW(h, val, NULL, &type, (BYTE *)out, &cb);
    RegCloseKey(h);
    if (e || type != REG_SZ) { out[0] = 0; return FALSE; }
    out[cb / sizeof(WCHAR)] = 0;
    return out[0] != 0;
}

static DWORD RegNum(HKEY root, const WCHAR *key, const WCHAR *val) {
    HKEY h;
    DWORD type, v = 0, cb = sizeof v;
    if (RegOpenKeyExW(root, key, 0, KEY_READ | KEY_WOW64_64KEY, &h)) return 0;
    if (RegQueryValueExW(h, val, NULL, &type, (BYTE *)&v, &cb) || type != REG_DWORD) v = 0;
    RegCloseKey(h);
    return v;
}

// ---- state --------------------------------------------------------------------------

enum { GOOD, WARN, BAD };
enum { R_WIN, R_UPD, R_GPU, R_GAME, R_VX, R_CFG, R_STEAM, ROWS };
enum { ID_ROW = 100, ID_WINDOWED = 200, ID_NOMODS, ID_SPOOF, ID_PLAY, ID_STEAMVX, ID_LOGS, ID_REPORT, ID_RECHECK };
enum { JOB_INSTALL = 1, JOB_CONFIG, JOB_STEAMVX, JOB_PLAY };
#define WM_JOBDONE (WM_APP + 1)
#define WM_STATUS  (WM_APP + 2)

typedef struct { int state; WCHAR text[300]; const WCHAR *button; } Row;

static const WCHAR *kTitles[ROWS] = {
    L"Windows", L"Windows updates", L"Graphics card", L"Megabonk", L"VxKex NEXT", L"Game compatibility", L"Steam" };

static Row  g_row[ROWS];
static HWND g_wnd, g_btn[ROWS], g_play, g_windowed, g_nomods, g_spoof, g_steamvx;
static HFONT g_font, g_bold, g_big;
static int  g_dpi = 96;
static BOOL g_busy, g_needVx, g_canPlay, g_hasMods;
static OSVERSIONINFOW g_os;
static WCHAR g_ini[MAX_PATH], g_self[MAX_PATH], g_game[MAX_PATH], g_steam[MAX_PATH], g_kexDir[MAX_PATH];
static WCHAR g_status[400];
// Options are copied here before a job starts; worker threads never touch the controls.
static BOOL g_optWindowed, g_optNoMods, g_optSpoof;

static int S(int v) { return MulDiv(v, g_dpi, 96); }

// ---- detection ----------------------------------------------------------------------

static void DetectOs(void) {
    typedef LONG (WINAPI *Fn)(OSVERSIONINFOW *);
    Fn f = (Fn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    g_os.dwOSVersionInfoSize = sizeof g_os;
    f(&g_os);
    g_needVx = g_os.dwMajorVersion < 10;
}

static BOOL HasPlatformUpdate(void) {
    typedef HRESULT (WINAPI *Fn)(REFIID, void **);
    HMODULE m = LoadSystem(L"dxgi.dll");
    Fn f = m ? (Fn)GetProcAddress(m, "CreateDXGIFactory1") : NULL;
    IDXGIFactory1 *f1 = NULL;
    IDXGIFactory2 *f2 = NULL;
    if (!f || FAILED(f(&kFactory1, (void **)&f1))) return FALSE;
    IDXGIFactory1_QueryInterface(f1, &kFactory2, (void **)&f2);
    IDXGIFactory1_Release(f1);
    if (!f2) return FALSE;
    IDXGIFactory2_Release(f2);
    return TRUE;
}

static DWORD GpuLevel(void) {
    static DWORD cached;
    static BOOL done;
    HMODULE m;
    PFN_D3D11_CREATE_DEVICE f;
    ID3D11Device *dev = NULL;
    D3D_FEATURE_LEVEL lvl = 0;
    if (done) return cached;
    done = TRUE;
    m = LoadSystem(L"d3d11.dll");
    f = m ? (PFN_D3D11_CREATE_DEVICE)GetProcAddress(m, "D3D11CreateDevice") : NULL;
    if (f && SUCCEEDED(f(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &dev, &lvl, NULL))) {
        cached = lvl;
        ID3D11Device_Release(dev);
    }
    return cached;
}

static BOOL ProcessRunning(const WCHAR *exe) {
    PROCESSENTRY32W pe;
    BOOL found = FALSE, ok;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return FALSE;
    pe.dwSize = sizeof pe;
    for (ok = Process32FirstW(s, &pe); ok && !found; ok = Process32NextW(s, &pe))
        found = lstrcmpiW(pe.szExeFile, exe) == 0;
    CloseHandle(s);
    return found;
}

static void DetectSteam(void) {
    WCHAR raw[MAX_PATH];
    g_steam[0] = 0;
    if (!RegStr(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", raw, MAX_PATH) &&
        !RegStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath", raw, MAX_PATH)) return;
    APPEND(raw, L"\\steam.exe");
    // Steam stores forward slashes; VxKex matches on the normalised path.
    if (GetFullPathNameW(raw, MAX_PATH, g_steam, NULL) >= MAX_PATH || !IsFile(g_steam)) { g_steam[0] = 0; return; }
    GetLongPathNameW(g_steam, g_steam, MAX_PATH);
}

static BOOL TryGame(const WCHAR *dir) {
    WCHAR p[MAX_PATH], full[MAX_PATH];
    COPY(p, dir);
    if (!APPEND(p, L"\\Megabonk.exe") || !IsFile(p)) return FALSE;
    if (GetFullPathNameW(p, MAX_PATH, full, NULL) >= MAX_PATH) return FALSE;
    COPY(g_game, full);
    return TRUE;
}

// Looks through every Steam library listed in libraryfolders.vdf.
static BOOL FindInLibraries(void) {
    static char buf[65536];
    WCHAR p[MAX_PATH];
    HANDLE h;
    DWORD n = 0, i;
    if (!g_steam[0]) return FALSE;
    COPY(p, g_steam);
    DirOf(p);
    APPEND(p, L"\\steamapps\\libraryfolders.vdf");
    h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    ReadFile(h, buf, sizeof buf - 1, &n, NULL);
    CloseHandle(h);
    buf[n] = 0;
    for (i = 0; i + 6 < n; i++) {
        char val[MAX_PATH * 3];
        WCHAR dir[MAX_PATH];
        DWORD j, k = 0;
        if (buf[i] != '"' || buf[i+1] != 'p' || buf[i+2] != 'a' || buf[i+3] != 't' || buf[i+4] != 'h' || buf[i+5] != '"') continue;
        for (j = i + 6; j < n && buf[j] != '"'; j++) {}
        for (j++; j < n && buf[j] != '"' && k < sizeof val - 1; j++) {
            if (buf[j] == '\\' && j + 1 < n) j++;
            val[k++] = buf[j];
        }
        val[k] = 0;
        i = j;
        if (!MultiByteToWideChar(CP_UTF8, 0, val, -1, dir, MAX_PATH)) continue;
        APPEND(dir, L"\\steamapps\\common\\Megabonk");
        if (TryGame(dir)) return TRUE;
    }
    return FALSE;
}

static void DetectGame(void) {
    WCHAR p[MAX_PATH];
    g_game[0] = 0;
    GetPrivateProfileStringW(L"Bonk7", L"GameDir", L"", p, MAX_PATH, g_ini);
    if (!(p[0] && TryGame(p)) && !TryGame(g_self)) FindInLibraries();
    g_hasMods = FALSE;
    if (g_game[0]) {
        COPY(p, g_game);
        DirOf(p);
        APPEND(p, L"\\doorstop_config.ini");
        g_hasMods = IsFile(p);
    }
}

static BOOL KexTool(WCHAR *out) {
    lstrcpynW(out, g_kexDir, MAX_PATH);
    Append(out, MAX_PATH, L"\\KexCfg.exe");
    return g_kexDir[0] && IsFile(out);
}

static BOOL KexVersion(DWORD *ms, DWORD *ls) {
    typedef DWORD (WINAPI *SizeFn)(LPCWSTR, LPDWORD);
    typedef BOOL (WINAPI *InfoFn)(LPCWSTR, DWORD, DWORD, LPVOID);
    typedef BOOL (WINAPI *QueryFn)(LPCVOID, LPCWSTR, LPVOID *, PUINT);
    static BYTE data[8192];
    HMODULE m = LoadSystem(L"version.dll");
    SizeFn size = m ? (SizeFn)GetProcAddress(m, "GetFileVersionInfoSizeW") : NULL;
    InfoFn info = m ? (InfoFn)GetProcAddress(m, "GetFileVersionInfoW") : NULL;
    QueryFn query = m ? (QueryFn)GetProcAddress(m, "VerQueryValueW") : NULL;
    VS_FIXEDFILEINFO *fi;
    UINT cb;
    DWORD dummy;
    WCHAR p[MAX_PATH];
    if (!size || !info || !query || !KexTool(p)) return FALSE;
    if (!size(p, &dummy) || !info(p, 0, sizeof data, data) || !query(data, L"\\", (void **)&fi, &cb)) return FALSE;
    *ms = fi->dwFileVersionMS;
    *ls = fi->dwFileVersionLS;
    return TRUE;
}

// Reads the per-program settings VxKex keeps under Image File Execution Options.
static BOOL KexEnabledFor(const WCHAR *exePath, DWORD *spoof) {
    WCHAR key[400], sub[64], full[520], path[MAX_PATH], dlls[256];
    const WCHAR *name = exePath + lstrlenW(exePath);
    HKEY h;
    DWORD i, cch;
    while (name > exePath && name[-1] != L'\\') name--;
    COPY(key, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\");
    APPEND(key, name);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_READ | KEY_WOW64_64KEY, &h)) return FALSE;
    for (i = 0; cch = COUNT(sub), RegEnumKeyExW(h, i, sub, &cch, NULL, NULL, NULL, NULL) == 0; i++) {
        COPY(full, key);
        APPEND(full, L"\\");
        APPEND(full, sub);
        if (!RegStr(HKEY_LOCAL_MACHINE, full, L"FilterFullPath", path, MAX_PATH) || lstrcmpiW(path, exePath)) continue;
        RegStr(HKEY_LOCAL_MACHINE, full, L"VerifierDlls", dlls, COUNT(dlls));
        if (!(RegNum(HKEY_LOCAL_MACHINE, full, L"GlobalFlag") & 0x100) || !FindI(dlls, L"kexdll.dll")) continue;
        *spoof = RegNum(HKEY_LOCAL_MACHINE, full, L"KEX_WinVerSpoof");
        RegCloseKey(h);
        return TRUE;
    }
    RegCloseKey(h);
    return FALSE;
}

static void SetRow(int r, int state, const WCHAR *text, const WCHAR *button) {
    g_row[r].state = state;
    COPY(g_row[r].text, text);
    g_row[r].button = button;
}

static void Scan(void) {
    WCHAR t[400];
    DWORD lvl, ms, ls, spoof = 0;
    BOOL win7 = g_os.dwMajorVersion == 6 && g_os.dwMinorVersion == 1;
    BOOL vx = FALSE, cfg = FALSE, steamUp, dirs, plat;
    SYSTEM_INFO si;

    GetNativeSystemInfo(&si);
    wsprintfW(t, L"Version %u.%u, build %u", g_os.dwMajorVersion, g_os.dwMinorVersion, g_os.dwBuildNumber);
    if (si.wProcessorArchitecture != PROCESSOR_ARCHITECTURE_AMD64) SetRow(R_WIN, BAD, L"Megabonk needs 64-bit Windows.", NULL);
    else if (win7 && g_os.dwBuildNumber < 7601) SetRow(R_WIN, BAD, L"Service Pack 1 is missing. Install it first (KB976932).", L"Get SP1");
    else { if (!g_needVx) APPEND(t, L" - runs Megabonk without any help"); SetRow(R_WIN, GOOD, t, NULL); }

    if (!win7) SetRow(R_UPD, GOOD, L"None needed on this version of Windows", NULL);
    else {
        dirs = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "AddDllDirectory") != NULL;
        plat = HasPlatformUpdate();
        if (!plat) SetRow(R_UPD, BAD, L"Platform Update KB2670838 is missing. Megabonk's graphics need it.", L"Get update");
        else if (!dirs) SetRow(R_UPD, BAD, L"KB3063858 (replaces KB2533623) is missing.", L"Get update");
        else SetRow(R_UPD, GOOD, L"Required updates are installed", NULL);
    }

    lvl = GpuLevel();
    wsprintfW(t, L"Direct3D 11, feature level %u.%u", lvl >> 12, (lvl >> 8) & 15);
    if (!lvl) SetRow(R_GPU, BAD, L"Direct3D 11 did not start. Install your graphics card's own Windows 7 driver.", NULL);
    else if (lvl < D3D_FEATURE_LEVEL_10_0) { APPEND(t, L" - too old, 10.0 is the minimum"); SetRow(R_GPU, BAD, t, NULL); }
    else SetRow(R_GPU, GOOD, t, NULL);

    DetectSteam();
    DetectGame();
    if (g_game[0]) SetRow(R_GAME, GOOD, g_game, L"Change...");
    else SetRow(R_GAME, BAD, L"Not found. Install it from Steam, or pick Megabonk.exe yourself.", L"Find...");

    if (!g_needVx) {
        SetRow(R_VX, GOOD, L"Not needed on this version of Windows", NULL);
        SetRow(R_CFG, GOOD, L"Not needed on this version of Windows", NULL);
    } else {
        WCHAR tool[MAX_PATH];
        RegStr(HKEY_LOCAL_MACHINE, L"Software\\VXsoft\\VxKex", L"KexDir", g_kexDir, MAX_PATH);
        vx = KexTool(tool);
        if (!vx) SetRow(R_VX, BAD, L"Not installed. It adds the Windows 10 functions Megabonk needs.", L"Install");
        else if (!KexVersion(&ms, &ls)) SetRow(R_VX, WARN, L"Installed, but its version could not be read", L"Update");
        else {
            wsprintfW(t, L"Version %u.%u.%u.%u", HIWORD(ms), LOWORD(ms), HIWORD(ls), LOWORD(ls));
            if (ms < VXKEX_MIN_MS || (ms == VXKEX_MIN_MS && ls < VXKEX_MIN_LS)) {
                APPEND(t, L" is old and may not run Megabonk or Steam");
                SetRow(R_VX, WARN, t, L"Update");
            } else SetRow(R_VX, GOOD, t, NULL);
        }
        cfg = vx && g_game[0] && KexEnabledFor(g_game, &spoof);
        if (!vx || !g_game[0]) SetRow(R_CFG, BAD, L"Waiting for the steps above", NULL);
        else if (!cfg) SetRow(R_CFG, BAD, L"VxKex is not switched on for Megabonk yet", L"Switch on");
        else if ((spoof == 4) != g_optSpoof) SetRow(R_CFG, WARN, L"The Windows 10 option below has changed", L"Apply");
        else SetRow(R_CFG, GOOD, L"VxKex is switched on for Megabonk", NULL);
    }

    steamUp = ProcessRunning(L"steam.exe");
    if (steamUp) SetRow(R_STEAM, GOOD, L"Running", NULL);
    else if (g_steam[0]) SetRow(R_STEAM, BAD, L"Not running. Start it and sign in before you play.", L"Start Steam");
    else SetRow(R_STEAM, BAD, L"Not installed", L"Get Steam");

    g_canPlay = g_game[0] && steamUp && (!g_needVx || cfg) && g_row[R_WIN].state != BAD;
}

// ---- jobs (worker thread) -----------------------------------------------------------

static WCHAR g_jobStatus[400];
static void Status(const WCHAR *s) { COPY(g_jobStatus, s); if (g_wnd) SendMessageW(g_wnd, WM_STATUS, 0, 0); }

static BOOL Sha256Is(const WCHAR *path, const char *want) {
    static BYTE buf[65536];
    BYTE out[32];
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    DWORD n, cb = sizeof out, i;
    BOOL ok = FALSE;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    if (CryptAcquireContextW(&prov, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) && CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
        for (ok = TRUE; ok;) {
            if (!ReadFile(h, buf, sizeof buf, &n, NULL)) ok = FALSE;
            else if (!n) break;
            else ok = CryptHashData(hash, buf, n, 0);
        }
        ok = ok && CryptGetHashParam(hash, HP_HASHVAL, out, &cb, 0);
        for (i = 0; ok && i < 32; i++)
            ok = want[i*2] == "0123456789abcdef"[out[i] >> 4] && want[i*2+1] == "0123456789abcdef"[out[i] & 15];
    }
    if (hash) CryptDestroyHash(hash);
    if (prov) CryptReleaseContext(prov, 0);
    CloseHandle(h);
    return ok;
}

// Downloads over HTTPS with TLS 1.2 requested explicitly; Windows 7 does not offer it by default.
static BOOL Download(const WCHAR *url, const WCHAR *file) {
    HMODULE m = LoadSystem(L"winhttp.dll");
#define FN(name) __typeof__(&name) p##name = m ? (__typeof__(&name))GetProcAddress(m, #name) : NULL
    FN(WinHttpOpen); FN(WinHttpSetOption); FN(WinHttpCrackUrl); FN(WinHttpConnect); FN(WinHttpOpenRequest);
    FN(WinHttpSendRequest); FN(WinHttpReceiveResponse); FN(WinHttpQueryHeaders); FN(WinHttpReadData); FN(WinHttpCloseHandle);
#undef FN
    static BYTE buf[65536];
    URL_COMPONENTS uc;
    WCHAR host[256], path[1024], t[100];
    HINTERNET s, c = NULL, r = NULL;
    HANDLE h = INVALID_HANDLE_VALUE;
    DWORD tls = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2, code = 0, cb = sizeof code, n, w, total = 0, len = 0, shown = 0;
    BOOL ok = FALSE;
    if (!pWinHttpOpen) return FALSE;
    memset(&uc, 0, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.lpszHostName = host; uc.dwHostNameLength = COUNT(host);
    uc.lpszUrlPath = path; uc.dwUrlPathLength = COUNT(path);
    if (!pWinHttpCrackUrl(url, 0, 0, &uc)) return FALSE;
    s = pWinHttpOpen(L"Mozilla/5.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0);
    if (!s) return FALSE;
    pWinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls, sizeof tls);
    c = pWinHttpConnect(s, host, uc.nPort, 0);
    if (c) r = pWinHttpOpenRequest(c, L"GET", path, NULL, NULL, NULL, WINHTTP_FLAG_SECURE);
    if (r && pWinHttpSendRequest(r, NULL, 0, NULL, 0, 0, 0) && pWinHttpReceiveResponse(r, NULL) &&
        pWinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &code, &cb, NULL) && code == 200) {
        cb = sizeof len;
        pWinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, NULL, &len, &cb, NULL);
        h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        for (ok = h != INVALID_HANDLE_VALUE; ok;) {
            if (!pWinHttpReadData(r, buf, sizeof buf, &n)) ok = FALSE;
            else if (!n) break;
            else ok = WriteFile(h, buf, n, &w, NULL) && w == n;
            total += n;
            if (total - shown > 400000) {
                shown = total;
                wsprintfW(t, L"Downloading VxKex NEXT... %u of %u KB", total / 1024, len / 1024);
                Status(t);
            }
        }
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    if (r) pWinHttpCloseHandle(r);
    if (c) pWinHttpCloseHandle(c);
    pWinHttpCloseHandle(s);
    return ok;
}

static BOOL RunElevated(const WCHAR *exe, const WCHAR *args) {
    SHELLEXECUTEINFOW si;
    memset(&si, 0, sizeof si);
    si.cbSize = sizeof si;
    si.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    si.hwnd = g_wnd;
    si.lpVerb = L"runas";
    si.lpFile = exe;
    si.lpParameters = args;
    si.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&si)) return FALSE;
    if (si.hProcess) { WaitForSingleObject(si.hProcess, INFINITE); CloseHandle(si.hProcess); }
    return TRUE;
}

static BOOL KexConfigure(const WCHAR *exe, const WCHAR *options) {
    static WCHAR args[1000];
    WCHAR tool[MAX_PATH];
    if (!KexTool(tool)) return FALSE;
    COPY(args, L"/EXE:\"");
    APPEND(args, exe);
    APPEND(args, L"\" /ENABLE:1 ");
    APPEND(args, options);
    return RunElevated(tool, args);
}

// Finds or downloads the pinned installer. Returns NULL or an error to show.
static const WCHAR *GetInstaller(WCHAR *file) {
    WCHAR part[MAX_PATH];
    lstrcpynW(file, g_self, MAX_PATH);
    Append(file, MAX_PATH, L"\\" KEX_FILE);
    Status(L"Checking for a VxKex NEXT installer next to Bonk7...");
    if (Sha256Is(file, KEX_SHA)) return NULL;
    GetTempPathW(MAX_PATH, file);
    Append(file, MAX_PATH, KEX_FILE);
    if (Sha256Is(file, KEX_SHA)) return NULL;
    COPY(part, file);
    APPEND(part, L".part");
    Status(L"Downloading VxKex NEXT...");
    if (!Download(KEX_URL, part)) {
        DeleteFileW(part);
        return L"The download failed. Windows 7 sometimes cannot connect to GitHub. On any PC, download " KEX_FILE
               L" from the page that opens, put it next to Bonk7.exe, and click Install again.";
    }
    if (!Sha256Is(part, KEX_SHA)) {
        DeleteFileW(part);
        return L"The downloaded file is not the one Bonk7 expects, so it was deleted and not run.";
    }
    DeleteFileW(file);
    return MoveFileW(part, file) ? NULL : L"The installer could not be saved.";
}

static void JobInstall(void) {
    WCHAR file[MAX_PATH];
    const WCHAR *err = GetInstaller(file);
    if (err) {
        Status(err);
        MessageBoxW(g_wnd, err, APP_NAME, MB_ICONWARNING);
        ShellExecuteW(g_wnd, L"open", VXKEX_PAGE, NULL, NULL, SW_SHOWNORMAL);
        return;
    }
    Status(L"Waiting for the VxKex NEXT installer...");
    Status(RunElevated(file, NULL) ? L"VxKex NEXT installer closed." : L"The installer was cancelled.");
}

static void JobSteamVx(void) {
    WCHAR dir[MAX_PATH], pat[MAX_PATH], exe[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    BOOL ok;
    const WCHAR *opt = L"/WINVERSPOOF:WIN10 /DISABLEFORCHILD:1";
    Status(L"Switching on VxKex for Steam...");
    ok = KexConfigure(g_steam, opt);
    // Steam draws its whole window from this second program.
    COPY(dir, g_steam);
    DirOf(dir);
    APPEND(dir, L"\\bin\\cef\\");
    COPY(pat, dir);
    APPEND(pat, L"*");
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
            COPY(exe, dir);
            APPEND(exe, fd.cFileName);
            if (APPEND(exe, L"\\steamwebhelper.exe") && IsFile(exe)) ok = KexConfigure(exe, opt) && ok;
        } while (ok && FindNextFileW(h, &fd));
        FindClose(h);
    }
    Status(ok ? L"Done. Close Steam completely if it is open, then start it again." : L"Steam was not fully set up: a permission prompt was declined.");
}

// This controller plugin needs Windows.Gaming.Input, which only Windows 10 has. On Windows 7 it
// ends the game at startup with "Runtime Error!" (VxKex NEXT issue 471), so it is renamed out of
// the way. Done before every start because a Steam update or file check puts it back.
static BOOL DisableGamingInput(void) {
    WCHAR on[MAX_PATH], off[MAX_PATH];
    COPY(on, g_game);
    DirOf(on);
    if (!APPEND(on, L"\\Megabonk_Data\\Plugins\\x86_64\\Rewired_WindowsGamingInput.dll")) return FALSE;
    if (!IsFile(on)) return TRUE;
    COPY(off, on);
    return APPEND(off, L".off") && MoveFileExW(on, off, MOVEFILE_REPLACE_EXISTING);
}

static void JobPlay(void) {
    static WCHAR cmd[600], msg[500];
    WCHAR dir[MAX_PATH];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD code;
    if (g_needVx && !DisableGamingInput()) {
        wsprintfW(msg, L"Could not rename Rewired_WindowsGamingInput.dll in Megabonk_Data\\Plugins\\x86_64 (Windows error %u). "
                       L"Close Megabonk, or rename it yourself, then press Play again.", GetLastError());
        Status(msg);
        return;
    }
    COPY(dir, g_game);
    DirOf(dir);
    COPY(cmd, L"\"");
    APPEND(cmd, g_game);
    APPEND(cmd, L"\" -force-d3d11");
    if (g_optWindowed) APPEND(cmd, L" -screen-fullscreen 0 -screen-width 1280 -screen-height 720");
    // Steam sets these itself when it starts a game. They keep our options from being lost
    // in a restart through Steam; the game still needs Steam running with an account that owns it.
    SetEnvironmentVariableW(L"SteamAppId", STEAM_APPID);
    SetEnvironmentVariableW(L"SteamGameId", STEAM_APPID);
    SetEnvironmentVariableW(L"DOORSTOP_DISABLE", g_hasMods && g_optNoMods ? L"TRUE" : NULL);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    Status(L"Starting Megabonk...");
    if (!CreateProcessW(g_game, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        wsprintfW(msg, L"Megabonk could not be started (Windows error %u).", GetLastError());
        Status(msg);
        return;
    }
    CloseHandle(pi.hThread);
    if (WaitForSingleObject(pi.hProcess, 20000) == WAIT_TIMEOUT) {
        CloseHandle(pi.hProcess);
        Status(L"Megabonk is running.");
        return;
    }
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (!code) { Status(L"Megabonk closed normally."); return; }
    wsprintfW(msg, L"Megabonk stopped with code 0x%08X. %s", code,
        code == 0xC0000135 ? L"A required DLL is missing." :
        code == 0xC0000139 ? L"A Windows function is missing. Check that VxKex is switched on and up to date." :
        code == 0xC000001D ? L"The processor lacks an instruction the game uses." :
        L"Try the options above, then look in the logs.");
    Status(msg);
}

static DWORD WINAPI JobThread(void *arg) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    switch ((int)(INT_PTR)arg) {
    case JOB_INSTALL: JobInstall(); break;
    case JOB_CONFIG:
        Status(L"Switching on VxKex for Megabonk...");
        Status(KexConfigure(g_game, g_optSpoof ? L"/WINVERSPOOF:WIN10" : L"/WINVERSPOOF:NONE") ? L"" : L"The permission prompt was declined.");
        break;
    case JOB_STEAMVX: JobSteamVx(); break;
    case JOB_PLAY: JobPlay(); break;
    }
    CoUninitialize();
    PostMessageW(g_wnd, WM_JOBDONE, 0, 0);
    return 0;
}

// ---- window -------------------------------------------------------------------------

static void Refresh(void) {
    int i;
    for (i = 0; i < ROWS; i++) {
        if (g_row[i].button) SetWindowTextW(g_btn[i], g_row[i].button);
        EnableWindow(g_btn[i], !g_busy);
        ShowWindow(g_btn[i], g_row[i].button ? SW_SHOW : SW_HIDE);
    }
    EnableWindow(g_play, g_canPlay && !g_busy);
    EnableWindow(g_windowed, !g_busy);
    EnableWindow(g_spoof, !g_busy);
    EnableWindow(g_nomods, !g_busy);
    EnableWindow(g_steamvx, !g_busy);
    ShowWindow(g_nomods, g_hasMods ? SW_SHOW : SW_HIDE);
    ShowWindow(g_spoof, g_needVx ? SW_SHOW : SW_HIDE);
    ShowWindow(g_steamvx, g_needVx && g_steam[0] && g_row[R_VX].state != BAD ? SW_SHOW : SW_HIDE);
    InvalidateRect(g_wnd, NULL, TRUE);
}

static void StartJob(int job) {
    HANDLE t;
    if (g_busy) return;
    g_busy = TRUE;
    Refresh();
    t = CreateThread(NULL, 0, JobThread, (void *)(INT_PTR)job, 0, NULL);
    if (t) CloseHandle(t);
    else { g_busy = FALSE; Refresh(); }
}

static void Open(const WCHAR *what) { ShellExecuteW(g_wnd, L"open", what, NULL, NULL, SW_SHOWNORMAL); }

static void Browse(void) {
    OPENFILENAMEW ofn;
    WCHAR p[MAX_PATH];
    p[0] = 0;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = g_wnd;
    ofn.lpstrFilter = L"Megabonk.exe\0Megabonk.exe\0";
    ofn.lpstrFile = p;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    DirOf(p);
    WritePrivateProfileStringW(L"Bonk7", L"GameDir", p, g_ini);
}

static void BuildReport(WCHAR *out, int cap) {
    static const WCHAR *st[] = { L"[ok]   ", L"[warn] ", L"[FIX]  " };
    int i;
    lstrcpynW(out, L"Bonk7 report\r\n", cap);
    for (i = 0; i < ROWS; i++) {
        Append(out, cap, st[g_row[i].state]);
        Append(out, cap, kTitles[i]);
        Append(out, cap, L": ");
        Append(out, cap, g_row[i].text);
        Append(out, cap, L"\r\n");
    }
    Append(out, cap, g_canPlay ? L"Ready to play: yes\r\n" : L"Ready to play: no\r\n");
    if (g_status[0]) { Append(out, cap, L"Last message: "); Append(out, cap, g_status); Append(out, cap, L"\r\n"); }
}

static void CopyReport(void) {
    static WCHAR text[6000];
    HGLOBAL m;
    BuildReport(text, COUNT(text));
    m = GlobalAlloc(GMEM_MOVEABLE, (lstrlenW(text) + 1) * sizeof(WCHAR));
    if (!m) return;
    lstrcpyW((WCHAR *)GlobalLock(m), text);
    GlobalUnlock(m);
    if (OpenClipboard(g_wnd)) {
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, m)) m = NULL;
        CloseClipboard();
        COPY(g_status, L"Report copied. Paste it wherever you are asking for help.");
        InvalidateRect(g_wnd, NULL, TRUE);
    }
    if (m) GlobalFree(m);
}

static void OpenLogs(void) {
    WCHAR p[MAX_PATH];
    PWSTR low;
    if (g_needVx && ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\VxKex\\Logs", p, MAX_PATH) && GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) Open(p);
    if (SUCCEEDED(SHGetKnownFolderPath(&kLocalLow, 0, NULL, &low))) {
        COPY(p, low);
        CoTaskMemFree(low);
        APPEND(p, L"\\Ved\\Megabonk");
        if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) { Open(p); return; }
    }
    COPY(g_status, L"Megabonk has not written a log yet.");
    InvalidateRect(g_wnd, NULL, TRUE);
}

static void ReadOptions(void) {
    g_optWindowed = SendMessageW(g_windowed, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_optNoMods = SendMessageW(g_nomods, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_optSpoof = SendMessageW(g_spoof, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

static void SaveOptions(void) {
    ReadOptions();
    WritePrivateProfileStringW(L"Bonk7", L"Windowed", g_optWindowed ? L"1" : L"0", g_ini);
    WritePrivateProfileStringW(L"Bonk7", L"NoMods", g_optNoMods ? L"1" : L"0", g_ini);
    WritePrivateProfileStringW(L"Bonk7", L"ReportWin10", g_optSpoof ? L"1" : L"0", g_ini);
}

static void LoadOptions(void) {
    g_optWindowed = GetPrivateProfileIntW(L"Bonk7", L"Windowed", 0, g_ini);
    g_optNoMods = GetPrivateProfileIntW(L"Bonk7", L"NoMods", g_needVx, g_ini);
    g_optSpoof = GetPrivateProfileIntW(L"Bonk7", L"ReportWin10", 0, g_ini);
}

static void OnRowButton(int r) {
    switch (r) {
    case R_WIN: Open(L"https://www.catalog.update.microsoft.com/Search.aspx?q=KB976932"); break;
    case R_UPD:
        Open(HasPlatformUpdate() ? L"https://www.catalog.update.microsoft.com/Search.aspx?q=KB3063858"
                                 : L"https://www.catalog.update.microsoft.com/Search.aspx?q=KB2670838");
        break;
    case R_GAME: Browse(); Scan(); Refresh(); break;
    case R_VX:
        if (MessageBoxW(g_wnd, L"Bonk7 will download VxKex NEXT 1.2.4.2487 (about 5 MB) from its GitHub page, check the file, and open its installer.\n\n"
                L"VxKex NEXT is a free, open-source program made by other people. You can remove it later in Control Panel.\n\nContinue?",
                APP_NAME, MB_OKCANCEL | MB_ICONINFORMATION) == IDOK) StartJob(JOB_INSTALL);
        break;
    case R_CFG: StartJob(JOB_CONFIG); break;
    case R_STEAM: Open(g_steam[0] ? g_steam : L"https://store.steampowered.com/about/"); break;
    }
}

static HWND Control(const WCHAR *cls, const WCHAR *text, DWORD style, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, S(x), S(y), S(w), S(h),
                             g_wnd, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    return c;
}

#define ROW_Y(i) (64 + (i) * 46)
#define OPT_Y    (ROW_Y(ROWS) + 12)
#define WIN_W    660
#define WIN_H    (OPT_Y + 190)

static void Paint(HDC dc) {
    static const COLORREF col[] = { RGB(22, 128, 60), RGB(180, 95, 0), RGB(190, 30, 30) };
    static const WCHAR *mark[] = { L"OK", L"!", L"FIX" };
    RECT r;
    int i;
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, g_big);
    SetTextColor(dc, RGB(30, 30, 30));
    SetRect(&r, S(20), S(14), S(WIN_W - 20), S(54));
    DrawTextW(dc, g_canPlay ? L"Megabonk is ready to play" : L"A few things to fix first", -1, &r, DT_SINGLELINE | DT_VCENTER);
    for (i = 0; i < ROWS; i++) {
        int y = ROW_Y(i);
        SelectObject(dc, g_bold);
        SetTextColor(dc, col[g_row[i].state]);
        SetRect(&r, S(20), S(y), S(56), S(y + 20));
        DrawTextW(dc, mark[g_row[i].state], -1, &r, DT_SINGLELINE | DT_NOPREFIX);
        SetTextColor(dc, RGB(30, 30, 30));
        SetRect(&r, S(60), S(y), S(WIN_W - 140), S(y + 20));
        DrawTextW(dc, kTitles[i], -1, &r, DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, g_font);
        SetTextColor(dc, RGB(85, 85, 85));
        SetRect(&r, S(60), S(y + 19), S(WIN_W - 140), S(y + 39));
        DrawTextW(dc, g_row[i].text, -1, &r, DT_SINGLELINE | DT_NOPREFIX | DT_PATH_ELLIPSIS);
    }
    SelectObject(dc, g_font);
    SetTextColor(dc, RGB(30, 30, 30));
    SetRect(&r, S(20), S(OPT_Y + 92), S(WIN_W - 180), S(OPT_Y + 144));
    DrawTextW(dc, g_status, -1, &r, DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);
}

static LRESULT CALLBACK WndProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        Paint(dc);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    case WM_ACTIVATE:
        // Coming back from an installer or from Steam: check again.
        if (LOWORD(wp) != WA_INACTIVE && g_play && !g_busy) { Scan(); Refresh(); }
        break;
    case WM_STATUS:
        COPY(g_status, g_jobStatus);
        InvalidateRect(w, NULL, TRUE);
        return 0;
    case WM_JOBDONE:
        g_busy = FALSE;
        Scan();
        Refresh();
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id >= ID_ROW && id < ID_ROW + ROWS) { OnRowButton(id - ID_ROW); return 0; }
        switch (id) {
        case ID_WINDOWED: case ID_NOMODS: case ID_SPOOF: SaveOptions(); Scan(); Refresh(); break;
        case ID_PLAY: ReadOptions(); StartJob(JOB_PLAY); break;
        case ID_STEAMVX:
            if (MessageBoxW(w, L"Use this only if Steam does not start or asks for a newer Windows.\n\n"
                    L"It switches on VxKex for Steam and reports Windows 10 to it. You will see a permission prompt for each Steam program.\n\nContinue?",
                    APP_NAME, MB_OKCANCEL | MB_ICONINFORMATION) == IDOK) StartJob(JOB_STEAMVX);
            break;
        case ID_LOGS: OpenLogs(); break;
        case ID_REPORT: CopyReport(); break;
        case ID_RECHECK: Scan(); Refresh(); break;
        }
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static HFONT MakeFont(int pt, int weight) {
    return CreateFontW(-MulDiv(pt, g_dpi, 72), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
}

static void MakeWindow(void) {
    WNDCLASSW wc;
    RECT r;
    HICON icon = NULL;
    int i;
    HDC dc = GetDC(NULL);
    g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(NULL, dc);
    g_font = MakeFont(9, FW_NORMAL);
    g_bold = MakeFont(9, FW_BOLD);
    g_big = MakeFont(16, FW_NORMAL);
    if (g_game[0]) ExtractIconExW(g_game, 0, &icon, NULL, 1);
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hIcon = icon ? icon : LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszClassName = APP_NAME;
    RegisterClassW(&wc);
    SetRect(&r, 0, 0, S(WIN_W), S(WIN_H));
#define STYLE (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN)
    AdjustWindowRect(&r, STYLE, FALSE);
    g_wnd = CreateWindowExW(0, APP_NAME, L"Bonk7 - Megabonk launcher", STYLE, CW_USEDEFAULT, CW_USEDEFAULT,
                            r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    for (i = 0; i < ROWS; i++) g_btn[i] = Control(L"BUTTON", L"", 0, WIN_W - 124, ROW_Y(i) + 4, 104, 28, ID_ROW + i);
    g_windowed = Control(L"BUTTON", L"Run in a 1280 x 720 window", BS_AUTOCHECKBOX, 20, OPT_Y, 400, 22, ID_WINDOWED);
    g_nomods = Control(L"BUTTON", L"Start without mods (BepInEx)", BS_AUTOCHECKBOX, 20, OPT_Y + 26, 400, 22, ID_NOMODS);
    g_spoof = Control(L"BUTTON", L"Tell the game it is on Windows 10 (try this if it will not start)", BS_AUTOCHECKBOX, 20, OPT_Y + 52, 440, 22, ID_SPOOF);
    g_steamvx = Control(L"BUTTON", L"Steam won't start?", 0, 20, WIN_H - 40, 130, 28, ID_STEAMVX);
    Control(L"BUTTON", L"Check again", 0, WIN_W - 336, WIN_H - 40, 100, 28, ID_RECHECK);
    Control(L"BUTTON", L"Copy report", 0, WIN_W - 228, WIN_H - 40, 100, 28, ID_REPORT);
    Control(L"BUTTON", L"Open logs", 0, WIN_W - 120, WIN_H - 40, 100, 28, ID_LOGS);
    g_play = Control(L"BUTTON", L"Play", BS_DEFPUSHBUTTON, WIN_W - 160, OPT_Y + 4, 140, 54, ID_PLAY);
    SendMessageW(g_play, WM_SETFONT, (WPARAM)g_big, TRUE);
    SendMessageW(g_windowed, BM_SETCHECK, g_optWindowed != 0, 0);
    SendMessageW(g_nomods, BM_SETCHECK, g_optNoMods != 0, 0);
    SendMessageW(g_spoof, BM_SETCHECK, g_optSpoof != 0, 0);
    Refresh();
    ShowWindow(g_wnd, SW_SHOWNORMAL);
}

// Bonk7.exe /report <file>: write the check results to a file and exit. Exit code 0 = ready.
static int ReportMode(const WCHAR *file) {
    static WCHAR text[6000];
    static char utf8[18000];
    DWORD w;
    HANDLE h;
    BuildReport(text, COUNT(text));
    h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 2;
    WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, sizeof utf8, NULL, NULL);
    WriteFile(h, utf8, lstrlenA(utf8), &w, NULL);
    CloseHandle(h);
    return g_canPlay ? 0 : 1;
}

void Entry(void) {
    MSG msg;
    int argc = 0;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    GetModuleFileNameW(NULL, g_self, MAX_PATH);
    DirOf(g_self);
    COPY(g_ini, g_self);
    APPEND(g_ini, L"\\Bonk7.ini");
    LoadLibraryW(L"comctl32.dll");   // resolved to version 6 by the manifest, for themed buttons
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    DetectOs();
#ifdef TEST_AS_WIN7
    g_os.dwMajorVersion = 6; g_os.dwMinorVersion = 1; g_os.dwBuildNumber = 7601; g_needVx = TRUE;
    {   // Read "HKLM" from a throwaway key so VxKex settings can be faked without touching the system.
        HKEY k;
        GpuLevel();
        if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Bonk7Test", 0, KEY_READ, &k)) RegOverridePredefKey(HKEY_LOCAL_MACHINE, k);
    }
#endif
    LoadOptions();
    Scan();
#ifdef TEST_DOWNLOAD
    {
        WCHAR f[MAX_PATH];
        const WCHAR *e = GetInstaller(f);
        COPY(g_status, e ? e : f);
        ExitProcess(ReportMode(argv[2]));
    }
#endif
    if (argc == 3 && !lstrcmpiW(argv[1], L"/report")) ExitProcess(ReportMode(argv[2]));
    MakeWindow();
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (IsDialogMessageW(g_wnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    ExitProcess(0);
}
