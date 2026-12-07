// EDEN Planetary Workbench entry point: command line, default folders, then App::run().
#include <SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

#include "app.h"
#include "eden/atlas.h"
#include "eden/sysinfo.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;
using namespace eden;

static const char* kUsage =
    "EDEN Planetary Workbench (Anteva Studios)\n"
    "usage: EdenWorkbench [options]\n"
    "  --content DIR            cooked content folder (default: <exe>/content)\n"
    "  --cache DIR              tile cache folder (default: <user>/cache)\n"
    "  --settings FILE          settings file (default: <user>/settings.ini)\n"
    "  --captures DIR           screenshot folder (default: <user>/captures)\n"
    "  --size WxH               window size            --fullscreen | --windowed\n"
    "  --render-scale S         0.25..2 (1 = native)   --vsync 0|1\n"
    "  --no-disk-cache          --cold-cache (delete the tile cache first)\n"
    "  --reset-settings         --no-save-settings\n"
    "  --view LAT,LON,DIST[,HEADING,PITCH]   start view (metres, degrees)\n"
    "  --screenshot FILE [--exit]           capture once streaming settles\n"
    "  --script FILE            run a capture script (see app_auto.cpp)\n"
    "  --ui-manifest FILE       write named widget rectangles for UI automation\n"
    "  --trace FILE [--trace-stops N] [--trace-seconds S] [--trace-seed N]\n"
    "                           multi-location performance trace, then exit\n"
    "  --max-frames N  --max-seconds S  --log FILE\n"
    "  --version  --help\n"
    "<user> is <exe>/user when that folder is writable, else the per-user data folder.\n";

static bool writableDir(const std::string& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return false;
    std::string probe = dir + "/.write_probe";
    FILE* f = std::fopen(probe.c_str(), "w");
    if (!f) return false;
    std::fclose(f);
    fs::remove(probe, ec);
    return true;
}

static std::string userDir(const std::string& exeDir) {
    std::string local = exeDir + "/user";
    if (writableDir(local)) return local;
#ifdef _WIN32
    const char* base = std::getenv("LOCALAPPDATA");
    std::string d = std::string(base ? base : ".") + "\\Anteva Studios\\EDEN";
#else
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    std::string d = xdg && *xdg ? std::string(xdg) + "/anteva-eden" : std::string(home ? home : ".") + "/.local/share/anteva-eden";
#endif
    writableDir(d);
    return d;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    // GUI subsystem: print to the console we were started from, if any
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        std::freopen("CONOUT$", "w", stdout);
        std::freopen("CONOUT$", "w", stderr);
    }
#endif
    AppOptions o;
    o.exeDir = executableDir();
    if (o.exeDir.empty()) o.exeDir = ".";
    bool exitAfter = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "missing value for %s\n", a.c_str());
                std::exit(64);
            }
            return argv[++i];
        };
        if (a == "--help" || a == "-h" || a == "/?") {
            std::printf("%s", kUsage);
            return 0;
        } else if (a == "--version") {
            std::printf("EDEN Planetary Workbench 0.1.0 (atlas generator %u)\n", kGeneratorVersion);
            return 0;
        } else if (a == "--content") o.contentDir = next();
        else if (a == "--cache") o.cacheDir = next();
        else if (a == "--settings") o.settingsPath = next();
        else if (a == "--captures") o.captureDir = next();
        else if (a == "--size") {
            std::string v = next();
            if (std::sscanf(v.c_str(), "%dx%d", &o.width, &o.height) != 2) { std::fprintf(stderr, "bad --size %s\n", v.c_str()); return 64; }
        } else if (a == "--fullscreen") o.fullscreen = 1;
        else if (a == "--windowed") o.fullscreen = 0;
        else if (a == "--render-scale") o.renderScale = float(std::atof(next().c_str()));
        else if (a == "--vsync") o.vsync = std::atoi(next().c_str());
        else if (a == "--no-disk-cache") o.noDiskCache = true;
        else if (a == "--cold-cache") o.coldCache = true;
        else if (a == "--reset-settings") o.resetSettings = true;
        else if (a == "--no-save-settings") o.noSaveSettings = true;
        else if (a == "--view") {
            std::string v = next();
            int n = std::sscanf(v.c_str(), "%lf,%lf,%lf,%lf,%lf", &o.view[0], &o.view[1], &o.view[2], &o.view[3], &o.view[4]);
            if (n < 3) { std::fprintf(stderr, "bad --view %s (LAT,LON,DIST[,HEADING,PITCH])\n", v.c_str()); return 64; }
            if (n < 5) o.view[4] = -90;
            if (n < 4) o.view[3] = 0;
            o.hasView = true;
        } else if (a == "--screenshot") o.screenshotPath = next();
        else if (a == "--exit") exitAfter = true;
        else if (a == "--script") o.scriptPath = next();
        else if (a == "--ui-manifest") o.uiManifestPath = next();
        else if (a == "--trace") o.tracePath = next();
        else if (a == "--trace-stops") o.traceStops = std::max(1, std::atoi(next().c_str()));
        else if (a == "--trace-seconds") o.traceSecondsPerStop = std::max(4.0, std::atof(next().c_str()));
        else if (a == "--trace-seed") o.traceSeed = std::strtoull(next().c_str(), nullptr, 10);
        else if (a == "--max-frames") o.maxFrames = std::atoi(next().c_str());
        else if (a == "--max-seconds") o.maxSeconds = std::atof(next().c_str());
        else if (a == "--log") o.logPath = next();
        else {
            std::fprintf(stderr, "unknown option %s\n%s", a.c_str(), kUsage);
            return 64;
        }
    }
    o.exitAfterShot = exitAfter;
    if (o.contentDir.empty()) o.contentDir = o.exeDir + "/content";
    std::string user;
    auto ensureUser = [&]() -> const std::string& {
        if (user.empty()) user = userDir(o.exeDir);
        return user;
    };
    if (o.cacheDir.empty()) o.cacheDir = ensureUser() + "/cache";
    if (o.settingsPath.empty()) o.settingsPath = ensureUser() + "/settings.ini";
    if (o.captureDir.empty()) o.captureDir = ensureUser() + "/captures";
    App app(o);
    return app.run();
}
