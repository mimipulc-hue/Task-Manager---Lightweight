#include "sys.h"
#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fstream>
#include <glob.h>
#include <map>
#include <pwd.h>
#include <set>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static std::string slurp(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

static std::vector<std::string> lines(const std::string &text) {
    std::vector<std::string> out;
    size_t a = 0;
    while (a < text.size()) {
        size_t b = text.find('\n', a);
        if (b == std::string::npos) b = text.size();
        out.push_back(text.substr(a, b - a));
        a = b + 1;
    }
    return out;
}

static std::vector<std::string> files(const std::string &pattern) {
    glob_t g{};
    std::vector<std::string> out;
    if (glob(pattern.c_str(), 0, nullptr, &g) == 0)
        for (size_t i = 0; i < g.gl_pathc; i++) out.push_back(g.gl_pathv[i]);
    globfree(&g);
    return out;
}

static std::vector<int> pids() {
    std::vector<int> out;
    if (DIR *d = opendir("/proc")) {
        while (dirent *e = readdir(d))
            if (isdigit((unsigned char)e->d_name[0])) out.push_back(atoi(e->d_name));
        closedir(d);
    }
    return out;
}

// Reads /proc/PID/stat. The name is in brackets and may itself contain spaces.
static bool readStat(int pid, Process &p, std::string &comm) {
    std::string s = slurp("/proc/" + std::to_string(pid) + "/stat");
    size_t open = s.find('('), close = s.rfind(')');
    if (open == std::string::npos || close == std::string::npos) return false;
    comm = s.substr(open + 1, close - open - 1);
    char state = 0;
    int ppid = 0;
    unsigned long long user = 0, system = 0, start = 0;
    long rss = 0;
    if (sscanf(s.c_str() + close + 2,
               "%c %d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %*d %*d %llu %*u %ld",
               &state, &ppid, &user, &system, &start, &rss) != 6)
        return false;
    p.pid = pid;
    p.ppid = ppid;
    p.started = start;
    p.cpuTime = user + system;
    p.memMB = double(rss) * sysconf(_SC_PAGESIZE) / 1048576.0;
    p.status = state == 'R' ? "running" : state == 'S' ? "sleeping" : state == 'D' ? "waiting"
             : state == 'T' || state == 't' ? "stopped" : state == 'Z' ? "zombie" : "idle";
    return true;
}

std::vector<Process> readProcesses() {
    static std::map<uid_t, std::string> users;
    static std::map<std::pair<int, uint64_t>, std::string> names;
    std::map<std::pair<int, uint64_t>, std::string> keep;
    std::vector<Process> out;
    for (int pid : pids()) {
        Process p;
        std::string comm, dir = "/proc/" + std::to_string(pid);
        if (!readStat(pid, p, comm)) continue;
        auto key = std::make_pair(pid, p.started);
        auto found = names.find(key);
        if (found != names.end()) p.name = found->second;
        else {
            p.name = comm;
            if (comm.size() >= 15) {   // the kernel cuts names at 15 characters
                std::string first = slurp(dir + "/cmdline");
                first = first.substr(0, first.find('\0'));
                first = first.substr(first.rfind('/') + 1);
                if (first.compare(0, comm.size(), comm) == 0) p.name = first;
            }
        }
        keep[key] = p.name;
        struct stat st{};
        if (stat(dir.c_str(), &st) == 0) {
            auto u = users.find(st.st_uid);
            if (u == users.end()) {
                passwd *pw = getpwuid(st.st_uid);
                u = users.emplace(st.st_uid, pw ? pw->pw_name : std::to_string(st.st_uid)).first;
            }
            p.user = u->second;
        }
        out.push_back(p);
    }
    names.swap(keep);
    return out;
}

int countProcesses() { return (int)pids().size(); }
double ticksPerSecond() { return (double)sysconf(_SC_CLK_TCK); }
int cpuCount() { return (int)std::max(1L, sysconf(_SC_NPROCESSORS_ONLN)); }

double totalCpuPercent() {
    static unsigned long long lastTotal = 0, lastIdle = 0;
    unsigned long long v[8] = {0};
    std::string s = slurp("/proc/stat");
    sscanf(s.c_str(), "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
           &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
    unsigned long long total = 0, idle = v[3] + v[4];
    for (auto x : v) total += x;
    double result = 0;
    if (lastTotal && total > lastTotal)
        result = 100.0 * (1.0 - double(idle - lastIdle) / double(total - lastTotal));
    lastTotal = total;
    lastIdle = idle;
    return std::max(0.0, std::min(100.0, result));
}

Memory readMemory() {
    double total = 0, available = 0;
    for (auto &line : lines(slurp("/proc/meminfo"))) {
        sscanf(line.c_str(), "MemTotal: %lf", &total);
        sscanf(line.c_str(), "MemAvailable: %lf", &available);
    }
    return {total / 1048576.0, (total - available) / 1048576.0};
}

// NVIDIA's library is loaded only if the driver is installed.
struct Nvml {
    typedef int (*Init)();
    typedef int (*Count)(unsigned *);
    typedef int (*Handle)(unsigned, void **);
    typedef int (*Use)(void *, unsigned *);
    typedef int (*Name)(void *, char *, unsigned);
    std::vector<void *> devices;
    Use use = nullptr;
    Name name = nullptr;
    Nvml() {
        void *lib = dlopen("libnvidia-ml.so.1", RTLD_LAZY);
        if (!lib) return;
        auto init = (Init)dlsym(lib, "nvmlInit_v2");
        auto count = (Count)dlsym(lib, "nvmlDeviceGetCount_v2");
        auto handle = (Handle)dlsym(lib, "nvmlDeviceGetHandleByIndex_v2");
        use = (Use)dlsym(lib, "nvmlDeviceGetUtilizationRates");
        name = (Name)dlsym(lib, "nvmlDeviceGetName");
        unsigned n = 0;
        if (!init || !count || !handle || !use || init() || count(&n)) return;
        for (unsigned i = 0; i < n; i++) {
            void *d = nullptr;
            if (!handle(i, &d)) devices.push_back(d);
        }
    }
};
static Nvml &nvml() { static Nvml n; return n; }

double gpuPercent() {
    double best = -1;
    static std::vector<std::string> amd = files("/sys/class/drm/card*/device/gpu_busy_percent");
    for (auto &path : amd) {
        std::string s = slurp(path);
        if (!s.empty()) best = std::max(best, atof(s.c_str()));
    }
    for (void *d : nvml().devices) {
        unsigned rates[2] = {0, 0};
        if (!nvml().use(d, rates)) best = std::max(best, (double)rates[0]);
    }
    return best;
}

std::string cpuName() {
    for (auto &line : lines(slurp("/proc/cpuinfo")))
        if (line.rfind("model name", 0) == 0 && line.find(':') != std::string::npos)
            return line.substr(line.find(':') + 2);
    return "Processor";
}

std::string ramName() {
    std::vector<std::string> sticks;
    for (auto &path : files("/sys/firmware/dmi/entries/17-*/raw")) {
        std::string raw = slurp(path);   // readable by root only
        sticks.push_back(describeStick((const unsigned char *)raw.data(), raw.size()));
    }
    std::string out = joinSticks(sticks);
    return out.empty() ? "Memory (run as root to see the part name)" : out;
}

std::string gpuName() {
    std::string out;
    if (FILE *f = popen("lspci 2>/dev/null", "r")) {
        char buffer[512];
        while (fgets(buffer, sizeof buffer, f)) {
            std::string line = buffer;
            for (const char *kind : {"VGA compatible controller: ", "3D controller: ", "Display controller: "}) {
                size_t at = line.find(kind);
                if (at == std::string::npos) continue;
                std::string name = line.substr(at + strlen(kind));
                if (!name.empty() && name.back() == '\n') name.pop_back();
                out += (out.empty() ? "" : "\n") + name;
            }
        }
        pclose(f);
    }
    if (out.empty())
        for (void *d : nvml().devices) {
            char name[96] = {0};
            if (nvml().name && !nvml().name(d, name, sizeof name))
                out += (out.empty() ? "" : "\n") + std::string(name);
        }
    return out.empty() ? "GPU" : out;
}

bool isProtected(int pid) { return pid <= 1; }

bool killProcess(const Process &p) {
    Process now;
    std::string comm;
    if (!readStat(p.pid, now, comm) || now.started != p.started) return true;  // already gone
    return kill(p.pid, SIGKILL) == 0 || errno == ESRCH;
}

bool openLocation(const Process &p) {
    char path[4096];
    ssize_t n = readlink(("/proc/" + std::to_string(p.pid) + "/exe").c_str(), path, sizeof path - 1);
    if (n <= 0 || system("command -v xdg-open >/dev/null 2>&1") != 0) return false;
    std::string folder(path, n);
    folder = folder.substr(0, folder.rfind('/') + 1);
    pid_t child = fork();
    if (child == 0) {
        if (fork() == 0) {   // no shell, so odd file names are harmless
            execlp("xdg-open", "xdg-open", folder.c_str(), (char *)nullptr);
            _exit(1);
        }
        _exit(0);
    }
    if (child > 0) waitpid(child, nullptr, 0);
    return child > 0;
}

static std::string userAutostart() {
    const char *config = getenv("XDG_CONFIG_HOME");
    if (config && *config) return std::string(config) + "/autostart";
    const char *home = getenv("HOME");
    return std::string(home ? home : "") + "/.config/autostart";
}

static std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::vector<StartupItem> startupItems() {
    std::vector<std::pair<std::string, std::string>> folders = {{userAutostart(), "You"}};
    const char *dirs = getenv("XDG_CONFIG_DIRS");
    std::string list = dirs && *dirs ? dirs : "/etc/xdg";
    for (size_t a = 0; a <= list.size();) {
        size_t b = list.find(':', a);
        if (b == std::string::npos) b = list.size();
        if (b > a) folders.push_back({list.substr(a, b - a) + "/autostart", "All users"});
        a = b + 1;
    }
    std::vector<StartupItem> out;
    std::set<std::string> seen;
    for (auto &folder : folders)
        for (auto &path : files(folder.first + "/*.desktop")) {
            std::string file = path.substr(path.rfind('/') + 1);
            if (!seen.insert(file).second) continue;
            std::map<std::string, std::string> fields;
            bool inside = false;
            for (auto &raw : lines(slurp(path))) {
                std::string line = trim(raw);
                if (!line.empty() && line[0] == '[') inside = line == "[Desktop Entry]";
                else if (inside && line.find('=') != std::string::npos)
                    fields[trim(line.substr(0, line.find('=')))] = trim(line.substr(line.find('=') + 1));
            }
            StartupItem item;
            item.name = fields["Name"].empty() ? file : fields["Name"];
            item.command = fields["Exec"];
            item.who = folder.second;
            item.path = path;
            item.enabled = fields["Hidden"] != "true" && fields["X-GNOME-Autostart-enabled"] != "false";
            out.push_back(item);
        }
    return out;
}

// Writes your own copy of the entry. System files are never changed.
bool setStartup(const StartupItem &item, bool enabled) {
    std::string text = slurp(item.path), result;
    if (text.empty()) return false;
    bool inside = false;
    for (auto &line : lines(text)) {
        std::string t = trim(line);
        if (!t.empty() && t[0] == '[') inside = t == "[Desktop Entry]";
        std::string key = trim(line.substr(0, line.find('=')));
        if (inside && (key == "Hidden" || key == "X-GNOME-Autostart-enabled")) continue;
        result += line + "\n";
        if (t == "[Desktop Entry]") result += std::string("Hidden=") + (enabled ? "false" : "true") + "\n";
    }
    std::string folder = userAutostart();
    for (size_t at = folder.find('/', 1); at != std::string::npos; at = folder.find('/', at + 1))
        mkdir(folder.substr(0, at).c_str(), 0700);
    mkdir(folder.c_str(), 0700);
    std::ofstream f(folder + "/" + item.path.substr(item.path.rfind('/') + 1), std::ios::binary);
    f << result;
    f.close();
    return !f.fail();
}

std::vector<Adapter> readNetwork() {
    std::vector<Adapter> physical, other;
    for (auto &line : lines(slurp("/proc/net/dev"))) {
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        Adapter a;
        std::string id = line.substr(0, colon);
        a.id = a.name = id.substr(id.find_first_not_of(' '));
        unsigned long long received = 0, sent = 0;
        if (sscanf(line.c_str() + colon + 1, "%llu %*u %*u %*u %*u %*u %*u %*u %llu", &received, &sent) != 2)
            continue;
        a.received = received;
        a.sent = sent;
        std::string dir = "/sys/class/net/" + a.id;
        if (a.id == "lo" || slurp(dir + "/operstate").rfind("down", 0) == 0) continue;
        a.linkMbit = std::max(0.0, atof(slurp(dir + "/speed").c_str()));   // wired only
        struct stat st{};
        (stat((dir + "/device").c_str(), &st) == 0 ? physical : other).push_back(a);
    }
    // Virtual adapters (VPN, Docker) would count the same traffic twice.
    return physical.empty() ? other : physical;
}

bool systemPrefersDark() { return false; }
void setTitleBar(void *, bool) {}
