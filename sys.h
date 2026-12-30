// Everything that differs between Windows and Linux is behind these functions.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct Process {
    int pid = 0, ppid = 0;
    uint64_t started = 0;   // identifies the process even if the PID is reused
    uint64_t cpuTime = 0;   // total CPU time, same unit as ticksPerSecond()
    double cpu = 0, memMB = 0;
    std::string name, user, status;
};

struct Memory { double totalGB = 0, usedGB = 0; };

struct StartupItem {
    std::string name, command, who, path, key;  // path/key are used to switch it
    int source = 0;
    bool enabled = true;
};

struct Adapter {
    std::string id, name;
    uint64_t received = 0, sent = 0;   // bytes since the computer started
    double linkMbit = 0;               // 0 if unknown
};

std::vector<Adapter> readNetwork();     // connected network adapters
bool systemPrefersDark();
void setTitleBar(void *window, bool dark);
std::vector<Process> readProcesses();   // cpu is left at 0, the caller computes it
int countProcesses();
double ticksPerSecond();
int cpuCount();
double totalCpuPercent();               // since the previous call
Memory readMemory();
double gpuPercent();                    // -1 if it cannot be read
std::string cpuName();
std::string ramName();
std::string gpuName();
bool killProcess(const Process &p);     // false means access was denied
bool isProtected(int pid);
bool openLocation(const Process &p);
std::vector<StartupItem> startupItems();
bool setStartup(const StartupItem &item, bool enabled);

// Shared: memory stick description from one SMBIOS "Memory Device" record.
std::string describeStick(const unsigned char *record, size_t size);
std::string joinSticks(const std::vector<std::string> &sticks);
