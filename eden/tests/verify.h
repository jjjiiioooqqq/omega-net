// Minimal test framework for the headless verifier (eden_verify).
//
// Every check records PASS / FAIL / SKIP with metrics and messages into JSON reports. The aggregate
// verifier (Verify-Eden.ps1 / verify_eden.sh) fails when a required check is missing, skipped or
// failed. Numerical-model checks and visual-review items are reported separately.
#pragma once
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "eden/atlas.h"
#include "eden/sampler.h"

namespace eden {
class Settlements;  // optional (Gate B)
}

namespace eden::verify {

enum class Status { Pass, Fail, Skip };
inline const char* statusName(Status s) { return s == Status::Pass ? "PASS" : s == Status::Fail ? "FAIL" : "SKIP"; }

struct Env {
    std::string outDir;
    std::string contentDir;
    std::string cacheDir;
    uint64_t runSeed = 0;
    bool quick = false;
    const Atlas* atlas = nullptr;
    WorldSampler* sampler = nullptr;          // terrain + settlements (when built)
    WorldSampler* terrainSampler = nullptr;   // terrain only
    const Settlements* settlements = nullptr;
    int threads = 4;
};

class Ctx {
public:
    explicit Ctx(const Env& env) : env(env) {}
    const Env& env;
    void metric(const std::string& k, double v) { metrics_[k] = num(v); }
    void metricStr(const std::string& k, const std::string& v) { metrics_[k] = "\"" + esc(v) + "\""; }
    void metricRaw(const std::string& k, const std::string& json) { metrics_[k] = json; }
    void note(const std::string& m) {
        notes_.push_back(m);
        std::printf("      %s\n", m.c_str());
    }
    // check(): records failure (does not abort)
    bool check(bool ok, const std::string& what) {
        ++checks_;
        if (!ok) {
            ++failed_;
            if (failMsgs_.size() < 40) failMsgs_.push_back(what);
            std::printf("      FAIL: %s\n", what.c_str());
        }
        return ok;
    }
    void skip(const std::string& why) {
        skipped_ = true;
        notes_.push_back("SKIP: " + why);
    }
    int checks() const { return checks_; }
    int failed() const { return failed_; }
    bool skipped() const { return skipped_; }
    const std::map<std::string, std::string>& metrics() const { return metrics_; }
    const std::vector<std::string>& notes() const { return notes_; }
    const std::vector<std::string>& failures() const { return failMsgs_; }
    static std::string num(double v) {
        if (!std::isfinite(v)) return "null";
        char b[64];
        std::snprintf(b, sizeof b, "%.10g", v);
        return b;
    }
    static std::string esc(const std::string& s) {
        std::string o;
        for (char c : s) {
            if (c == '"' || c == '\\') o += '\\';
            if (c == '\n') {
                o += "\\n";
                continue;
            }
            o += c;
        }
        return o;
    }

private:
    std::map<std::string, std::string> metrics_;
    std::vector<std::string> notes_, failMsgs_;
    int checks_ = 0, failed_ = 0;
    bool skipped_ = false;
};

struct TestDef {
    std::string id;     // e.g. "A.sampler.coordinates"
    std::string gate;   // A, B, C, D
    std::string kind;   // "numeric" or "visual"
    std::string title;
    bool required = true;
    std::function<void(Ctx&)> fn;
};

std::vector<TestDef>& registry();
struct Registrar {
    Registrar(TestDef d) { registry().push_back(std::move(d)); }
};

#define EDEN_CAT2(a, b) a##b
#define EDEN_CAT(a, b) EDEN_CAT2(a, b)
#define EDEN_TEST(ID, GATE, KIND, TITLE)                                                                  \
    static void EDEN_CAT(test_fn_, __LINE__)(::eden::verify::Ctx & ctx);                                  \
    static ::eden::verify::Registrar EDEN_CAT(test_reg_, __LINE__)(                                       \
        ::eden::verify::TestDef{ID, GATE, KIND, TITLE, true, &EDEN_CAT(test_fn_, __LINE__)});             \
    static void EDEN_CAT(test_fn_, __LINE__)(::eden::verify::Ctx & ctx)

// helpers shared by test files
size_t processRssBytes();
size_t processPeakRssBytes();
std::string fmtBytes(double b);
double secondsSince(std::chrono::steady_clock::time_point t);
std::string jsonArray(const std::vector<double>& v);

}  // namespace eden::verify
