// EDEN Planetary Workbench: automation. Capture scripts, the UI manifest (named widget rectangles so
// an external driver can click the real interface) and the multi-location performance trace.
//
// Script commands (one per line, '#' starts a comment):
//   view LAT LON DIST [HEADING PITCH]      set the orbit camera immediately
//   fly LAT LON DIST [HEADING PITCH SECS]  animated flight
//   descent LAT LON SECS [END_PITCH]       continuous descent from the current camera to 2 m above ground
//   wait SECS                              keep rendering for SECS
//   settle [TIMEOUT]                       wait until streaming is idle (default timeout 60 s)
//   select LAT LON                         select and inspect a point
//   search NAME                            fly to a named place (first search hit)
//   projection globe|map    overlay N    labels 0|1    grid 0|1    ui hide|show
//   shot PATH                              window capture (scene and interface)
//   sceneshot PATH                         scene only, at render resolution
//   record DIR [EVERY]    stoprecord       dump every Nth frame as PNG
//   log TEXT                               write TEXT to the log
//   quit                                   exit (code 0)
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <ctime>
#include <random>
#include <sstream>

#include "app.h"
#include "app_util.h"
#include "eden/content.h"
#include "eden/sysinfo.h"
#include "imgui.h"

namespace fs = std::filesystem;

namespace eden {

void App::uiMark(const char* name) {
    if (opt_.uiManifestPath.empty()) return;
    ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    uiRects_.push_back({name, a.x, a.y, b.x, b.y});
}

void App::uiState(const std::string& key, const std::string& value) {
    for (auto& kv : uiStateKv_)
        if (kv.first == key) {
            kv.second = value;
            return;
        }
    uiStateKv_.push_back({key, value});
}

void App::writeUiManifest() {
    std::string tmp = opt_.uiManifestPath + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) return;
    CameraPose p = currentPose();
    GeoCoord cg = pcpfToGeo(p.position);
    std::fprintf(f, "{\n  \"frame\": %llu,\n  \"time\": %.3f,\n  \"window\": [%d, %d],\n", (unsigned long long)frame_, clock_, winW_, winH_);
    std::fprintf(f, "  \"camera\": {\"lat\": %.6f, \"lon\": %.6f, \"altitude\": %.2f, \"aboveGround\": %.2f},\n", cg.latDeg, cg.lonDeg,
                 cg.elevation, hudAltitude());
    std::fprintf(f, "  \"settled\": %s,\n  \"projection\": \"%s\",\n", streamingSettled() ? "true" : "false", projection_ == 0 ? "globe" : "map");
    if (hasSelection_ && selSampleValid_)
        std::fprintf(f, "  \"selection\": {\"lat\": %.6f, \"lon\": %.6f, \"elevation\": %.2f, \"waterDepth\": %.2f, \"biome\": \"%s\"},\n",
                     selSample_.latDeg, selSample_.lonDeg, selSample_.elevation, selSample_.waterDepth, biomeInfo(selSample_.biome).name);
    std::fprintf(f, "  \"state\": {");
    for (size_t i = 0; i < uiStateKv_.size(); ++i)
        std::fprintf(f, "%s\"%s\": \"%s\"", i ? ", " : "", jsonEscape(uiStateKv_[i].first).c_str(), jsonEscape(uiStateKv_[i].second).c_str());
    std::fprintf(f, "},\n  \"widgets\": {\n");
    for (size_t i = 0; i < uiRects_.size(); ++i) {
        const UiRect& r = uiRects_[i];
        std::fprintf(f, "    \"%s\": [%.1f, %.1f, %.1f, %.1f]%s\n", jsonEscape(r.name).c_str(), r.x0, r.y0, r.x1, r.y1,
                     i + 1 < uiRects_.size() ? "," : "");
    }
    std::fprintf(f, "  }\n}\n");
    std::fclose(f);
    std::error_code ec;
    fs::rename(tmp, opt_.uiManifestPath, ec);
    if (ec) {
        fs::remove(opt_.uiManifestPath, ec);
        fs::rename(tmp, opt_.uiManifestPath, ec);
    }
}

// ------------------------------------------------------------------ scripts
void App::stepScript(double dt) {
    if (script_.empty() || scriptPc_ >= script_.size()) return;
    if (scriptWait_ > 0) {
        scriptWait_ -= dt;
        return;
    }
    if (scriptBlockingSettle_) {
        scriptSettleTimeout_ -= dt;
        if (streamingSettled()) {
            if (++scriptSettleFrames_ < 5) return;
        } else {
            scriptSettleFrames_ = 0;
            if (scriptSettleTimeout_ > 0) return;
            logLine("script: settle timed out");
        }
        scriptBlockingSettle_ = false;
    }
    if (descentActive_) return;  // a descent runs to completion before the next command
    // run commands until one blocks
    while (scriptPc_ < script_.size()) {
        std::string line = script_[scriptPc_++];
        size_t hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        std::istringstream ss(line);
        std::string cmd;
        if (!(ss >> cmd)) continue;
        std::vector<double> n;
        std::string rest;
        std::getline(ss, rest);
        {
            std::istringstream ns(rest);
            double v;
            while (ns >> v) n.push_back(v);
        }
        size_t a = rest.find_first_not_of(" \t");
        std::string arg = a == std::string::npos ? "" : rest.substr(a);
        while (!arg.empty() && (arg.back() == ' ' || arg.back() == '\t')) arg.pop_back();
        logLine("script: " + cmd + (arg.empty() ? "" : " " + arg));
        if (cmd == "view" && n.size() >= 3) {
            if (descentActive_) finishDescent();
            cam_->lookAt(n[0], n[1], n[2], n.size() > 3 ? n[3] : 0.0, n.size() > 4 ? n[4] : -90.0);
        } else if (cmd == "fly" && n.size() >= 3) {
            cam_->flyTo(n[0], n[1], n[2], n.size() > 3 ? n[3] : 0.0, n.size() > 4 ? n[4] : -60.0, n.size() > 5 ? n[5] : 4.0);
            scriptWait_ = n.size() > 5 ? n[5] : 4.0;
            return;
        } else if (cmd == "descent" && n.size() >= 3) {
            setSelection(unitFromLatLon(n[0], n[1]));
            startDescentTo(n[0], n[1], n[2], n.size() > 3 ? n[3] : -8.0);
            return;
        } else if (cmd == "wait" && !n.empty()) {
            scriptWait_ = n[0];
            return;
        } else if (cmd == "settle") {
            scriptBlockingSettle_ = true;
            scriptSettleFrames_ = 0;
            scriptSettleTimeout_ = n.empty() ? 60.0 : n[0];
            return;
        } else if (cmd == "select" && n.size() >= 2) {
            setSelection(unitFromLatLon(n[0], n[1]));
        } else if (cmd == "search") {
            auto hits = places_.search(arg, 1);
            if (hits.empty()) {
                logLine("script: no place matches '" + arg + "'");
            } else {
                DVec3 d = unitFromLatLon(hits[0]->lat, hits[0]->lon);
                setSelection(d);
                flyToDir(d, hits[0]->viewDistance, 3.0);
                scriptWait_ = 3.0;
                return;
            }
        } else if (cmd == "projection") {
            setProjection(arg == "map" ? 1 : 0);
        } else if (cmd == "overlay" && !n.empty()) {
            overlay_ = std::clamp(int(n[0]), 0, 3);
        } else if (cmd == "labels" && !n.empty()) {
            showLabels_ = n[0] != 0;
        } else if (cmd == "grid" && !n.empty()) {
            showGrid_ = n[0] != 0;
        } else if (cmd == "ui") {
            uiHidden_ = arg == "hide";
        } else if (cmd == "shot" || cmd == "sceneshot") {
            // capture at the end of this frame: the frame must be rendered first
            if (cmd == "shot") {
                opt_.screenshotPath = arg;
                shotPending_ = true;
                shotTimeout_ = 0.0;  // immediately (the script settles explicitly)
                opt_.exitAfterShot = false;
            } else {
                takeScreenshot(arg);
                logLine("sceneshot " + arg);
            }
            return;
        } else if (cmd == "record") {
            std::istringstream as(arg);
            std::string dir;
            int every = 1;
            as >> dir >> every;
            std::error_code ec;
            fs::create_directories(dir, ec);
            recordDir_ = dir;
            recordEvery_ = std::max(1, every);
            recordIndex_ = 0;
        } else if (cmd == "stoprecord") {
            logLine(strf("recorded %d frames to %s", recordIndex_, recordDir_.c_str()));
            recordDir_.clear();
        } else if (cmd == "log") {
            // already logged above
        } else if (cmd == "quit") {
            running_ = false;
            return;
        } else {
            logLine("script: unknown or incomplete command: " + line);
            exitCode_ = 5;
        }
    }
}

// ------------------------------------------------------------------ performance trace
void App::startTrace() {
    traceSeed_ = opt_.traceSeed ? opt_.traceSeed : uint64_t(std::random_device{}()) * 2654435761ULL + uint64_t(std::time(nullptr));
    std::mt19937_64 rng(traceSeed_);
    std::uniform_real_distribution<double> U(0.0, 1.0);
    tour_ = TourPath{};
    tour_.secondsPerStop = opt_.traceSecondsPerStop;
    tourNames_.clear();
    int guard = 0;
    while (int(tour_.stops.size()) < opt_.traceStops && guard++ < 100000) {
        // uniform on the sphere; keep a mix of land (3 of 4) and coast/ocean stops
        double z = 2.0 * U(rng) - 1.0, lon = U(rng) * 360.0 - 180.0;
        double lat = std::asin(z) * kRadToDeg;
        DVec3 d = unitFromLatLon(lat, lon);
        SurfaceSample s = world_.sampler->sample(d, SampleDetail::Overview);
        bool wantLand = (tour_.stops.size() % 4) != 3;
        if (wantLand != !s.isWet()) continue;
        TourStop st;
        st.where = GeoCoord{lat, lon, 0};
        st.ground = surfaceHeightAt(*world_.sampler, d);
        st.lowAltitude = 40.0;
        tour_.stops.push_back(st);
        tourNames_.push_back(strf("%s %s, %s", wantLand ? "land" : "water", fmtLatLon(lat, lon).c_str(), biomeInfo(s.biome).name));
    }
    traceFrames_.clear();
    traceFrames_.reserve(size_t(tour_.duration() * 70));
    traceT_ = 0;
    traceActive_ = true;
    traceStart_ = std::chrono::steady_clock::now();
    logLine(strf("trace: %zu stops, %.0f s, seed %llu", tour_.stops.size(), tour_.duration(), (unsigned long long)traceSeed_));
    for (size_t i = 0; i < tourNames_.size(); ++i) logLine(strf("  stop %zu: %s", i, tourNames_[i].c_str()));
}

void App::stepTrace(double dt) {
    if (!traceActive_) return;
    traceT_ += dt;
    if (traceT_ >= tour_.duration()) {
        finishTrace();
        running_ = false;
        return;
    }
    overrideValue_ = tour_.at(traceT_);
    overridePose_ = true;
    if (frame_ > 0) {
        const StreamingStats& s = streamer_->stats();
        FrameTimes ft = renderer_.times();
        TraceFrame f;
        f.t = float(traceT_);
        f.frameMs = float(frameMs_);
        f.cpuMs = float(cpuMs_);
        f.gpuMs = ft.gpuValid ? float(ft.gpuMs) : -1.0f;
        f.alt = float(length(overrideValue_.position) - kPlanetRadius);
        f.drawn = uint32_t(s.drawn);
        f.queued = uint32_t(s.queued);
        f.inFlight = uint32_t(s.inFlight);
        f.uploads = uint32_t(s.uploadsThisFrame);
        f.cpuBytes = s.cpuBytes;
        f.gpuBytes = s.gpuBytes;
        f.rss = (frame_ % 30) == 0 || traceFrames_.empty() ? processRssBytes() : traceFrames_.back().rss;
        f.stop = int(traceT_ / tour_.secondsPerStop);
        traceFrames_.push_back(f);
    }
}

void App::finishTrace() {
    if (!traceActive_) return;
    traceActive_ = false;
    overridePose_ = false;
    auto pct = [](std::vector<float> v, double p) {
        if (v.empty()) return 0.0;
        std::sort(v.begin(), v.end());
        size_t i = size_t(std::clamp(p * (v.size() - 1), 0.0, double(v.size() - 1)));
        return double(v[i]);
    };
    std::vector<float> fm, cm, gm;
    uint64_t peakCpu = 0, peakGpu = 0, peakRss = 0;
    for (auto& f : traceFrames_) {
        fm.push_back(f.frameMs);
        cm.push_back(f.cpuMs);
        if (f.gpuMs >= 0) gm.push_back(f.gpuMs);
        peakCpu = std::max<uint64_t>(peakCpu, f.cpuBytes);
        peakGpu = std::max<uint64_t>(peakGpu, f.gpuBytes);
        peakRss = std::max<uint64_t>(peakRss, f.rss);
    }
    double total = 0;
    for (float v : fm) total += v;
    double avgFps = total > 0 ? 1000.0 * fm.size() / total : 0;
    const StreamingStats& s = streamer_->stats();
    std::error_code ec;
    fs::path parent = fs::path(opt_.tracePath).parent_path();
    if (!parent.empty()) fs::create_directories(parent, ec);
    FILE* f = std::fopen(opt_.tracePath.c_str(), "w");
    if (!f) {
        logLine("trace: cannot write " + opt_.tracePath);
        return;
    }
    std::fprintf(f, "{\n  \"product\": \"EDEN Planetary Workbench\",\n  \"time\": \"%s\",\n", isoTimeNow().c_str());
    std::fprintf(f, "  \"hardware\": {\"cpu\": \"%s\", \"threads\": %u, \"memoryBytes\": %llu, \"os\": \"%s\"},\n", jsonEscape(cpuModelName()).c_str(),
                 hardwareThreadCount(), (unsigned long long)totalPhysicalMemoryBytes(), jsonEscape(osDescription()).c_str());
    std::fprintf(f, "  \"gpu\": {\"renderer\": \"%s\", \"vendor\": \"%s\", \"version\": \"%s\", \"reversedZ\": %s},\n",
                 jsonEscape(renderer_.glRenderer).c_str(), jsonEscape(renderer_.glVendor).c_str(), jsonEscape(renderer_.glVersion).c_str(),
                 renderer_.reversedZ() ? "true" : "false");
    std::fprintf(f,
                 "  \"settings\": {\"window\": [%d, %d], \"renderResolution\": [%d, %d], \"renderScale\": %.3f, \"vsync\": %d, "
                 "\"pixelError\": %.3f, \"cpuBudgetBytes\": %llu, \"gpuBudgetBytes\": %llu, \"workers\": %d, \"diskCache\": %s},\n",
                 drawW_, drawH_, renderer_.renderW(), renderer_.renderH(), renderScale_, vsync_, streamCfg_.pixelError,
                 (unsigned long long)streamCfg_.cpuBudgetBytes, (unsigned long long)streamCfg_.gpuBudgetBytes, streamCfg_.workers,
                 streamCfg_.diskCache ? "true" : "false");
    std::fprintf(f, "  \"seed\": %llu,\n  \"secondsPerStop\": %.1f,\n  \"stops\": [\n", (unsigned long long)traceSeed_, tour_.secondsPerStop);
    for (size_t i = 0; i < tour_.stops.size(); ++i) {
        std::vector<float> sf;
        for (auto& fr : traceFrames_)
            if (fr.stop == int(i)) sf.push_back(fr.frameMs);
        std::fprintf(f, "    {\"name\": \"%s\", \"lat\": %.5f, \"lon\": %.5f, \"ground\": %.1f, \"frames\": %zu, \"frameMsP50\": %.2f, \"frameMsP95\": %.2f}%s\n",
                     jsonEscape(tourNames_[i]).c_str(), tour_.stops[i].where.latDeg, tour_.stops[i].where.lonDeg, tour_.stops[i].ground,
                     sf.size(), pct(sf, 0.5), pct(sf, 0.95), i + 1 < tour_.stops.size() ? "," : "");
    }
    std::fprintf(f, "  ],\n  \"summary\": {\"frames\": %zu, \"seconds\": %.2f, \"avgFps\": %.2f, ", traceFrames_.size(), total / 1000.0, avgFps);
    std::fprintf(f, "\"frameMs\": {\"p50\": %.2f, \"p95\": %.2f, \"p99\": %.2f, \"max\": %.2f}, ", pct(fm, 0.5), pct(fm, 0.95), pct(fm, 0.99), pct(fm, 1.0));
    std::fprintf(f, "\"cpuMs\": {\"p50\": %.2f, \"p95\": %.2f}, ", pct(cm, 0.5), pct(cm, 0.95));
    if (gm.empty()) std::fprintf(f, "\"gpuMs\": null, ");
    else std::fprintf(f, "\"gpuMs\": {\"p50\": %.2f, \"p95\": %.2f}, ", pct(gm, 0.5), pct(gm, 0.95));
    std::fprintf(f, "\"peakTileCpuBytes\": %llu, \"peakTileGpuBytes\": %llu, \"peakRssBytes\": %llu, \"processPeakRssBytes\": %llu, ",
                 (unsigned long long)peakCpu, (unsigned long long)peakGpu, (unsigned long long)peakRss, (unsigned long long)processPeakRssBytes());
    std::fprintf(f, "\"tileLatencyMs\": {\"p50\": %.1f, \"p95\": %.1f, \"max\": %.1f, \"count\": %llu}, ", s.latency.p50, s.latency.p95, s.latency.max,
                 (unsigned long long)s.latency.count);
    std::fprintf(f, "\"tilesGenerated\": %llu, \"diskHits\": %llu},\n", (unsigned long long)s.generated, (unsigned long long)s.diskHits);
    std::fprintf(f, "  \"framesCsv\": \"%s\"\n}\n", jsonEscape(fs::path(opt_.tracePath).filename().string() + ".frames.csv").c_str());
    std::fclose(f);
    FILE* c = std::fopen((opt_.tracePath + ".frames.csv").c_str(), "w");
    if (c) {
        std::fprintf(c, "t,stop,frame_ms,cpu_ms,gpu_ms,altitude_m,drawn,queued,in_flight,uploads,tile_cpu_bytes,tile_gpu_bytes,rss_bytes\n");
        for (auto& fr : traceFrames_)
            std::fprintf(c, "%.4f,%d,%.3f,%.3f,%.3f,%.1f,%u,%u,%u,%u,%llu,%llu,%llu\n", fr.t, fr.stop, fr.frameMs, fr.cpuMs, fr.gpuMs, fr.alt, fr.drawn,
                         fr.queued, fr.inFlight, fr.uploads, (unsigned long long)fr.cpuBytes, (unsigned long long)fr.gpuBytes,
                         (unsigned long long)fr.rss);
        std::fclose(c);
    }
    logLine(strf("trace: %zu frames, avg %.1f fps, frame p50 %.1f p95 %.1f ms, tile latency p95 %.0f ms -> %s", traceFrames_.size(), avgFps,
                 pct(fm, 0.5), pct(fm, 0.95), s.latency.p95, opt_.tracePath.c_str()));
}

}  // namespace eden
