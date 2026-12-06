// eden_verify: headless verifier for Gates A-D.
//   eden_verify [--gate A,B,C] [--out verify-out] [--content content] [--cache cache] [--seed N]
//               [--quick] [--only substring] [--list]
// Exit code 0 only when every required check of the selected gates ran and passed.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>

#include "eden/content.h"
#include "eden/parallel.h"
#include "verify.h"
#include "verify_world.h"

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#endif

namespace eden::verify {

std::vector<TestDef>& registry() {
    static std::vector<TestDef> r;
    return r;
}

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
    return size_t(rss) * 4096;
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

std::string fmtBytes(double b) {
    char buf[64];
    if (b >= 1024.0 * 1024 * 1024) std::snprintf(buf, sizeof buf, "%.2f GiB", b / (1024.0 * 1024 * 1024));
    else std::snprintf(buf, sizeof buf, "%.1f MiB", b / (1024.0 * 1024));
    return buf;
}

double secondsSince(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}

std::string jsonArray(const std::vector<double>& v) {
    std::string s = "[";
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) s += ",";
        s += Ctx::num(v[i]);
    }
    return s + "]";
}

}  // namespace eden::verify

using namespace eden;
using namespace eden::verify;

static std::string platformName() {
#ifdef _WIN32
    return "windows";
#elif defined(__linux__)
    return "linux";
#else
    return "other";
#endif
}

int main(int argc, char** argv) {
    std::string gates = "A", out = "verify-out", content = "content", cache, only;
    uint64_t seed = 0;
    bool seedGiven = false, quick = false, list = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--gate") gates = next();
        else if (a == "--out") out = next();
        else if (a == "--content") content = next();
        else if (a == "--cache") cache = next();
        else if (a == "--seed") {
            seed = std::strtoull(next().c_str(), nullptr, 0);
            seedGiven = true;
        } else if (a == "--quick") quick = true;
        else if (a == "--only") only = next();
        else if (a == "--list") list = true;
        else {
            std::fprintf(stderr, "unknown argument %s\n", a.c_str());
            return 2;
        }
    }
    if (gates == "all") gates = "A,B,C,D";
    std::set<std::string> gateSet;
    for (size_t p = 0; p <= gates.size();) {
        size_t q = gates.find(',', p);
        if (q == std::string::npos) q = gates.size();
        if (q > p) gateSet.insert(gates.substr(p, q - p));
        p = q + 1;
    }
    if (list) {
        for (auto& t : registry())
            std::printf("%s  [%s] %s%s\n", t.id.c_str(), t.kind.c_str(), t.title.c_str(), t.required ? "" : " (optional)");
        return 0;
    }
    if (!seedGiven) {
        // Unfixed coordinates: a fresh run seed each time (recorded in the report for replay).
        uint64_t t = uint64_t(std::chrono::high_resolution_clock::now().time_since_epoch().count());
        seed = mix64(t ^ 0x5EEDu);
    }
    std::filesystem::create_directories(out);
    if (cache.empty()) cache = out + "/tile-cache";

    auto tStart = std::chrono::steady_clock::now();
    std::printf("eden_verify: gates=%s seed=0x%016llx quick=%d threads=%d platform=%s\n", gates.c_str(),
                (unsigned long long)seed, int(quick), hardwareThreads(), platformName().c_str());
    std::string err;
    World world;
    if (!world.load(content, gateSet.count("B") || gateSet.count("C") || gateSet.count("D"), &err)) {
        std::fprintf(stderr, "failed to load world: %s\n", err.c_str());
        return 3;
    }
    std::printf("%s\n", world.log.c_str());

    Env env;
    env.outDir = out;
    env.contentDir = content;
    env.cacheDir = cache;
    env.runSeed = seed;
    env.quick = quick;
    env.atlas = &world.atlas;
    env.sampler = world.sampler.get();
    env.terrainSampler = world.terrainSampler.get();
    env.settlements = world.settlementsPtr();
    env.threads = hardwareThreads();

    struct Result {
        const TestDef* def;
        Status status;
        double seconds;
        std::unique_ptr<Ctx> ctx;
    };
    std::vector<Result> results;
    int failures = 0, skips = 0, passes = 0;
    for (auto& t : registry()) {
        if (!gateSet.count(t.gate)) continue;
        if (!only.empty() && t.id.find(only) == std::string::npos) continue;
        std::printf("[%s] %s — %s\n", t.gate.c_str(), t.id.c_str(), t.title.c_str());
        std::fflush(stdout);
        auto ctx = std::make_unique<Ctx>(env);
        auto t0 = std::chrono::steady_clock::now();
        Status st;
        try {
            t.fn(*ctx);
            st = ctx->skipped() ? Status::Skip : (ctx->failed() == 0 && ctx->checks() > 0 ? Status::Pass : Status::Fail);
            if (ctx->checks() == 0 && !ctx->skipped()) ctx->note("no checks were executed");
        } catch (const std::exception& e) {
            ctx->check(false, std::string("exception: ") + e.what());
            st = Status::Fail;
        }
        double sec = secondsSince(t0);
        std::printf("   -> %s (%d checks, %d failed, %.1f s)\n", statusName(st), ctx->checks(), ctx->failed(), sec);
        std::fflush(stdout);
        if (st == Status::Pass) passes++;
        else if (st == Status::Skip) skips++;
        else failures++;
        results.push_back({&t, st, sec, std::move(ctx)});
    }
    // required checks that did not run count as missing
    std::vector<std::string> missing;
    if (only.empty())
        for (auto& id : requiredChecks())
            if (gateSet.count(id.substr(0, 1))) {
                bool found = false;
                for (auto& r : results)
                    if (r.def->id == id) found = true;
                if (!found) missing.push_back(id);
            }

    // JSON report
    std::string path = out + "/report.json";
    std::ofstream js(path);
    char tbuf[64];
    std::time_t now = std::time(nullptr);
    std::strftime(tbuf, sizeof tbuf, "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&now));
    js << "{\n  \"tool\": \"eden_verify\",\n  \"time\": \"" << tbuf << "\",\n  \"platform\": \"" << platformName()
       << "\",\n  \"gates\": \"" << gates << "\",\n  \"runSeed\": \"0x" << hex64(seed) << "\",\n  \"quick\": "
       << (quick ? "true" : "false") << ",\n  \"hardwareThreads\": " << hardwareThreads()
       << ",\n  \"generatorVersion\": " << kGeneratorVersion << ",\n  \"worldSeed\": \"0x" << hex64(world.atlas.params.seed)
       << "\",\n  \"atlasContentKey\": \"0x" << hex64(world.atlas.contentKey()) << "\",\n  \"seconds\": "
       << Ctx::num(secondsSince(tStart)) << ",\n  \"peakRssBytes\": " << processPeakRssBytes() << ",\n  \"missing\": [";
    for (size_t i = 0; i < missing.size(); ++i) js << (i ? "," : "") << "\"" << missing[i] << "\"";
    js << "],\n  \"results\": [\n";
    for (size_t i = 0; i < results.size(); ++i) {
        auto& r = results[i];
        js << "    {\"id\": \"" << r.def->id << "\", \"gate\": \"" << r.def->gate << "\", \"kind\": \"" << r.def->kind
           << "\", \"title\": \"" << Ctx::esc(r.def->title) << "\", \"status\": \"" << statusName(r.status)
           << "\", \"seconds\": " << Ctx::num(r.seconds) << ", \"checks\": " << r.ctx->checks()
           << ", \"failedChecks\": " << r.ctx->failed() << ",\n     \"metrics\": {";
        bool first = true;
        for (auto& [k, v] : r.ctx->metrics()) {
            js << (first ? "" : ", ") << "\"" << k << "\": " << v;
            first = false;
        }
        js << "},\n     \"notes\": [";
        for (size_t n = 0; n < r.ctx->notes().size(); ++n) js << (n ? ", " : "") << "\"" << Ctx::esc(r.ctx->notes()[n]) << "\"";
        js << "],\n     \"failures\": [";
        for (size_t n = 0; n < r.ctx->failures().size(); ++n)
            js << (n ? ", " : "") << "\"" << Ctx::esc(r.ctx->failures()[n]) << "\"";
        js << "]}" << (i + 1 < results.size() ? "," : "") << "\n";
    }
    js << "  ]\n}\n";
    js.close();

    std::printf("\nSUMMARY: %d passed, %d failed, %d skipped, %zu missing  (%.1f s, peak RSS %s)\n", passes, failures, skips,
                missing.size(), secondsSince(tStart), fmtBytes(double(processPeakRssBytes())).c_str());
    for (auto& m : missing) std::printf("  MISSING %s\n", m.c_str());
    for (auto& r : results)
        if (r.status != Status::Pass) std::printf("  %s %s\n", statusName(r.status), r.def->id.c_str());
    std::printf("report: %s\n", path.c_str());
    return (failures == 0 && skips == 0 && missing.empty()) ? 0 : 1;
}
