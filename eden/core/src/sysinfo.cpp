#include "eden/sysinfo.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#else
#include <sys/utsname.h>
#include <unistd.h>
#endif

namespace eden {

size_t processRssBytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc)) return size_t(pmc.WorkingSetSize);
    return 0;
#else
    FILE* f = std::fopen("/proc/self/statm", "r");
    if (!f) return 0;
    long pages = 0, rss = 0;
    if (std::fscanf(f, "%ld %ld", &pages, &rss) != 2) rss = 0;
    std::fclose(f);
    return size_t(rss) * size_t(sysconf(_SC_PAGESIZE));
#endif
}

size_t processPeakRssBytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc)) return size_t(pmc.PeakWorkingSetSize);
    return 0;
#else
    FILE* f = std::fopen("/proc/self/status", "r");
    if (!f) return 0;
    char line[256];
    size_t kb = 0;
    while (std::fgets(line, sizeof line, f))
        if (std::strncmp(line, "VmHWM:", 6) == 0) kb = size_t(std::strtoull(line + 6, nullptr, 10));
    std::fclose(f);
    return kb * 1024;
#endif
}

static std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string cpuModelName() {
#ifdef _WIN32
    HKEY key;
    char buf[256] = {0};
    DWORD size = sizeof buf;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &key) ==
        ERROR_SUCCESS) {
        DWORD type = 0;
        if (RegQueryValueExA(key, "ProcessorNameString", nullptr, &type, reinterpret_cast<LPBYTE>(buf), &size) ==
                ERROR_SUCCESS &&
            type == REG_SZ) {
            RegCloseKey(key);
            return trim(buf);
        }
        RegCloseKey(key);
    }
    return "unknown CPU";
#else
    FILE* f = std::fopen("/proc/cpuinfo", "r");
    if (!f) return "unknown CPU";
    char line[512];
    std::string name;
    while (std::fgets(line, sizeof line, f)) {
        if (std::strncmp(line, "model name", 10) == 0) {
            const char* c = std::strchr(line, ':');
            if (c) name = trim(c + 1);
            break;
        }
    }
    std::fclose(f);
    return name.empty() ? "unknown CPU" : name;
#endif
}

uint64_t totalPhysicalMemoryBytes() {
#ifdef _WIN32
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms)) return uint64_t(ms.ullTotalPhys);
    return 0;
#else
    long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGESIZE);
    return pages > 0 && page > 0 ? uint64_t(pages) * uint64_t(page) : 0;
#endif
}

std::string osDescription() {
#ifdef _WIN32
    std::string s = "Windows";
    HKEY key;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0, KEY_READ, &key) ==
        ERROR_SUCCESS) {
        char buf[256] = {0};
        DWORD size = sizeof buf, type = 0;
        if (RegQueryValueExA(key, "ProductName", nullptr, &type, reinterpret_cast<LPBYTE>(buf), &size) == ERROR_SUCCESS)
            s = trim(buf);
        char build[64] = {0};
        size = sizeof build;
        if (RegQueryValueExA(key, "CurrentBuild", nullptr, &type, reinterpret_cast<LPBYTE>(build), &size) ==
            ERROR_SUCCESS)
            s += std::string(" build ") + trim(build);
        RegCloseKey(key);
    }
    // Wine exposes wine_get_version from ntdll; report it so captures made under Wine are labelled.
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    if (nt) {
        typedef const char*(__cdecl * WineVer)(void);
        WineVer wv = reinterpret_cast<WineVer>(reinterpret_cast<void*>(GetProcAddress(nt, "wine_get_version")));
        if (wv) s += std::string(" (Wine ") + wv() + ")";
    }
    return s;
#else
    struct utsname u;
    if (uname(&u) == 0) return std::string(u.sysname) + " " + u.release + " " + u.machine;
    return "unknown OS";
#endif
}

unsigned hardwareThreadCount() {
    unsigned n = std::thread::hardware_concurrency();
    return n ? n : 1;
}

std::string isoTimeNow() {
    std::time_t t = std::time(nullptr);
    std::tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &t);
#else
    localtime_r(&t, &lt);
#endif
    char buf[64];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%S%z", &lt);
    return buf;
}

std::string executableDir() {
#ifdef _WIN32
    char buf[MAX_PATH * 2] = {0};
    DWORD n = GetModuleFileNameA(nullptr, buf, DWORD(sizeof buf));
    std::string p(buf, n);
#else
    char buf[4096] = {0};
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    std::string p = n > 0 ? std::string(buf, size_t(n)) : std::string();
#endif
    size_t s = p.find_last_of("/\\");
    return s == std::string::npos ? std::string(".") : p.substr(0, s);
}

}  // namespace eden
