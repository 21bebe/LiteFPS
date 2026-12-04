// LiteFPS - 軽量FPSオーバーレイ
// FPSはETW(DXGI / D3D9 / DxgKrnl のPresentイベント)で計測。ゲームへの注入は一切しない。
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <evntrace.h>
#include <evntcons.h>
#include <psapi.h>
#include <string>
#include <vector>
#include <algorithm>
#include <cwchar>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <cstdarg>
#include <cmath>

// ---------------------------------------------------------------- 設定
enum { SHOW_FPS = 1, SHOW_FT = 2, SHOW_LOW = 4, SHOW_CPU = 8, SHOW_GPU = 16, SHOW_GPUTEMP = 32 };
enum { MODE_AUTO = 0, MODE_LIST = 1 };
static const wchar_t* kPosNames[] = { L"左上", L"上中央", L"右上", L"左下", L"右下" };
static const wchar_t* kSizeNames[] = { L"小", L"中", L"大" };
static const int kSizePx[] = { 15, 19, 25 };

struct Settings {
    int mode = MODE_AUTO;
    int pos = 0;
    int size = 1;
    int show = SHOW_FPS;
    bool visible = true;
    bool allMonitors = false;  // サブモニタのゲームでも表示
    std::vector<std::wstring> games;      // 登録ゲーム (登録ゲームのみモードで使う)
    std::vector<std::wstring> blacklist;  // 表示しないアプリ (どのモードでも優先)
} g_cfg;

static wchar_t g_iniPath[MAX_PATH];
static wchar_t g_logPath[MAX_PATH];
static bool g_debug = false;
static bool g_forceKernel = false;  // デバッグ用: DxgKrnl経路だけで計測
static wchar_t g_exePath[MAX_PATH];

// exe名のリストは ini に "a.exe|b.exe" の形で保存する
static void LoadList(const wchar_t* key, std::vector<std::wstring>& v) {
    wchar_t buf[8192];
    GetPrivateProfileStringW(L"LiteFPS", key, L"", buf, 8192, g_iniPath);
    v.clear();
    std::wstring cur;
    for (const wchar_t* p = buf; ; p++) {
        if (*p == L'|' || *p == 0) { if (!cur.empty()) v.push_back(cur); cur.clear(); if (!*p) break; }
        else cur += *p;
    }
}
static void SaveList(const wchar_t* key, const std::vector<std::wstring>& v) {
    std::wstring j;
    for (auto& g : v) { if (!j.empty()) j += L'|'; j += g; }
    WritePrivateProfileStringW(L"LiteFPS", key, j.c_str(), g_iniPath);
}

static void LoadSettings() {
    g_cfg.mode = GetPrivateProfileIntW(L"LiteFPS", L"mode", MODE_AUTO, g_iniPath);
    g_cfg.pos = GetPrivateProfileIntW(L"LiteFPS", L"pos", 0, g_iniPath) % 5;
    g_cfg.size = GetPrivateProfileIntW(L"LiteFPS", L"size", 1, g_iniPath) % 3;
    g_cfg.show = GetPrivateProfileIntW(L"LiteFPS", L"show", SHOW_FPS, g_iniPath);
    g_cfg.visible = GetPrivateProfileIntW(L"LiteFPS", L"visible", 1, g_iniPath) != 0;
    g_cfg.allMonitors = GetPrivateProfileIntW(L"LiteFPS", L"all_monitors", 0, g_iniPath) != 0;
    g_debug = GetPrivateProfileIntW(L"LiteFPS", L"debug", 0, g_iniPath) != 0;
    g_forceKernel = GetPrivateProfileIntW(L"LiteFPS", L"force_kernel", 0, g_iniPath) != 0;
    LoadList(L"games", g_cfg.games);
    LoadList(L"blacklist", g_cfg.blacklist);
}

static void SaveSettings() {
    wchar_t n[32];
    swprintf(n, 32, L"%d", g_cfg.mode);  WritePrivateProfileStringW(L"LiteFPS", L"mode", n, g_iniPath);
    swprintf(n, 32, L"%d", g_cfg.pos);   WritePrivateProfileStringW(L"LiteFPS", L"pos", n, g_iniPath);
    swprintf(n, 32, L"%d", g_cfg.size);  WritePrivateProfileStringW(L"LiteFPS", L"size", n, g_iniPath);
    swprintf(n, 32, L"%d", g_cfg.show);  WritePrivateProfileStringW(L"LiteFPS", L"show", n, g_iniPath);
    WritePrivateProfileStringW(L"LiteFPS", L"visible", g_cfg.visible ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"LiteFPS", L"all_monitors", g_cfg.allMonitors ? L"1" : L"0", g_iniPath);
    SaveList(L"games", g_cfg.games);
    SaveList(L"blacklist", g_cfg.blacklist);
}

static bool InList(const std::vector<std::wstring>& v, const std::wstring& exe) {
    return std::find(v.begin(), v.end(), exe) != v.end();
}
static bool IsRegistered(const std::wstring& exe) { return InList(g_cfg.games, exe); }
static bool IsBlacklisted(const std::wstring& exe) { return InList(g_cfg.blacklist, exe); }
static bool ToggleIn(std::vector<std::wstring>& v, const std::wstring& exe) {  // 戻り値: 追加後ならtrue
    auto it = std::find(v.begin(), v.end(), exe);
    if (it != v.end()) { v.erase(it); SaveSettings(); return false; }
    v.push_back(exe); SaveSettings(); return true;
}
static bool ToggleGame(const std::wstring& exe) { return ToggleIn(g_cfg.games, exe); }
static bool ToggleBlacklist(const std::wstring& exe) { return ToggleIn(g_cfg.blacklist, exe); }

// ---------------------------------------------------------------- フレーム記録
constexpr int RING = 1024;   // 1プロセス・1ソースあたりの保持フレーム数
constexpr int MAXT = 16;     // 同時に追跡するプロセス数
struct Ring {
    UINT64 ts[RING];
    UINT32 head, count;
    void push(UINT64 t) { ts[head] = t; head = (head + 1) % RING; if (count < RING) count++; }
    UINT64 newest() const { return count ? ts[(head + RING - 1) % RING] : 0; }
    void reset() { head = count = 0; }
};
// ソース 0: DXGI/D3D9(ランタイム)  1: DxgKrnl Present  2: DxgKrnl PresentHistory(Vulkan/OpenGL等)
struct Track { DWORD pid; UINT64 last; Ring r[3]; };
static Track g_tr[MAXT];
static SRWLOCK g_lock = SRWLOCK_INIT;
static LARGE_INTEGER g_freq;

static void RecordFrame(DWORD pid, int src, UINT64 t) {
    AcquireSRWLockExclusive(&g_lock);
    Track* tr = nullptr; Track* old = &g_tr[0];
    for (auto& x : g_tr) {
        if (x.pid == pid) { tr = &x; break; }
        if (x.last < old->last) old = &x;
    }
    if (!tr) { tr = old; tr->pid = pid; for (auto& r : tr->r) r.reset(); }
    tr->r[src].push(t);
    tr->last = t;
    ReleaseSRWLockExclusive(&g_lock);
}

static UINT64 Now() { LARGE_INTEGER n; QueryPerformanceCounter(&n); return (UINT64)n.QuadPart; }

static int RecentCount(const Ring& r, UINT64 since) {
    int c = 0;
    for (UINT32 i = 0; i < r.count; i++) {
        if (r.ts[(r.head + RING - 1 - i) % RING] < since) break;
        c++;
    }
    return c;
}

struct Stats { bool valid; double fps, ft, low; };

// デバッグログ (ini に debug=1 で有効)。1MBを超えたら作り直す
static void DebugLog(const wchar_t* fmt, ...) {
    if (!g_debug) return;
    wchar_t line[1024];
    va_list ap; va_start(ap, fmt); vswprintf(line, 1024, fmt, ap); va_end(ap);
    SYSTEMTIME t; GetLocalTime(&t);
    char out[3072];
    int n = sprintf(out, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    n += WideCharToMultiByte(CP_UTF8, 0, line, -1, out + n, (int)sizeof(out) - n - 2, nullptr, nullptr) - 1;
    out[n++] = 13; out[n++] = 10;
    WIN32_FILE_ATTRIBUTE_DATA fa;
    bool big = GetFileAttributesExW(g_logPath, GetFileExInfoStandard, &fa) && fa.nFileSizeLow > 1024 * 1024;
    HANDLE h = CreateFileW(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, big ? CREATE_ALWAYS : OPEN_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w; WriteFile(h, out, n, &w, nullptr); CloseHandle(h);
}

static Stats GetStats(DWORD pid) {
    static UINT64 buf[RING];
    Stats s{ false, 0, 0, 0 };
    UINT64 now = Now(), f = (UINT64)g_freq.QuadPart;
    UINT64 since = now > 3 * f ? now - 3 * f : 0;
    int n = 0;
    AcquireSRWLockShared(&g_lock);
    for (auto& t : g_tr) {
        if (t.pid != pid) continue;
        const Ring* best = nullptr;
        if (!g_forceKernel && RecentCount(t.r[0], since) > 1) best = &t.r[0];
        else {
            int c1 = RecentCount(t.r[1], since), c2 = RecentCount(t.r[2], since);
            if (std::max(c1, c2) > 1) best = c1 >= c2 ? &t.r[1] : &t.r[2];
        }
        if (best) {
            n = (int)best->count;
            for (int i = 0; i < n; i++) buf[i] = best->ts[(best->head + RING - n + i) % RING];
        }
        break;
    }
    ReleaseSRWLockShared(&g_lock);
    if (n < 2) return s;

    UINT64 newest = buf[n - 1];
    // FPS: 最新フレームから遡って1秒間
    int first = n - 1;
    while (first > 0 && buf[first - 1] + f >= newest) first--;
    int k = n - 1 - first;
    // 起動直後などフレームが少なすぎる時は表示しない (2枚だけだと異常値になる)
    if (k < 2 || (newest - buf[first]) * 10 < f) return s;
    s.fps = (double)k * f / (double)(newest - buf[first]);
    s.ft = 1000.0 / s.fps;
    // 1% Low: 直近約5秒のフレーム間隔のうち、遅い方から1%の平均
    std::vector<UINT64> d;
    d.reserve(n);
    for (int i = n - 1; i > 0 && buf[i] + 5 * f >= newest; i--) d.push_back(buf[i] - buf[i - 1]);
    if (d.size() >= 10) {
        size_t m = std::max<size_t>(1, d.size() / 100);
        std::nth_element(d.begin(), d.begin() + (m - 1), d.end(), std::greater<UINT64>());
        std::sort(d.begin(), d.begin() + m, std::greater<UINT64>());
        double avg = 0; for (size_t i = 0; i < m; i++) avg += (double)d[i];
        avg /= m;
        s.low = f / avg;
    } else s.low = s.fps;
    s.valid = true;
    return s;
}

// ---------------------------------------------------------------- ETW
static const GUID kDXGI = { 0xCA11C036, 0x0102, 0x4A2D, { 0xA6, 0xAD, 0xF0, 0x3C, 0xFE, 0xD5, 0xD3, 0xC9 } };
static const GUID kD3D9 = { 0x783ACA0A, 0x790E, 0x4D7F, { 0x84, 0x51, 0xAA, 0x85, 0x05, 0x11, 0xC6, 0xB9 } };
static const GUID kDXGK = { 0x802EC45A, 0x1E99, 0x4B83, { 0x99, 0x20, 0x87, 0xC9, 0x82, 0x77, 0xBA, 0x9D } };
static const wchar_t kSessionName[] = L"LiteFPS_Session";

struct SessionProps { EVENT_TRACE_PROPERTIES p; wchar_t name[64]; };
static TRACEHANDLE g_session = 0;
static TRACEHANDLE g_trace = (TRACEHANDLE)INVALID_HANDLE_VALUE;
static DWORD g_selfPid;

static void InitProps(SessionProps& s) {
    ZeroMemory(&s, sizeof(s));
    s.p.Wnode.BufferSize = sizeof(s);
    s.p.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    s.p.Wnode.ClientContext = 1;  // QPC
    s.p.LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    s.p.BufferSize = 64;          // KB
    s.p.MinimumBuffers = 4;
    s.p.MaximumBuffers = 16;
    s.p.FlushTimer = 1;           // 秒
    s.p.LoggerNameOffset = offsetof(SessionProps, name);
}

static void WINAPI OnEvent(PEVENT_RECORD r) {
    const EVENT_HEADER& h = r->EventHeader;
    USHORT id = h.EventDescriptor.Id;
    int src = -1;
    if (IsEqualGUID(h.ProviderId, kDXGI)) { if (id == 42 || id == 55) src = 0; }
    else if (IsEqualGUID(h.ProviderId, kD3D9)) { if (id == 1) src = 0; }
    else if (IsEqualGUID(h.ProviderId, kDXGK)) {
        if (id == 184) src = 1;
        else if (id == 171 || id == 215) src = 2;
    }
    if (src < 0 || h.ProcessId == 0 || h.ProcessId == g_selfPid) return;
    RecordFrame(h.ProcessId, src, (UINT64)h.TimeStamp.QuadPart);
}

struct EventIdFilter { BOOLEAN FilterIn; UCHAR Reserved; USHORT Count; USHORT Events[8]; };

static void EnableProvider(const GUID& g, ULONGLONG kw, std::initializer_list<USHORT> ids) {
    EventIdFilter f{};
    f.FilterIn = TRUE;
    for (USHORT i : ids) f.Events[f.Count++] = i;
    EVENT_FILTER_DESCRIPTOR d{};
    d.Ptr = (ULONGLONG)(ULONG_PTR)&f;
    d.Size = (ULONG)(4 + f.Count * sizeof(USHORT));
    d.Type = 0x80000200;  // EVENT_FILTER_TYPE_EVENT_ID
    ENABLE_TRACE_PARAMETERS p{};
    p.Version = 2;
    p.EnableFilterDesc = &d;
    p.FilterDescCount = 1;
    ULONG st = EnableTraceEx2(g_session, &g, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION, kw, 0, 0, &p);
    if (st != ERROR_SUCCESS)  // フィルタ非対応時はフィルタなしで
        EnableTraceEx2(g_session, &g, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION, kw, 0, 0, nullptr);
}

static DWORD WINAPI TraceThread(LPVOID) {
    ProcessTrace(&g_trace, 1, nullptr, nullptr);
    return 0;
}

static void StopEtw() {
    SessionProps s; InitProps(s);
    ControlTraceW(0, kSessionName, &s.p, EVENT_TRACE_CONTROL_STOP);
    if (g_trace != (TRACEHANDLE)INVALID_HANDLE_VALUE) { CloseTrace(g_trace); g_trace = (TRACEHANDLE)INVALID_HANDLE_VALUE; }
}

static ULONG StartEtw() {
    SessionProps s; InitProps(s);
    ULONG st = StartTraceW(&g_session, kSessionName, &s.p);
    if (st == ERROR_ALREADY_EXISTS) {  // 前回の異常終了で残ったセッション
        StopEtw();
        InitProps(s);
        st = StartTraceW(&g_session, kSessionName, &s.p);
    }
    if (st != ERROR_SUCCESS) return st;
    EnableProvider(kDXGI, 0, { 42, 55 });
    EnableProvider(kD3D9, 0, { 1 });
    EnableProvider(kDXGK, 0x8000000, { 184, 171, 215 });

    EVENT_TRACE_LOGFILEW lf{};
    lf.LoggerName = (LPWSTR)kSessionName;
    lf.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    lf.EventRecordCallback = OnEvent;
    g_trace = OpenTraceW(&lf);
    if (g_trace == (TRACEHANDLE)INVALID_HANDLE_VALUE) { st = GetLastError(); StopEtw(); return st ? st : 1; }
    HANDLE th = CreateThread(nullptr, 0, TraceThread, nullptr, 0, nullptr);
    if (th) CloseHandle(th);
    return ERROR_SUCCESS;
}

// ---------------------------------------------------------------- CPU / GPU センサー
static bool g_cpuInit = false;
static ULONGLONG g_cpuIdle, g_cpuTotal;
static double g_cpuUsage = 0;
static ULONGLONG FtToU(const FILETIME& f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; }
static void UpdateCpu() {
    FILETIME i, k, u;
    if (!GetSystemTimes(&i, &k, &u)) return;
    ULONGLONG idle = FtToU(i), total = FtToU(k) + FtToU(u);
    if (g_cpuInit && total > g_cpuTotal) {
        ULONGLONG dt = total - g_cpuTotal, di = idle - g_cpuIdle;
        g_cpuUsage = 100.0 * (double)(dt - std::min(di, dt)) / (double)dt;
    }
    g_cpuIdle = idle; g_cpuTotal = total; g_cpuInit = true;
}

// AMD ADL (atiadlxx.dll)
struct AdlAdapterInfo {
    int iSize, iAdapterIndex; char strUDID[256]; int iBusNumber, iDeviceNumber, iFunctionNumber, iVendorID;
    char strAdapterName[256], strDisplayName[256]; int iPresent, iExist;
    char strDriverPath[256], strDriverPathExt[256], strPNPString[256]; int iOSDisplayIndex;
};
struct AdlSensor { int supported, value; };
struct AdlPMLog { int size; AdlSensor sensors[256]; };
typedef void* (__stdcall* AdlAllocCb)(int);
typedef int (*AdlCreate_t)(AdlAllocCb, int, void**);
typedef int (*AdlNum_t)(void*, int*);
typedef int (*AdlInfo_t)(void*, AdlAdapterInfo*, int);
typedef int (*AdlPM_t)(void*, int, AdlPMLog*);
static void* __stdcall AdlAlloc(int n) { return malloc(n); }

static int g_gpuState = 0;  // 0:未初期化 1:OK -1:非対応
static void* g_adlCtx = nullptr;
static AdlPM_t g_adlPM = nullptr;
static int g_adlIndex = -1;
static int g_gpuUsage = -1, g_gpuTemp = -1;

static void InitGpu() {
    g_gpuState = -1;
    HMODULE h = LoadLibraryW(L"atiadlxx.dll");
    if (!h) return;
    auto create = (AdlCreate_t)GetProcAddress(h, "ADL2_Main_Control_Create");
    auto num = (AdlNum_t)GetProcAddress(h, "ADL2_Adapter_NumberOfAdapters_Get");
    auto info = (AdlInfo_t)GetProcAddress(h, "ADL2_Adapter_AdapterInfo_Get");
    g_adlPM = (AdlPM_t)GetProcAddress(h, "ADL2_New_QueryPMLogData_Get");
    if (!create || !num || !info || !g_adlPM) return;
    if (create(AdlAlloc, 1, &g_adlCtx) != 0) return;
    int n = 0;
    if (num(g_adlCtx, &n) != 0 || n <= 0) return;
    std::vector<AdlAdapterInfo> ai(n);
    for (auto& a : ai) { ZeroMemory(&a, sizeof(a)); a.iSize = sizeof(a); }
    if (info(g_adlCtx, ai.data(), n * (int)sizeof(AdlAdapterInfo)) != 0) return;
    for (auto& a : ai) {
        AdlPMLog log{}; log.size = sizeof(log);
        if (g_adlPM(g_adlCtx, a.iAdapterIndex, &log) == 0 && (log.sensors[8].supported || log.sensors[19].supported)) {
            g_adlIndex = a.iAdapterIndex; g_gpuState = 1; return;
        }
    }
}

static void UpdateGpu() {
    if (g_gpuState == 0) InitGpu();
    if (g_gpuState != 1) return;
    AdlPMLog log{}; log.size = sizeof(log);
    if (g_adlPM(g_adlCtx, g_adlIndex, &log) != 0) return;
    g_gpuUsage = log.sensors[19].supported ? log.sensors[19].value : -1;  // PMLOG_INFO_ACTIVITY_GFX
    g_gpuTemp = log.sensors[8].supported ? log.sensors[8].value : -1;     // PMLOG_TEMPERATURE_EDGE
}

// ---------------------------------------------------------------- 自動起動 (タスクスケジューラ)
static const wchar_t kTaskName[] = L"LiteFPS";

static DWORD RunHidden(const std::wstring& cmd) {
    STARTUPINFOW si{ sizeof(si) }; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring c = cmd;
    if (!CreateProcessW(nullptr, &c[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return (DWORD)-1;
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return code;
}

static bool AutostartEnabled() {
    return RunHidden(std::wstring(L"schtasks.exe /Query /TN \"") + kTaskName + L"\"") == 0;
}

static std::wstring XmlEscape(const std::wstring& s) {
    std::wstring r;
    for (wchar_t c : s) {
        if (c == L'&') r += L"&amp;"; else if (c == L'<') r += L"&lt;"; else if (c == L'>') r += L"&gt;"; else r += c;
    }
    return r;
}

static bool SetAutostart(bool on) {
    if (!on) return RunHidden(std::wstring(L"schtasks.exe /Delete /F /TN \"") + kTaskName + L"\"") == 0;
    wchar_t user[256] = L"", dom[256] = L"";
    GetEnvironmentVariableW(L"USERNAME", user, 256);
    GetEnvironmentVariableW(L"USERDOMAIN", dom, 256);
    std::wstring uid = XmlEscape(std::wstring(dom) + L"\\" + user);
    std::wstring xml =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">"
        L"<RegistrationInfo><Description>LiteFPS FPS overlay</Description></RegistrationInfo>"
        L"<Triggers><LogonTrigger><Enabled>true</Enabled><UserId>" + uid + L"</UserId><Delay>PT5S</Delay></LogonTrigger></Triggers>"
        L"<Principals><Principal id=\"Author\"><UserId>" + uid + L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>"
        L"<Settings><MultipleInstancesPolicy>Parallel</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>5</Priority></Settings>"
        L"<Actions Context=\"Author\"><Exec><Command>\"" + XmlEscape(g_exePath) + L"\"</Command></Exec></Actions></Task>";
    wchar_t tmp[MAX_PATH], file[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    swprintf(file, MAX_PATH, L"%lsLiteFPS_task.xml", tmp);
    HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w; WORD bom = 0xFEFF;
    WriteFile(h, &bom, 2, &w, nullptr);
    WriteFile(h, xml.data(), (DWORD)(xml.size() * sizeof(wchar_t)), &w, nullptr);
    CloseHandle(h);
    bool ok = RunHidden(std::wstring(L"schtasks.exe /Create /F /TN \"") + kTaskName + L"\" /XML \"" + file + L"\"") == 0;
    DeleteFileW(file);
    return ok;
}

// ---------------------------------------------------------------- オーバーレイ
#define WM_TRAY (WM_APP + 1)
enum {
    HK_TOGGLE = 1, HK_GAME = 2, HK_POS = 3, HK_BLOCK = 4,
    ID_VISIBLE = 100, ID_MODE_AUTO, ID_MODE_LIST, ID_AUTOSTART, ID_EXIT, ID_ALLMON,
    ID_SHOW_BASE = 200,   // + bit index
    ID_POS_BASE = 300,    // + pos
    ID_SIZE_BASE = 400,   // + size
    ID_GAME_BASE = 1000,  // + index
    ID_BL_BASE = 2000,    // + index (表示しないアプリ)
};

struct Line { std::wstring label, value; COLORREF color; };
static HWND g_main, g_overlay;
static HFONT g_font;
static int g_fontSize = -1;
static std::vector<Line> g_lines;
static std::wstring g_toast;
static ULONGLONG g_toastUntil = 0;
static NOTIFYICONDATAW g_nid;
static UINT g_msgTaskbarCreated;
static bool g_autostart = false;
static std::vector<std::wstring> g_menuGames, g_menuBlock;
static std::wstring g_selfExe;
static int g_pad, g_lineH;

static std::wstring ExeName(DWORD pid) {
    std::wstring r;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return r;
    wchar_t p[MAX_PATH * 2]; DWORD n = MAX_PATH * 2;
    if (QueryFullProcessImageNameW(h, 0, p, &n)) {
        const wchar_t* b = wcsrchr(p, L'\\');
        r = b ? b + 1 : p;
        CharLowerBuffW(&r[0], (DWORD)r.size());
    }
    CloseHandle(h);
    return r;
}

static void Toast(const std::wstring& s) { g_toast = s; g_toastUntil = GetTickCount64() + 2000; }

static void EnsureFont() {
    if (g_fontSize == g_cfg.size && g_font) return;
    if (g_font) DeleteObject(g_font);
    HDC dc = GetDC(nullptr);
    int dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(nullptr, dc);
    int px = MulDiv(kSizePx[g_cfg.size], dpi, 96);
    g_font = CreateFontW(-px, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         ANTIALIASED_QUALITY, FIXED_PITCH, L"Consolas");
    g_fontSize = g_cfg.size;
    g_pad = std::max(4, px / 3);
    g_lineH = px + std::max(2, px / 6);
}

static void Fmt(std::wstring& out, const wchar_t* f, double v) { wchar_t b[64]; swprintf(b, 64, f, v); out = b; }

static void BuildLines(const Stats* st) {
    g_lines.clear();
    const COLORREF white = RGB(235, 235, 235);
    if (st) {
        if (g_cfg.show & SHOW_FPS) {
            Line l{ L"FPS", L"--", white };
            if (st->valid) {
                Fmt(l.value, L"%.0f", st->fps);
                double shown = floor(st->fps + 0.5);  // 表示値で色を決める (59.97 → 60 は緑)
                l.color = shown >= 60 ? RGB(90, 230, 120) : shown >= 30 ? RGB(240, 200, 60) : RGB(245, 90, 80);
            }
            g_lines.push_back(l);
        }
        if (g_cfg.show & SHOW_FT) {
            Line l{ L"FT", L"--", white };
            if (st->valid) { Fmt(l.value, L"%.1f", st->ft); l.value += L"ms"; }
            g_lines.push_back(l);
        }
        if (g_cfg.show & SHOW_LOW) {
            Line l{ L"1%L", L"--", white };
            if (st->valid) Fmt(l.value, L"%.0f", st->low);
            g_lines.push_back(l);
        }
        if (g_cfg.show & SHOW_CPU) {
            Line l{ L"CPU", L"", white };
            Fmt(l.value, L"%.0f%%", g_cpuUsage);
            g_lines.push_back(l);
        }
        if (g_cfg.show & (SHOW_GPU | SHOW_GPUTEMP)) {
            Line l{ L"GPU", L"", white };
            wchar_t b[64] = L"";
            if (g_gpuState != 1) wcscpy(b, L"N/A");
            else {
                if ((g_cfg.show & SHOW_GPU) && g_gpuUsage >= 0) swprintf(b, 64, L"%d%%", g_gpuUsage);
                if ((g_cfg.show & SHOW_GPUTEMP) && g_gpuTemp >= 0) {
                    size_t len = wcslen(b);
                    swprintf(b + len, 64 - len, L"%ls%d°C", len ? L" " : L"", g_gpuTemp);
                }
            }
            l.value = b;
            g_lines.push_back(l);
        }
    }
    if (!g_toast.empty()) g_lines.insert(g_lines.begin(), Line{ L"", g_toast, RGB(120, 200, 255) });
}

// 背景なし: 文字 + 黒い縁取りだけを、ピクセル単位の透明度付きで描く (UpdateLayeredWindow)
struct Seg { std::wstring text; int x, y; COLORREF color; };

static RECT g_area;  // オーバーレイを置く範囲 (ゲーム画面。ゲームがない時はメインモニタ)

static void LayoutOverlay() {
    EnsureFont();
    const int o = std::max(1, g_lineH / 12);   // 縁取りの太さ
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HGDIOBJ of = SelectObject(mem, g_font);

    // 各行の文字幅を測って配置を決める
    int lw = 0, vw = 0, full = 0;
    for (auto& l : g_lines) {
        SIZE a{}, b{};
        GetTextExtentPoint32W(mem, l.value.c_str(), (int)l.value.size(), &b);
        if (l.label.empty()) { full = std::max(full, (int)b.cx); continue; }
        GetTextExtentPoint32W(mem, l.label.c_str(), (int)l.label.size(), &a);
        lw = std::max(lw, (int)a.cx); vw = std::max(vw, (int)b.cx);
    }
    const int gap = g_lineH / 2;
    const int w = std::max(lw + gap + vw, full) + o * 2 + 2;
    const int h = (int)g_lines.size() * g_lineH + o * 2 + 2;

    std::vector<Seg> segs;
    int y = o + 1;
    for (auto& l : g_lines) {
        if (l.label.empty()) segs.push_back({ l.value, o + 1, y, l.color });
        else {
            SIZE b{};
            GetTextExtentPoint32W(mem, l.value.c_str(), (int)l.value.size(), &b);
            segs.push_back({ l.label, o + 1, y, RGB(205, 205, 205) });
            segs.push_back({ l.value, w - o - 1 - (int)b.cx, y, l.color });
        }
        y += g_lineH;
    }

    // 32bit DIB に「縁取りマスク」「文字マスク」を順に描き、合成する
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void* bitsV = nullptr;
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bitsV, nullptr, 0);
    HGDIOBJ ob = SelectObject(mem, dib);
    BYTE* bits = (BYTE*)bitsV;
    const size_t npx = (size_t)w * h;
    RECT all{ 0, 0, w, h };
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, RGB(255, 255, 255));
    GdiFlush();

    std::vector<BYTE> outline(npx), text(npx);
    FillRect(mem, &all, (HBRUSH)GetStockObject(BLACK_BRUSH));
    for (auto& s : segs)
        for (int dy = -o; dy <= o; dy++)
            for (int dx = -o; dx <= o; dx++)
                if (dx || dy) TextOutW(mem, s.x + dx, s.y + dy, s.text.c_str(), (int)s.text.size());
    GdiFlush();
    for (size_t i = 0; i < npx; i++) outline[i] = bits[i * 4 + 1];

    FillRect(mem, &all, (HBRUSH)GetStockObject(BLACK_BRUSH));
    for (auto& s : segs) TextOutW(mem, s.x, s.y, s.text.c_str(), (int)s.text.size());
    GdiFlush();
    for (size_t i = 0; i < npx; i++) text[i] = bits[i * 4 + 1];

    // ピクセルごとの文字色 (セグメントの矩形で塗り分け)
    std::vector<COLORREF> color(npx, RGB(255, 255, 255));
    for (auto& s : segs) {
        SIZE sz{};
        GetTextExtentPoint32W(mem, s.text.c_str(), (int)s.text.size(), &sz);
        for (int yy = std::max(0, s.y - o); yy < std::min(h, s.y + (int)sz.cy + o); yy++)
            for (int xx = std::max(0, s.x - o); xx < std::min(w, s.x + (int)sz.cx + o); xx++)
                color[(size_t)yy * w + xx] = s.color;
    }

    // 合成 (乗算済みアルファ): 縁取りは黒・不透明度85%、その上に文字
    for (size_t i = 0; i < npx; i++) {
        unsigned at = text[i], ao = outline[i] * 217 / 255;
        unsigned a = at + ao * (255 - at) / 255;
        COLORREF c = color[i];
        bits[i * 4 + 0] = (BYTE)(GetBValue(c) * at / 255);
        bits[i * 4 + 1] = (BYTE)(GetGValue(c) * at / 255);
        bits[i * 4 + 2] = (BYTE)(GetRValue(c) * at / 255);
        bits[i * 4 + 3] = (BYTE)a;
    }

    RECT m = g_area;
    int margin = g_pad, x, py;
    switch (g_cfg.pos) {
        case 0: x = m.left + margin; py = m.top + margin; break;
        case 1: x = (m.left + m.right - w) / 2; py = m.top + margin; break;
        case 2: x = m.right - w - margin; py = m.top + margin; break;
        case 3: x = m.left + margin; py = m.bottom - h - margin; break;
        default: x = m.right - w - margin; py = m.bottom - h - margin; break;
    }
    POINT dst{ x, py }, src{ 0, 0 };
    SIZE size{ w, h };
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_overlay, screen, &dst, &size, mem, &src, 0, &bf, ULW_ALPHA);
    SetWindowPos(g_overlay, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);

    SelectObject(mem, ob);
    SelectObject(mem, of);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

static bool IsShellWindow(HWND w) {
    wchar_t cls[64];
    GetClassNameW(w, cls, 64);
    return !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd") ||
           !wcscmp(cls, L"Shell_SecondaryTrayWnd");
}

static std::wstring ExeName(DWORD pid);
static void DebugDump(HWND fg, DWORD pid, bool onPrimary, bool fullscreen, bool show, const Stats& st) {
    if (!g_debug) return;
    static ULONGLONG lastDump = 0;
    ULONGLONG nowMs = GetTickCount64();
    if (nowMs - lastDump < 1000) return;
    lastDump = nowMs;
    wchar_t title[128] = L""; if (fg) GetWindowTextW(fg, title, 128);
    DebugLog(L"fg pid=%lu exe=%ls title=\"%ls\" primary=%d fullscreen=%d show=%d mode=%d | fps=%.1f ft=%.2f low=%.1f valid=%d | cpu=%.0f gpu=%d temp=%d",
             pid, ExeName(pid).c_str(), title, onPrimary, fullscreen, show, g_cfg.mode, st.fps, st.ft, st.low, st.valid, g_cpuUsage, g_gpuUsage, g_gpuTemp);
    UINT64 now = Now(), since = now - (UINT64)g_freq.QuadPart;
    AcquireSRWLockShared(&g_lock);
    for (auto& t : g_tr) {
        if (!t.pid || t.last < since) continue;
        DebugLog(L"   pid=%lu  frames/1s  dxgi+d3d9=%d  kmt_present=%d  present_history=%d",
                 t.pid, RecentCount(t.r[0], since), RecentCount(t.r[1], since), RecentCount(t.r[2], since));
    }
    ReleaseSRWLockShared(&g_lock);
}

static void Tick() {
    if (!g_toast.empty() && GetTickCount64() > g_toastUntil) g_toast.clear();
    if (g_cfg.show & SHOW_CPU) UpdateCpu();

    HMONITOR primary = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    HWND fg = GetForegroundWindow();
    bool show = false, fullscreen = false;
    DWORD pid = 0;
    Stats st{};
    if (fg) GetWindowThreadProcessId(fg, &pid);
    HMONITOR mon = fg ? MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) : primary;
    bool onPrimary = mon == primary;
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    if (g_cfg.visible && fg && fg != g_overlay && fg != g_main && !IsShellWindow(fg) && (onPrimary || g_cfg.allMonitors)) {
        if (IsBlacklisted(ExeName(pid))) {
            // 表示しないアプリ
        } else if (g_cfg.mode == MODE_LIST) {
            std::wstring exe = ExeName(pid);
            if (!exe.empty() && IsRegistered(exe)) { show = true; st = GetStats(pid); }
        } else {
            RECT r; GetWindowRect(fg, &r);
            const RECT& m = mi.rcMonitor;
            const int tol = 4;  // モニタ座標が1px程度ずれている環境があるため少し許容
            fullscreen = r.left <= m.left + tol && r.top <= m.top + tol && r.right >= m.right - tol && r.bottom >= m.bottom - tol;
            if (fullscreen) {
                st = GetStats(pid);
                if (st.valid) {
                    std::wstring exe = ExeName(pid);
                    show = exe != L"explorer.exe" && exe != L"dwm.exe";
                }
            }
        }
    }
    if (show && (g_cfg.show & (SHOW_GPU | SHOW_GPUTEMP))) UpdateGpu();
    // 置き場所: ゲームの描画領域 (クライアント領域) の角。画面外にはみ出す部分は除く
    if (show) {
        RECT c; GetClientRect(fg, &c);
        POINT tl{ c.left, c.top }, br{ c.right, c.bottom };
        ClientToScreen(fg, &tl); ClientToScreen(fg, &br);
        RECT cr{ tl.x, tl.y, br.x, br.y };
        if (!IntersectRect(&g_area, &cr, &mi.rcMonitor)) g_area = mi.rcMonitor;
    } else {
        MONITORINFO pm{ sizeof(pm) };
        GetMonitorInfoW(primary, &pm);
        g_area = pm.rcMonitor;
    }
    DebugDump(fg, pid, onPrimary, fullscreen, show, st);

    if (show || !g_toast.empty()) {
        BuildLines(show ? &st : nullptr);
        LayoutOverlay();
    } else if (IsWindowVisible(g_overlay)) {
        ShowWindow(g_overlay, SW_HIDE);
    }
}

// ---------------------------------------------------------------- トレイ
static void AddTrayIcon() {
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_main;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(2), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy(g_nid.szTip, L"LiteFPS");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

static std::vector<std::wstring> RunningPresenters() {
    std::vector<DWORD> pids;
    UINT64 since = Now() - 3 * (UINT64)g_freq.QuadPart;
    AcquireSRWLockShared(&g_lock);
    for (auto& t : g_tr)
        if (t.pid && t.last >= since) pids.push_back(t.pid);
    ReleaseSRWLockShared(&g_lock);
    std::vector<std::wstring> r;
    for (DWORD p : pids) {
        std::wstring e = ExeName(p);
        if (e.empty() || e == L"dwm.exe" || e == g_selfExe) continue;
        if (std::find(r.begin(), r.end(), e) == r.end()) r.push_back(e);
    }
    std::sort(r.begin(), r.end());
    return r;
}

static void ShowMenu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (g_cfg.visible ? MF_CHECKED : 0), ID_VISIBLE, L"オーバーレイ表示\tCtrl+Alt+O");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);

    HMENU mode = CreatePopupMenu();
    AppendMenuW(mode, MF_STRING | (g_cfg.mode == MODE_AUTO ? MF_CHECKED : 0), ID_MODE_AUTO, L"全画面のゲームで自動表示");
    AppendMenuW(mode, MF_STRING | (g_cfg.mode == MODE_LIST ? MF_CHECKED : 0), ID_MODE_LIST, L"登録したゲームだけ表示");
    AppendMenuW(mode, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(mode, MF_STRING | (g_cfg.allMonitors ? MF_CHECKED : 0), ID_ALLMON, L"サブモニタのゲームでも表示");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)mode, L"表示モード");

    HMENU games = CreatePopupMenu();
    g_menuGames.clear();
    auto running = RunningPresenters();
    AppendMenuW(games, MF_STRING | MF_GRAYED, 0, running.empty() ? L"(描画中のアプリなし)" : L"描画中のアプリ (クリックで登録/解除)");
    for (auto& e : running) {
        AppendMenuW(games, MF_STRING | (IsRegistered(e) ? MF_CHECKED : 0), ID_GAME_BASE + g_menuGames.size(), e.c_str());
        g_menuGames.push_back(e);
    }
    AppendMenuW(games, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(games, MF_STRING | MF_GRAYED, 0, g_cfg.games.empty() ? L"(登録済みなし)" : L"登録済み (クリックで解除)");
    for (auto& e : g_cfg.games) {
        if (std::find(running.begin(), running.end(), e) != running.end()) continue;
        AppendMenuW(games, MF_STRING | MF_CHECKED, ID_GAME_BASE + g_menuGames.size(), e.c_str());
        g_menuGames.push_back(e);
    }
    AppendMenuW(games, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(games, MF_STRING | MF_GRAYED, 0, L"ゲーム中に Ctrl+Alt+G でも登録/解除");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)games, L"ゲーム登録");

    HMENU block = CreatePopupMenu();
    g_menuBlock.clear();
    AppendMenuW(block, MF_STRING | MF_GRAYED, 0, running.empty() ? L"(描画中のアプリなし)" : L"描画中のアプリ (クリックで追加/解除)");
    for (auto& e : running) {
        AppendMenuW(block, MF_STRING | (IsBlacklisted(e) ? MF_CHECKED : 0), ID_BL_BASE + g_menuBlock.size(), e.c_str());
        g_menuBlock.push_back(e);
    }
    AppendMenuW(block, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(block, MF_STRING | MF_GRAYED, 0, g_cfg.blacklist.empty() ? L"(表示しないアプリなし)" : L"表示しないアプリ (クリックで解除)");
    for (auto& e : g_cfg.blacklist) {
        if (std::find(running.begin(), running.end(), e) != running.end()) continue;
        AppendMenuW(block, MF_STRING | MF_CHECKED, ID_BL_BASE + g_menuBlock.size(), e.c_str());
        g_menuBlock.push_back(e);
    }
    AppendMenuW(block, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(block, MF_STRING | MF_GRAYED, 0, L"ゲーム中に Ctrl+Alt+B でも追加/解除");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)block, L"表示しないアプリ");

    HMENU items = CreatePopupMenu();
    const wchar_t* names[] = { L"FPS", L"フレームタイム", L"1% Low", L"CPU使用率", L"GPU使用率", L"GPU温度" };
    for (int i = 0; i < 6; i++)
        AppendMenuW(items, MF_STRING | ((g_cfg.show >> i) & 1 ? MF_CHECKED : 0), ID_SHOW_BASE + i, names[i]);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)items, L"表示項目");

    HMENU pos = CreatePopupMenu();
    for (int i = 0; i < 5; i++)
        AppendMenuW(pos, MF_STRING | (g_cfg.pos == i ? MF_CHECKED : 0), ID_POS_BASE + i, kPosNames[i]);
    AppendMenuW(pos, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(pos, MF_STRING | MF_GRAYED, 0, L"Ctrl+Alt+P で順番に切替");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)pos, L"位置");

    HMENU size = CreatePopupMenu();
    for (int i = 0; i < 3; i++)
        AppendMenuW(size, MF_STRING | (g_cfg.size == i ? MF_CHECKED : 0), ID_SIZE_BASE + i, kSizeNames[i]);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)size, L"文字サイズ");

    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g_autostart ? MF_CHECKED : 0), ID_AUTOSTART, L"Windows起動時に自動起動");
    AppendMenuW(m, MF_STRING, ID_EXIT, L"終了");

    POINT pt; GetCursorPos(&pt);
    SetForegroundWindow(g_main);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_main, nullptr);
    PostMessageW(g_main, WM_NULL, 0, 0);
    DestroyMenu(m);  // サブメニューも一緒に破棄される
}

static void OnCommand(int id) {
    if (id == ID_VISIBLE) { g_cfg.visible = !g_cfg.visible; Toast(g_cfg.visible ? L"表示 ON" : L"表示 OFF"); }
    else if (id == ID_MODE_AUTO) { g_cfg.mode = MODE_AUTO; Toast(L"全画面で自動表示"); }
    else if (id == ID_MODE_LIST) { g_cfg.mode = MODE_LIST; Toast(L"登録ゲームのみ表示"); }
    else if (id == ID_ALLMON) { g_cfg.allMonitors = !g_cfg.allMonitors; Toast(g_cfg.allMonitors ? L"全モニタで表示" : L"メインモニタだけ表示"); }
    else if (id >= ID_SHOW_BASE && id < ID_SHOW_BASE + 6) g_cfg.show ^= 1 << (id - ID_SHOW_BASE);
    else if (id >= ID_POS_BASE && id < ID_POS_BASE + 5) { g_cfg.pos = id - ID_POS_BASE; Toast(std::wstring(L"位置: ") + kPosNames[g_cfg.pos]); }
    else if (id >= ID_SIZE_BASE && id < ID_SIZE_BASE + 3) { g_cfg.size = id - ID_SIZE_BASE; Toast(std::wstring(L"サイズ: ") + kSizeNames[g_cfg.size]); }
    else if (id >= ID_GAME_BASE && id < ID_GAME_BASE + (int)g_menuGames.size()) {
        const std::wstring& e = g_menuGames[id - ID_GAME_BASE];
        Toast((ToggleGame(e) ? L"登録: " : L"解除: ") + e);
    }
    else if (id >= ID_BL_BASE && id < ID_BL_BASE + (int)g_menuBlock.size()) {
        const std::wstring& e = g_menuBlock[id - ID_BL_BASE];
        Toast((ToggleBlacklist(e) ? L"表示しない: " : L"表示する: ") + e);
    }
    else if (id == ID_AUTOSTART) {
        if (SetAutostart(!g_autostart)) g_autostart = !g_autostart;
        else MessageBoxW(g_main, L"自動起動の設定に失敗しました。", L"LiteFPS", MB_ICONWARNING);
    }
    else if (id == ID_EXIT) { DestroyWindow(g_main); return; }
    SaveSettings();
    Tick();
}

static void OnHotkey(int id) {
    if (id == HK_TOGGLE) { g_cfg.visible = !g_cfg.visible; Toast(g_cfg.visible ? L"表示 ON" : L"表示 OFF"); }
    else if (id == HK_POS) { g_cfg.pos = (g_cfg.pos + 1) % 5; Toast(std::wstring(L"位置: ") + kPosNames[g_cfg.pos]); }
    else if (id == HK_GAME) {
        HWND fg = GetForegroundWindow();
        DWORD pid = 0;
        if (fg) GetWindowThreadProcessId(fg, &pid);
        std::wstring e = pid ? ExeName(pid) : L"";
        if (e.empty() || e == L"explorer.exe" || e == g_selfExe) Toast(L"登録できないアプリです");
        else Toast((ToggleGame(e) ? L"登録: " : L"解除: ") + e);
    }
    else if (id == HK_BLOCK) {
        HWND fg = GetForegroundWindow();
        DWORD pid = 0;
        if (fg) GetWindowThreadProcessId(fg, &pid);
        std::wstring e = pid ? ExeName(pid) : L"";
        if (e.empty() || e == L"explorer.exe" || e == g_selfExe) Toast(L"このアプリは対象外です");
        else Toast((ToggleBlacklist(e) ? L"表示しない: " : L"表示する: ") + e);
    }
    SaveSettings();
    Tick();
}

static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TIMER:
            if (wp == 1) Tick();
            else if (wp == 2) { KillTimer(hwnd, 2); SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1); }
            return 0;
        case WM_TRAY:
            if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) ShowMenu();
            return 0;
        case WM_COMMAND: OnCommand(LOWORD(wp)); return 0;
        case WM_HOTKEY: OnHotkey((int)wp); return 0;
        case WM_DESTROY:
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            StopEtw();
            PostQuitMessage(0);
            return 0;
    }
    if (msg == g_msgTaskbarCreated && msg) { AddTrayIcon(); return 0; }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_NCHITTEST: return HTTRANSPARENT;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
    // 既に動いている LiteFPS があれば終了させて入れ替わる (更新時にUACなしで差し替えるため)
    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, FALSE };
    SECURITY_DESCRIPTOR sd;
    InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&sd, TRUE, nullptr, FALSE);
    sa.lpSecurityDescriptor = &sd;
    HANDLE quitEvent = CreateEventW(&sa, TRUE, FALSE, L"LiteFPS_Quit");
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"LiteFPS_SingleInstance");
    if (!mutex) return 0;
    if (WaitForSingleObject(mutex, 0) == WAIT_TIMEOUT) {
        if (quitEvent) SetEvent(quitEvent);
        DWORD r = WaitForSingleObject(mutex, 5000);
        if (r != WAIT_OBJECT_0 && r != WAIT_ABANDONED) return 0;
    }
    if (quitEvent) ResetEvent(quitEvent);

    SetProcessDPIAware();
    QueryPerformanceFrequency(&g_freq);
    g_selfPid = GetCurrentProcessId();
    GetModuleFileNameW(nullptr, g_exePath, MAX_PATH);
    wcscpy(g_iniPath, g_exePath);
    wchar_t* dot = wcsrchr(g_iniPath, L'.');
    if (dot) wcscpy(dot, L".ini");
    wcscpy(g_logPath, g_iniPath);
    dot = wcsrchr(g_logPath, L'.');
    if (dot) wcscpy(dot, L"_debug.log");
    {
        const wchar_t* b = wcsrchr(g_exePath, L'\\');
        g_selfExe = b ? b + 1 : g_exePath;
        CharLowerBuffW(&g_selfExe[0], (DWORD)g_selfExe.size());
    }
    bool firstRun = GetFileAttributesW(g_iniPath) == INVALID_FILE_ATTRIBUTES;
    LoadSettings();

    ULONG st = StartEtw();
    if (st != ERROR_SUCCESS) {
        wchar_t msg[256];
        swprintf(msg, 256, L"FPS計測(ETW)を開始できませんでした (エラー %lu)。\n管理者として実行されているか確認してください。", st);
        MessageBoxW(nullptr, msg, L"LiteFPS", MB_ICONERROR);
        return 1;
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = MainProc; wc.hInstance = inst; wc.lpszClassName = L"LiteFPS_Main";
    RegisterClassW(&wc);
    WNDCLASSW oc{};
    oc.lpfnWndProc = OverlayProc; oc.hInstance = inst; oc.lpszClassName = L"LiteFPS_Overlay";
    oc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&oc);

    g_main = CreateWindowExW(WS_EX_TOOLWINDOW, L"LiteFPS_Main", L"LiteFPS", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    g_overlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                L"LiteFPS_Overlay", L"", WS_POPUP, 0, 0, 10, 10, g_main, nullptr, inst, nullptr);

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(g_main, g_msgTaskbarCreated, MSGFLT_ALLOW, nullptr);
    AddTrayIcon();

    RegisterHotKey(g_main, HK_TOGGLE, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'O');
    RegisterHotKey(g_main, HK_GAME, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'G');
    RegisterHotKey(g_main, HK_POS, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'P');
    RegisterHotKey(g_main, HK_BLOCK, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'B');

    g_autostart = AutostartEnabled();
    if (g_autostart && !firstRun) SetAutostart(true);  // exeの場所やタスク設定を最新に保つ
    if (firstRun) {
        if (!g_autostart && SetAutostart(true)) g_autostart = true;
        SaveSettings();
        Toast(L"LiteFPS 起動 (トレイから設定)");
    }

    SetTimer(g_main, 1, 500, nullptr);
    SetTimer(g_main, 2, 5000, nullptr);  // 起動後に不要なメモリを解放
    Tick();

    DebugLog(L"start: etw ok, gpu=%d, autostart=%d", g_gpuState, g_autostart);
    MSG m;
    for (bool run = true; run;) {
        DWORD r = MsgWaitForMultipleObjects(quitEvent ? 1 : 0, &quitEvent, FALSE, INFINITE, QS_ALLINPUT);
        if (quitEvent && r == WAIT_OBJECT_0) { DebugLog(L"quit requested by new instance"); DestroyWindow(g_main); }
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) { run = false; break; }
            TranslateMessage(&m); DispatchMessageW(&m);
        }
    }
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}
