#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <winternl.h>
#include <shellapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <algorithm>
#include <cstdio>
#include <map>
#include "sys.h"

static std::string utf8(const wchar_t *w, int length = -1) {
    if (!w) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w, length, nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    if (n) WideCharToMultiByte(CP_UTF8, 0, w, length, &s[0], n, nullptr, nullptr);
    if (length == -1 && !s.empty()) s.pop_back();
    return s;
}

// Layout of the records NtQuerySystemInformation returns (class 5).
struct ThreadInfo {
    LARGE_INTEGER kernel, user, create;
    ULONG waitTime;
    PVOID start;
    HANDLE process, thread;
    LONG priority, basePriority;
    ULONG switches, state, waitReason;
};
struct ProcessInfo {
    ULONG next, threads;
    LARGE_INTEGER privateWorkingSet;
    ULONG hardFaults, threadsHigh;
    ULONGLONG cycles;
    LARGE_INTEGER create, user, kernel;
    UNICODE_STRING name;
    LONG basePriority;
    HANDLE pid, parent;
    ULONG handles, session;
    ULONG_PTR key;
    SIZE_T peakVirtual, virtualSize;
    ULONG pageFaults;
    SIZE_T peakWorkingSet, workingSet, quota1, quota2, quota3, quota4, pagefile, peakPagefile, privatePages;
    LARGE_INTEGER io[6];
};

// One call lists every process, including protected ones, without opening them.
static const ProcessInfo *snapshot() {
    typedef LONG(WINAPI * Query)(ULONG, PVOID, ULONG, PULONG);
    static Query query = (Query)(void *)GetProcAddress(GetModuleHandleW(L"ntdll"), "NtQuerySystemInformation");
    static std::vector<unsigned long long> buffer(1 << 15);
    for (int attempt = 0; query && attempt < 8; attempt++) {
        ULONG needed = 0;
        LONG status = query(5, buffer.data(), (ULONG)(buffer.size() * 8), &needed);
        if (status >= 0) return (const ProcessInfo *)buffer.data();
        if (status != (LONG)0xC0000004) break;   // anything but "buffer too small"
        buffer.resize(std::max<size_t>(buffer.size() * 2, needed / 8 + 4096));
    }
    return nullptr;
}

static const ProcessInfo *after(const ProcessInfo *p) {
    return p->next ? (const ProcessInfo *)((const char *)p + p->next) : nullptr;
}

static std::string owner(DWORD pid) {
    std::string result;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return result;
    HANDLE token;
    if (OpenProcessToken(process, TOKEN_QUERY, &token)) {
        unsigned long long data[64];
        DWORD size = 0;
        if (GetTokenInformation(token, TokenUser, data, sizeof data, &size)) {
            wchar_t name[256], domain[256];
            DWORD n = 256, d = 256;
            SID_NAME_USE use;
            if (LookupAccountSidW(nullptr, ((TOKEN_USER *)data)->User.Sid, name, &n, domain, &d, &use))
                result = utf8(name);
        }
        CloseHandle(token);
    }
    CloseHandle(process);
    return result;
}

std::vector<Process> readProcesses() {
    static std::map<std::pair<int, uint64_t>, std::string> users;
    std::map<std::pair<int, uint64_t>, std::string> keep;
    std::vector<Process> out;
    for (const ProcessInfo *i = snapshot(); i; i = after(i)) {
        Process p;
        p.pid = (int)(ULONG_PTR)i->pid;
        if (p.pid == 0) continue;   // System Idle Process
        p.ppid = (int)(ULONG_PTR)i->parent;
        p.started = i->create.QuadPart;
        p.cpuTime = i->user.QuadPart + i->kernel.QuadPart;
        // Private working set, the figure Windows Task Manager shows.
        p.memMB = i->privateWorkingSet.QuadPart / 1048576.0;
        p.name = i->name.Buffer ? utf8(i->name.Buffer, i->name.Length / 2) : "System";
        auto key = std::make_pair(p.pid, p.started);
        auto found = users.find(key);
        p.user = found != users.end() ? found->second : owner(p.pid);
        keep[key] = p.user;
        const ThreadInfo *t = (const ThreadInfo *)(i + 1);
        bool suspended = i->threads > 0;
        for (ULONG n = 0; n < i->threads && suspended; n++)
            suspended = t[n].state == 5 && t[n].waitReason == 5;
        p.status = suspended ? "suspended" : "running";
        out.push_back(p);
    }
    users.swap(keep);
    return out;
}

int countProcesses() {
    int n = 0;
    for (const ProcessInfo *i = snapshot(); i; i = after(i))
        if (i->pid) n++;
    return n;
}

double ticksPerSecond() { return 1e7; }
int cpuCount() { return std::max<int>(1, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)); }

static uint64_t ticks(const FILETIME &f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; }

double totalCpuPercent() {
    static uint64_t lastTotal = 0, lastIdle = 0;
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) return 0;
    uint64_t total = ticks(kernel) + ticks(user), now = ticks(idle);   // kernel includes idle
    double result = 0;
    if (lastTotal && total > lastTotal) result = 100.0 * (1.0 - double(now - lastIdle) / double(total - lastTotal));
    lastTotal = total;
    lastIdle = now;
    return std::max(0.0, std::min(100.0, result));
}

Memory readMemory() {
    MEMORYSTATUSEX m{sizeof m};
    GlobalMemoryStatusEx(&m);
    return {m.ullTotalPhys / 1073741824.0, (m.ullTotalPhys - m.ullAvailPhys) / 1073741824.0};
}

// Sum all processes on each GPU engine and report the busiest engine.
double gpuPercent() {
    static PDH_HQUERY query = nullptr;
    static PDH_HCOUNTER counter = nullptr;
    static bool tried = false;
    static std::vector<unsigned long long> buffer;
    if (!tried) {
        tried = true;
        // "English" keeps this working on Windows in any language.
        if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS ||
            PdhAddEnglishCounterW(query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &counter) != ERROR_SUCCESS)
            counter = nullptr;
        else PdhCollectQueryData(query);
        return -1;
    }
    if (!counter || PdhCollectQueryData(query) != ERROR_SUCCESS) return -1;
    DWORD size = 0, count = 0;
    PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &count, nullptr);
    if (!size) return -1;
    buffer.resize(size / 8 + 1);
    auto items = (PDH_FMT_COUNTERVALUE_ITEM_W *)buffer.data();
    if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &count, items) != ERROR_SUCCESS) return -1;
    std::map<std::wstring, double> engines;
    for (DWORD i = 0; i < count; i++) {
        if (items[i].FmtValue.CStatus > 1) continue;
        std::wstring name = items[i].szName;
        size_t at = name.find(L"luid_");
        engines[at == std::wstring::npos ? name : name.substr(at)] += items[i].FmtValue.doubleValue;
    }
    double best = 0;
    for (auto &e : engines) best = std::max(best, e.second);
    return std::min(best, 100.0);
}

std::string cpuName() {
    wchar_t text[256];
    DWORD size = sizeof text;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS)
        return utf8(text);
    return "Processor";
}

// The firmware table is read directly, so PowerShell is not needed.
std::string ramName() {
    std::vector<std::string> sticks;
    UINT size = GetSystemFirmwareTable('RSMB', 0, nullptr, 0);
    std::vector<unsigned char> data(size);
    if (size > 8 && GetSystemFirmwareTable('RSMB', 0, data.data(), size) == size) {
        size_t at = 8;
        while (at + 4 <= data.size() && data[at + 1] >= 4) {
            size_t end = at + data[at + 1];
            while (end + 1 < data.size() && (data[end] || data[end + 1])) end++;
            end = std::min(end + 2, data.size());
            sticks.push_back(describeStick(&data[at], end - at));
            at = end;
        }
    }
    std::string out = joinSticks(sticks);
    return out.empty() ? "Memory (part name not available)" : out;
}

std::string gpuName() {
    std::vector<std::string> names;
    DISPLAY_DEVICEW d{};
    d.cb = sizeof d;
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &d, 0); i++) {
        if (d.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) continue;
        std::string n = utf8(d.DeviceString);
        if (std::find(names.begin(), names.end(), n) == names.end()) names.push_back(n);
    }
    std::string out;
    for (auto &n : names) out += (out.empty() ? "" : "\n") + n;
    return out.empty() ? "GPU" : out;
}

bool isProtected(int pid) { return pid == 0 || pid == 4; }

bool killProcess(const Process &p) {
    HANDLE h = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p.pid);
    if (!h) return GetLastError() == ERROR_INVALID_PARAMETER;   // already gone
    FILETIME create, exit, kernel, user;
    bool ok = true;
    // Never end a different process that was given the same PID.
    if (GetProcessTimes(h, &create, &exit, &kernel, &user) && ticks(create) == p.started)
        ok = TerminateProcess(h, 1) != 0;
    CloseHandle(h);
    return ok;
}

bool openLocation(const Process &p) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p.pid);
    if (!h) return false;
    wchar_t path[32768];
    DWORD size = 32768;
    bool ok = QueryFullProcessImageNameW(h, 0, path, &size) != 0;
    CloseHandle(h);
    if (!ok) return false;
    std::wstring args = L"/select,\"" + std::wstring(path) + L"\"";
    return (INT_PTR)ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL) > 32;
}

// ---- Startup programs ----
#define CV L"Software\\Microsoft\\Windows\\CurrentVersion\\"
static const wchar_t *APPROVED[] = {L"Run", L"Run", L"Run32", L"StartupFolder", L"StartupFolder"};

static HKEY hiveOf(int source) { return source == 0 || source == 3 ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE; }

static std::wstring wide(const std::string &s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    if (!w.empty()) w.pop_back();
    return w;
}

static bool isEnabled(int source, const std::wstring &name) {
    HKEY key;
    std::wstring path = std::wstring(CV L"Explorer\\StartupApproved\\") + APPROVED[source];
    if (RegOpenKeyExW(hiveOf(source), path.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &key)) return true;
    BYTE data[16] = {0};
    DWORD size = sizeof data;
    LONG status = RegQueryValueExW(key, name.c_str(), nullptr, nullptr, data, &size);
    RegCloseKey(key);
    return status != ERROR_SUCCESS || !(data[0] & 1);   // odd first byte = disabled
}

std::vector<StartupItem> startupItems() {
    std::vector<StartupItem> out;
    auto add = [&](int source, const std::wstring &name, const std::wstring &command) {
        StartupItem item;
        item.source = source;
        item.name = item.key = utf8(name.c_str());
        item.command = utf8(command.c_str());
        item.who = hiveOf(source) == HKEY_CURRENT_USER ? "You" : "All users";
        item.enabled = isEnabled(source, name);
        out.push_back(item);
    };
    const wchar_t *run[] = {CV L"Run", CV L"Run",
                            L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run"};
    for (int source = 0; source < 3; source++) {
        HKEY key;
        if (RegOpenKeyExW(hiveOf(source), run[source], 0, KEY_READ | KEY_WOW64_64KEY, &key)) continue;
        for (DWORD i = 0;; i++) {
            static wchar_t name[16384], value[32768];
            DWORD n = 16384, size = sizeof value - sizeof(wchar_t), type = 0;
            LONG status = RegEnumValueW(key, i, name, &n, nullptr, &type, (BYTE *)value, &size);
            if (status == ERROR_NO_MORE_ITEMS) break;
            if (status != ERROR_SUCCESS || !n || (type != REG_SZ && type != REG_EXPAND_SZ)) continue;
            value[size / sizeof(wchar_t)] = 0;
            add(source, name, value);
        }
        RegCloseKey(key);
    }
    for (int source = 3; source < 5; source++) {
        const wchar_t *base = _wgetenv(source == 3 ? L"APPDATA" : L"PROGRAMDATA");
        if (!base) continue;
        std::wstring folder = std::wstring(base) + L"\\Microsoft\\Windows\\Start Menu\\Programs\\Startup\\";
        WIN32_FIND_DATAW f;
        HANDLE h = FindFirstFileW((folder + L"*").c_str(), &f);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && _wcsicmp(f.cFileName, L"desktop.ini"))
                add(source, f.cFileName, folder + f.cFileName);
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    return out;
}

// The same switch Windows Task Manager uses. The entry itself is not deleted.
bool setStartup(const StartupItem &item, bool enabled) {
    HKEY key;
    std::wstring path = std::wstring(CV L"Explorer\\StartupApproved\\") + APPROVED[item.source];
    if (RegCreateKeyExW(hiveOf(item.source), path.c_str(), 0, nullptr, 0,
                        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr)) return false;
    BYTE data[12] = {BYTE(enabled ? 2 : 3)};
    LONG status = RegSetValueExW(key, wide(item.key).c_str(), 0, REG_BINARY, data, sizeof data);
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

std::vector<Adapter> readNetwork() {
    std::vector<Adapter> out;
    MIB_IF_TABLE2 *table = nullptr;
    if (GetIfTable2(&table) != NO_ERROR) return out;
    for (ULONG i = 0; i < table->NumEntries; i++) {
        const MIB_IF_ROW2 &row = table->Table[i];
        // Real hardware only, so VPN and filter layers are not counted twice.
        if (!row.InterfaceAndOperStatusFlags.HardwareInterface || row.OperStatus != IfOperStatusUp) continue;
        Adapter a;
        a.id = std::to_string(row.InterfaceLuid.Value);
        a.name = utf8(row.Description);
        a.received = row.InOctets;
        a.sent = row.OutOctets;
        if (row.ReceiveLinkSpeed != ~0ULL) a.linkMbit = row.ReceiveLinkSpeed / 1e6;
        out.push_back(a);
    }
    FreeMibTable(table);
    return out;
}

bool systemPrefersDark() {
    DWORD light = 1, size = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, CV L"Themes\\Personalize", L"AppsUseLightTheme",
                 RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}

void setTitleBar(void *window, bool dark) {
    typedef HRESULT(WINAPI * Set)(HWND, DWORD, LPCVOID, DWORD);
    static HMODULE library = LoadLibraryW(L"dwmapi.dll");
    Set set = library ? (Set)(void *)GetProcAddress(library, "DwmSetWindowAttribute") : nullptr;
    BOOL value = dark;
    if (set) set((HWND)window, 20, &value, sizeof value);   // dark title bar
}
