#include "eden/streaming.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

#include "eden/content.h"
#include "eden/parallel.h"

namespace eden {

namespace fs = std::filesystem;

void tileAnalyticBounds(const TileKey& k, double minE, double maxE, DVec3& center, double& radius, double& angRadius) {
    DVec3 dirs[9];
    int n = 0;
    for (int j = 0; j <= 2; ++j)
        for (int i = 0; i <= 2; ++i) dirs[n++] = faceToDir(k.face, k.s0() + k.size() * 0.5 * i, k.t0() + k.size() * 0.5 * j);
    DVec3 c = k.centerDir();
    angRadius = 0;
    for (auto& d : dirs) angRadius = std::max(angRadius, std::acos(std::clamp(dot(d, c), -1.0, 1.0)));
    // the patch bulges outward beyond its corner chords: include the centre at max radius
    DVec3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    auto grow = [&](const DVec3& p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    };
    for (auto& d : dirs) {
        grow(d * (kPlanetRadius + minE));
        grow(d * (kPlanetRadius + maxE));
    }
    center = (lo + hi) * 0.5;
    radius = 0;
    for (auto& d : dirs) {
        radius = std::max(radius, length(d * (kPlanetRadius + minE) - center));
        radius = std::max(radius, length(d * (kPlanetRadius + maxE) - center));
    }
    // edges between the 3x3 sample directions bulge by at most R*(1-cos(step/2)) outward
    double step = angRadius;  // generous
    radius += (kPlanetRadius + maxE) * (1.0 - std::cos(std::min(step, 1.2) * 0.5));
}

TileStreamer::TileStreamer(const WorldSampler& ws, TileGpuBackend& gpu, const StreamingConfig& cfg, uint64_t contentKey)
    : ws_(ws), gpu_(gpu), cfg_(cfg), contentKey_(contentKey) {
    t0_ = std::chrono::steady_clock::now();
    // Occluder for horizon culling: a sphere inside all terrain that could be seen. Dry land never
    // lies below the lowest land cell of the atlas minus the detail amplitude; seafloor below the
    // sea surface is hidden by the water surface itself, so the occluder is the lower of the two.
    double minLand = 0;
    const Atlas& a = ws_.atlas();
    for (size_t i = 0; i < a.elevation.size(); ++i)
        if (a.flags[i] & kFlagLand) minLand = std::min(minLand, double(a.elevation[i]));
    occluderRadius_ = kPlanetRadius + std::min(minLand, 0.0) - 600.0;
    int nw = cfg_.workers > 0 ? cfg_.workers : std::max(1, int(hardwareThreads()) - 1);
    latRing_.assign(4096, 0);
    genRing_.assign(4096, 0);
    for (int i = 0; i < nw; ++i) workers_.emplace_back([this] { workerLoop(); });
    if (cfg_.diskCache && !cfg_.diskCacheDir.empty()) {
        std::error_code ec;
        fs::create_directories(cfg_.diskCacheDir, ec);
    }
}

TileStreamer::~TileStreamer() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
        queue_.clear();
    }
    cv_.notify_all();
    for (auto& t : workers_) t.join();
    for (auto& [k, e] : entries_)
        if (e.gpu) gpu_.release(e.gpu);
}

double TileStreamer::now() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0_).count();
}

std::string TileStreamer::tilePath(const TileKey& k) const {
    if (cfg_.diskCacheDir.empty()) return {};
    char buf[96];
    snprintf(buf, sizeof buf, "/L%02u/F%u/%u_%u.etl", unsigned(k.level), unsigned(k.face), k.x, k.y);
    return cfg_.diskCacheDir + buf;
}

std::shared_ptr<TileMesh> TileStreamer::produce(const TileKey& k, bool& fromDisk) {
    fromDisk = false;
    std::string path = (cfg_.diskCache && !cfg_.diskCacheDir.empty()) ? tilePath(k) : std::string();
    if (!path.empty()) {
        auto m = loadTileMesh(path, k, contentKey_);
        if (m) {
            fromDisk = true;
            diskHits_++;
            return m;
        }
    }
    TileGenOptions go;
    go.structures = cfg_.structures;
    auto m = generateTile(ws_, k, go);
    generated_++;
    genMicros_ += uint64_t(m->genMillis * 1000.0);
    if (!path.empty()) {
        if (diskBytes_.load() < cfg_.diskBudgetBytes) {
            std::error_code ec;
            fs::create_directories(fs::path(path).parent_path(), ec);
            if (saveTileMesh(*m, path, contentKey_)) {
                diskWrites_++;
                diskBytes_ += m->byteSize();
            }
        } else {
            diskRejects_++;
        }
    }
    return m;
}

void TileStreamer::workerLoop() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            job = queue_.back();
            queue_.pop_back();
            inFlight_.insert(job.key.packed());
        }
        bool fromDisk = false;
        auto m = produce(job.key, fromDisk);
        {
            std::lock_guard<std::mutex> lk(mu_);
            inFlight_.erase(job.key.packed());
            completedKeys_.insert(job.key.packed());
            completed_.push_back(m);
        }
    }
}

TileStreamer::Entry& TileStreamer::entry(const TileKey& k) {
    auto it = entries_.find(k.packed());
    if (it != entries_.end()) return it->second;
    Entry& e = entries_[k.packed()];
    e.key = k;
    e.centerDir = k.centerDir();
    return e;
}

void TileStreamer::ensureBounds(Entry& e) {
    if (e.mesh) {
        if (!e.boundsReady) {
            e.boundCenter = e.mesh->boundCenter;
            e.boundRadius = e.mesh->boundRadius;
            e.maxElevation = std::max({e.mesh->maxElevation, e.mesh->maxSurface, 0.0}) + 50.0;
            double ang;
            DVec3 c;
            double r;
            tileAnalyticBounds(e.key, 0, 0, c, r, ang);
            e.angRadius = ang;
            e.boundsReady = true;
        }
        return;
    }
    if (e.angRadius == 0) {
        double lo = -11500.0, hi = 9500.0;
        if (e.key.level > 0) {
            // a child cannot leave its parent's elevation range by more than the detail added
            // between the two band limits (plus channels, pads and craters below the parent's
            // resolution); the margin is generous
            auto pit = entries_.find(e.key.parent().packed());
            if (pit != entries_.end() && pit->second.mesh) {
                double margin = 120.0 + 6.0 * tileGeometricError(e.key.level - 1);
                lo = std::max(lo, pit->second.mesh->minElevation - margin);
                hi = std::min(hi, std::max(pit->second.mesh->maxSurface, pit->second.mesh->maxElevation) + margin);
            }
        }
        tileAnalyticBounds(e.key, lo, hi, e.boundCenter, e.boundRadius, e.angRadius);
        e.maxElevation = std::max(hi, 0.0) + 1.0;
    }
}

bool TileStreamer::culled(Entry& e, const ViewCamera& cam, bool& horizon) const {
    horizon = false;
    if (cfg_.horizonCulling) {
        double d = length(cam.position);
        if (d > occluderRadius_) {
            double cosTheta = dot(cam.position, e.centerDir) / d;
            double theta = std::acos(std::clamp(cosTheta, -1.0, 1.0));
            double rmax = kPlanetRadius + e.maxElevation + 1.0;
            double reach = std::acos(std::clamp(occluderRadius_ / d, -1.0, 1.0)) +
                           std::acos(std::clamp(occluderRadius_ / rmax, -1.0, 1.0));
            if (theta - e.angRadius > reach) {
                horizon = true;
                return true;
            }
        }
    }
    if (cfg_.frustumCulling) {
        DVec3 f = normalize(cam.forward);
        DVec3 r = normalize(cross(f, cam.up));
        DVec3 u = cross(r, f);
        double ty = tanHalfFov_, tx = ty * cam.aspect;
        DVec3 c = e.boundCenter - cam.position;
        double rad = e.boundRadius;
        if (dot(c, f) < -rad) return true;
        const DVec3 planes[4] = {normalize(r - f * tx), normalize(-r - f * tx), normalize(u - f * ty), normalize(-u - f * ty)};
        for (auto& n : planes)
            if (dot(c, n) > rad) return true;
    }
    return false;
}

double TileStreamer::sse(const Entry& e, const ViewCamera& cam) const {
    double dist = length(e.boundCenter - cam.position) - e.boundRadius;
    dist = std::max(dist, 0.5);
    double K = cam.viewportHeight / (2.0 * tanHalfFov_);
    return tileGeometricError(e.key.level) * K / dist;
}

bool TileStreamer::drawable(const TileKey& k) const {
    auto it = entries_.find(k.packed());
    return it != entries_.end() && it->second.gpu != 0 && it->second.mesh;
}

void TileStreamer::want(const TileKey& k, double priority) {
    entry(k);  // every wanted key has a properly keyed entry
    auto [it, ins] = wanted_.emplace(k.packed(), priority);
    if (!ins) it->second = std::max(it->second, priority);
}

void TileStreamer::visit(const TileKey& k, const ViewCamera& cam) {
    Entry& e = entry(k);
    e.lastVisit = frame_;
    ensureBounds(e);
    stats_.visited++;
    double err = sse(e, cam);
    bool wasSplit = split_.count(k.packed()) != 0;
    double T = cfg_.pixelError;
    bool wantSplit = k.level < cfg_.maxLevel && (wasSplit ? err > T * (1.0 - cfg_.hysteresis) : err > T * (1.0 + cfg_.hysteresis));
    if (wantSplit) {
        bool ready = true;
        TileKey kids[4];
        bool kidCulled[4];
        for (int i = 0; i < 4; ++i) {
            kids[i] = k.child(i);
            Entry& c = entry(kids[i]);
            c.lastVisit = frame_;
            ensureBounds(c);
            bool hz;
            kidCulled[i] = culled(c, cam, hz);
            if (kidCulled[i]) {
                if (hz) stats_.culledHorizon++;
                else stats_.culledFrustum++;
                continue;
            }
            if (!drawable(kids[i])) {
                ready = false;
                want(kids[i], err + 1000.0 / (1 + k.level));
            }
        }
        if (ready) {
            split_.insert(k.packed());
            for (int i = 0; i < 4; ++i)
                if (!kidCulled[i]) visit(kids[i], cam);
            return;
        }
        stats_.fallbackParents++;
    } else {
        split_.erase(k.packed());
    }
    if (drawable(k)) {
        DrawTile dt;
        dt.key = k;
        dt.mesh = e.mesh;
        dt.gpu = e.gpu;
        dt.sse = err;
        draw_.push_back(std::move(dt));
    } else {
        want(k, err + 2000.0);
    }
}

void TileStreamer::integrateCompleted() {
    std::vector<std::shared_ptr<TileMesh>> done;
    {
        std::lock_guard<std::mutex> lk(mu_);
        done.swap(completed_);
        completedKeys_.clear();
    }
    double t = now();
    for (auto& m : done) {
        Entry& e = entry(m->key);
        if (e.mesh) continue;
        e.mesh = m;
        e.state = State::Cpu;
        e.boundsReady = false;
        ensureBounds(e);
        stats_.cpuBytes += m->byteSize();
        stats_.cpuTiles++;
        stats_.completedThisFrame++;
        if (e.requestedAt >= 0) recordLatency(genRing_, genHead_, genCount_, (t - e.requestedAt) * 1000.0);
    }
}

void TileStreamer::issueRequests() {
    double t = now();
    // latency is measured from the request that is finally served: a tile that left the request
    // set (camera moved on) starts a fresh clock if it is wanted again later
    for (uint64_t pk : requestedPrev_)
        if (!wanted_.count(pk)) {
            auto it = entries_.find(pk);
            if (it != entries_.end()) it->second.requestedAt = -1;
        }
    requestedPrev_.clear();
    for (auto& [pk, pri] : wanted_) requestedPrev_.push_back(pk);
    std::vector<Job> jobs;
    jobs.reserve(wanted_.size());
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& [pk, pri] : wanted_) {
        auto eit = entries_.find(pk);
        if (eit == entries_.end()) continue;
        Entry& e = eit->second;
        if (e.requestedAt < 0) e.requestedAt = t;
        e.priority = pri;
        if (e.mesh) continue;  // resident: waits for upload
        if (completedKeys_.count(pk)) continue;  // finished, integrated next frame
        if (inFlight_.count(pk)) {
            e.state = State::InFlight;
            continue;
        }
        jobs.push_back({pri, e.key});
    }
    std::sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return a.key.packed() < b.key.packed();
    });
    if (int(jobs.size()) > cfg_.maxQueue) jobs.erase(jobs.begin(), jobs.end() - cfg_.maxQueue);
    // tiles that dropped out of the request set lose their queued state
    for (auto& j : queue_) {
        auto it = entries_.find(j.key.packed());
        if (it != entries_.end() && it->second.state == State::Queued) it->second.state = State::None;
    }
    queue_ = std::move(jobs);
    for (auto& j : queue_) entries_.find(j.key.packed())->second.state = State::Queued;
    stats_.queued = int(queue_.size());
    stats_.inFlight = int(inFlight_.size());
    cv_.notify_all();
}

void TileStreamer::doUploads() {
    std::vector<std::pair<double, uint64_t>> cand;
    for (auto& [pk, pri] : wanted_) {
        auto it = entries_.find(pk);
        if (it != entries_.end() && it->second.mesh && !it->second.gpu) cand.push_back({pri, pk});
    }
    std::sort(cand.begin(), cand.end(), [](auto& a, auto& b) { return a.first > b.first || (a.first == b.first && a.second < b.second); });
    stats_.pendingUpload = int(cand.size());
    double t = now();
    for (auto& [pri, pk] : cand) {
        if (stats_.uploadsThisFrame >= cfg_.maxUploadsPerFrame) break;
        Entry& e = entries_[pk];
        size_t bytes = gpu_.bytesFor(*e.mesh);
        if (stats_.uploadsThisFrame > 0 && stats_.uploadBytesThisFrame + bytes > cfg_.maxUploadBytesPerFrame) break;
        e.gpu = gpu_.upload(*e.mesh);
        e.gpuBytes = bytes;
        stats_.gpuBytes += bytes;
        stats_.gpuTiles++;
        stats_.uploadsThisFrame++;
        stats_.uploadBytesThisFrame += bytes;
        stats_.pendingUpload--;
        if (e.requestedAt >= 0) {
            recordLatency(latRing_, latHead_, latCount_, (t - e.requestedAt) * 1000.0);
            e.requestedAt = -1;
        }
    }
}

void TileStreamer::evict() {
    std::unordered_set<uint64_t> drawnNow;
    for (auto& d : draw_) drawnNow.insert(d.key.packed());
    auto evictable = [&](const Entry& e) {
        return e.key.level > cfg_.pinnedLevels && frame_ - e.lastVisit >= uint64_t(cfg_.evictAfterFrames) &&
               !drawnNow.count(e.key.packed()) && !wanted_.count(e.key.packed());
    };
    if (stats_.gpuBytes > cfg_.gpuBudgetBytes) {
        std::vector<std::pair<uint64_t, uint64_t>> c;  // lastVisit, key
        for (auto& [pk, e] : entries_)
            if (e.gpu && evictable(e)) c.push_back({e.lastVisit, pk});
        std::sort(c.begin(), c.end());
        for (auto& [lv, pk] : c) {
            if (stats_.gpuBytes <= cfg_.gpuBudgetBytes) break;
            Entry& e = entries_[pk];
            gpu_.release(e.gpu);
            e.gpu = 0;
            stats_.gpuBytes -= e.gpuBytes;
            stats_.gpuTiles--;
            e.gpuBytes = 0;
            stats_.evictedGpu++;
        }
    }
    if (stats_.cpuBytes > cfg_.cpuBudgetBytes) {
        std::vector<std::pair<uint64_t, uint64_t>> c;
        for (auto& [pk, e] : entries_)
            if (e.mesh && evictable(e)) c.push_back({e.lastVisit, pk});
        std::sort(c.begin(), c.end());
        for (auto& [lv, pk] : c) {
            if (stats_.cpuBytes <= cfg_.cpuBudgetBytes) break;
            Entry& e = entries_[pk];
            if (e.gpu) {
                gpu_.release(e.gpu);
                stats_.gpuBytes -= e.gpuBytes;
                stats_.gpuTiles--;
                e.gpu = 0;
                e.gpuBytes = 0;
                stats_.evictedGpu++;
            }
            stats_.cpuBytes -= e.mesh->byteSize();
            stats_.cpuTiles--;
            e.mesh.reset();
            e.state = State::None;
            e.boundsReady = false;
            e.angRadius = 0;
            stats_.evictedCpu++;
        }
    }
    // forget bookkeeping-only entries that have not been visited for a while
    if (entries_.size() > 4096) {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto it = entries_.begin(); it != entries_.end();) {
            Entry& e = it->second;
            if (!e.mesh && !e.gpu && e.key.level > cfg_.pinnedLevels && frame_ - e.lastVisit > 240 &&
                e.state != State::Queued && !inFlight_.count(it->first) && !wanted_.count(it->first))
                it = entries_.erase(it);
            else
                ++it;
        }
    }
}

void TileStreamer::balanceAndMorph(const ViewCamera& cam) {
    std::unordered_map<uint64_t, size_t> where;
    for (size_t i = 0; i < draw_.size(); ++i) where[draw_[i].key.packed()] = i;
    auto findCoarser = [&](const DVec3& probe, int fromLevel) -> int {  // returns level of a drawn tile <= fromLevel, or -1
        for (int lv = fromLevel; lv >= 0; --lv) {
            TileKey c = tileAt(probe, lv);
            if (where.count(c.packed())) return lv;
        }
        return -1;
    };
    if (cfg_.balance) {
        std::vector<size_t> work(draw_.size());
        for (size_t i = 0; i < work.size(); ++i) work[i] = i;
        std::vector<char> removed(draw_.size(), 0);
        int guard = 0;
        while (!work.empty() && guard++ < 200000) {
            size_t idx = work.back();
            work.pop_back();
            if (idx >= removed.size() || removed[idx]) continue;
            TileKey k = draw_[idx].key;
            if (k.level < 2) continue;
            for (int p = 0; p < 8; ++p) {
                DVec3 probe = p < 4 ? tileEdgeProbe(k, p) : tileCornerProbe(k, p - 4);
                int lv = findCoarser(probe, k.level - 2);
                if (lv < 0) continue;
                TileKey coarse = tileAt(probe, lv);
                size_t ci = where[coarse.packed()];
                if (removed[ci]) continue;
                // split the coarse tile if its children are ready
                bool ready = true;
                for (int c = 0; c < 4; ++c)
                    if (!drawable(coarse.child(c))) {
                        ready = false;
                        want(coarse.child(c), 5000.0 + coarse.level);
                    }
                if (!ready) {
                    stats_.balanceUnmet++;
                    continue;
                }
                removed[ci] = 1;
                where.erase(coarse.packed());
                stats_.balanceSplits++;
                split_.insert(coarse.packed());
                for (int c = 0; c < 4; ++c) {
                    TileKey ck = coarse.child(c);
                    Entry& ce = entry(ck);
                    ce.lastVisit = frame_;
                    ensureBounds(ce);
                    bool hz;
                    if (culled(ce, cam, hz)) continue;
                    DrawTile dt;
                    dt.key = ck;
                    dt.mesh = ce.mesh;
                    dt.gpu = ce.gpu;
                    dt.sse = sse(ce, cam);
                    where[ck.packed()] = draw_.size();
                    draw_.push_back(dt);
                    removed.push_back(0);
                    work.push_back(draw_.size() - 1);
                }
                work.push_back(idx);
                break;
            }
        }
        std::vector<DrawTile> kept;
        kept.reserve(draw_.size());
        for (size_t i = 0; i < draw_.size(); ++i)
            if (!removed[i]) kept.push_back(std::move(draw_[i]));
        draw_.swap(kept);
        where.clear();
        for (size_t i = 0; i < draw_.size(); ++i) where[draw_[i].key.packed()] = i;
    }
    // morph masks: an edge (or corner) whose neighbouring drawn tile is exactly one level coarser
    for (auto& d : draw_) {
        const TileKey& k = d.key;
        if (k.level == 0) continue;
        bool coarse[8] = {};
        for (int p = 0; p < 8; ++p) {
            DVec3 probe = p < 4 ? tileEdgeProbe(k, p) : tileCornerProbe(k, p - 4);
            TileKey c = tileAt(probe, k.level - 1);
            coarse[p] = where.count(c.packed()) != 0;
        }
        uint8_t m = 0;
        if (coarse[0]) m |= kEdgeW;
        if (coarse[1]) m |= kEdgeE;
        if (coarse[2]) m |= kEdgeS;
        if (coarse[3]) m |= kEdgeN;
        // corners: 4 = SW(-s,-t), 5 = SE(+s,-t), 6 = NW(-s,+t), 7 = NE(+s,+t)
        if (coarse[0] || coarse[2] || coarse[4]) m |= kCornerSW;
        if (coarse[1] || coarse[2] || coarse[5]) m |= kCornerSE;
        if (coarse[0] || coarse[3] || coarse[6]) m |= kCornerNW;
        if (coarse[1] || coarse[3] || coarse[7]) m |= kCornerNE;
        d.morphMask = m;
    }
}

std::string TileStreamer::debugTile(const TileKey& k, const ViewCamera& cam) {
    char buf[512];
    auto it = entries_.find(k.packed());
    if (it == entries_.end()) {
        snprintf(buf, sizeof buf, "L%d f%d (%u,%u): no entry", k.level, k.face, k.x, k.y);
        return buf;
    }
    Entry& e = it->second;
    bool hz = false;
    double saveTan = tanHalfFov_;
    tanHalfFov_ = std::tan(cam.fovY * 0.5);
    bool cu = culled(e, cam, hz);
    double err = sse(e, cam);
    tanHalfFov_ = saveTan;
    bool drawn = false;
    for (auto& d : draw_) drawn |= d.key == k;
    snprintf(buf, sizeof buf,
             "L%d f%d (%u,%u): mesh=%d gpu=%d split=%d drawn=%d culled=%d(hz=%d) sse=%.2f br=%.0f maxE=%.0f ang=%.5f lastVisit=%llu/%llu",
             k.level, k.face, k.x, k.y, e.mesh ? 1 : 0, e.gpu ? 1 : 0, int(split_.count(k.packed())), int(drawn), int(cu), int(hz), err,
             e.boundRadius, e.maxElevation, e.angRadius, (unsigned long long)e.lastVisit, (unsigned long long)frame_);
    return buf;
}

void TileStreamer::preloadRoots() {
    for (int f = 0; f < 6; ++f) {
        TileKey k;
        k.face = uint8_t(f);
        fetchNow(k);
        Entry& e = entry(k);
        if (!e.gpu) {
            e.gpu = gpu_.upload(*e.mesh);
            e.gpuBytes = gpu_.bytesFor(*e.mesh);
            stats_.gpuBytes += e.gpuBytes;
            stats_.gpuTiles++;
        }
    }
}

std::shared_ptr<const TileMesh> TileStreamer::fetchNow(const TileKey& k) {
    Entry& e = entry(k);
    if (!e.mesh) {
        bool fromDisk;
        e.mesh = produce(k, fromDisk);
        e.state = State::Cpu;
        e.boundsReady = false;
        ensureBounds(e);
        stats_.cpuBytes += e.mesh->byteSize();
        stats_.cpuTiles++;
        stats_.generated = generated_.load();
        stats_.diskHits = diskHits_.load();
        stats_.diskWrites = diskWrites_.load();
    }
    return e.mesh;
}

std::shared_ptr<const TileMesh> TileStreamer::resident(const TileKey& k) const {
    auto it = entries_.find(k.packed());
    if (it == entries_.end()) return nullptr;
    return it->second.mesh;
}

void TileStreamer::dropAll(bool keepRoots) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        queue_.clear();
    }
    // wait for in-flight work to land, then discard it
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (inFlight_.empty()) {
                completed_.clear();
                completedKeys_.clear();
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    for (auto it = entries_.begin(); it != entries_.end();) {
        Entry& e = it->second;
        if (keepRoots && e.key.level == 0) {
            ++it;
            continue;
        }
        if (e.gpu) gpu_.release(e.gpu);
        it = entries_.erase(it);
    }
    split_.clear();
    draw_.clear();
    stats_.cpuBytes = stats_.gpuBytes = 0;
    stats_.cpuTiles = stats_.gpuTiles = 0;
    for (auto& [pk, e] : entries_) {
        if (e.mesh) {
            stats_.cpuBytes += e.mesh->byteSize();
            stats_.cpuTiles++;
        }
        if (e.gpu) {
            stats_.gpuBytes += e.gpuBytes;
            stats_.gpuTiles++;
        }
    }
}

void TileStreamer::recordLatency(std::vector<double>& ring, size_t& head, uint64_t& count, double ms) {
    ring[head] = ms;
    head = (head + 1) % ring.size();
    count++;
}

LatencySummary TileStreamer::summarize(const std::vector<double>& ring, uint64_t count) {
    LatencySummary s;
    s.count = count;
    size_t n = size_t(std::min<uint64_t>(count, ring.size()));
    if (!n) return s;
    std::vector<double> v(ring.begin(), ring.begin() + n);
    std::sort(v.begin(), v.end());
    double sum = 0;
    for (double x : v) sum += x;
    s.mean = sum / n;
    s.p50 = v[n / 2];
    s.p95 = v[std::min(n - 1, size_t(std::ceil(0.95 * n)) - 1)];
    s.max = v.back();
    return s;
}

void TileStreamer::update(const ViewCamera& cam) {
    ++frame_;
    tanHalfFov_ = std::tan(cam.fovY * 0.5);
    StreamingStats keep = stats_;
    stats_ = StreamingStats{};
    stats_.cpuBytes = keep.cpuBytes;
    stats_.gpuBytes = keep.gpuBytes;
    stats_.cpuTiles = keep.cpuTiles;
    stats_.gpuTiles = keep.gpuTiles;
    stats_.peakCpuBytes = keep.peakCpuBytes;
    stats_.peakGpuBytes = keep.peakGpuBytes;
    stats_.evictedCpu = keep.evictedCpu;
    stats_.evictedGpu = keep.evictedGpu;
    stats_.frame = frame_;

    integrateCompleted();
    draw_.clear();
    wanted_.clear();
    for (int f = 0; f < 6; ++f) {
        TileKey k;
        k.face = uint8_t(f);
        Entry& e = entry(k);
        ensureBounds(e);
        bool hz;
        if (culled(e, cam, hz)) {
            e.lastVisit = frame_;
            if (hz) stats_.culledHorizon++;
            else stats_.culledFrustum++;
            continue;
        }
        visit(k, cam);
    }
    balanceAndMorph(cam);
    issueRequests();
    doUploads();
    evict();

    stats_.drawn = int(draw_.size());
    stats_.wanted = int(wanted_.size());
    stats_.entries = int(entries_.size());
    stats_.maxLevelDrawn = 0;
    stats_.minLevelDrawn = draw_.empty() ? 0 : 99;
    for (auto& d : draw_) {
        stats_.maxLevelDrawn = std::max(stats_.maxLevelDrawn, int(d.key.level));
        stats_.minLevelDrawn = std::min(stats_.minLevelDrawn, int(d.key.level));
    }
    stats_.generated = generated_.load();
    stats_.diskHits = diskHits_.load();
    stats_.diskWrites = diskWrites_.load();
    stats_.diskRejects = diskRejects_.load();
    stats_.diskBytesWritten = diskBytes_.load();
    stats_.genMsMean = stats_.generated ? genMicros_.load() / 1000.0 / double(stats_.generated) : 0;
    stats_.peakCpuBytes = std::max(stats_.peakCpuBytes, stats_.cpuBytes);
    stats_.peakGpuBytes = std::max(stats_.peakGpuBytes, stats_.gpuBytes);
    stats_.latency = summarize(latRing_, latCount_);
    stats_.genLatency = summarize(genRing_, genCount_);
    {
        std::lock_guard<std::mutex> lk(mu_);
        stats_.inFlight = int(inFlight_.size());
        stats_.queued = int(queue_.size());
    }
    stats_.settled = wanted_.empty() && stats_.inFlight == 0 && stats_.queued == 0;
}

}  // namespace eden
