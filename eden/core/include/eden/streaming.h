// Globe tile streaming: implicit six-face quadtree, screen-space-error selection with hysteresis,
// frustum and horizon culling, readiness fallback (a parent stays drawn until all visible children
// are ready), 2:1 balancing with edge/corner morph masks for crack-free stitching, asynchronous
// generation on worker threads, CPU/GPU memory budgets with LRU eviction, a disk cache keyed by
// seed + generator version, bounded uploads per frame and latency statistics.
//
// The streamer has no graphics dependency: uploads go through TileGpuBackend. The viewer plugs in
// an OpenGL backend; the verifier uses HeadlessGpuBackend, so tests run the same selection code.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "eden/tile.h"

namespace eden {

struct ViewCamera {
    DVec3 position{0, 0, 3 * kPlanetRadius};  // PCPF metres
    DVec3 forward{0, 0, -1};                   // unit, PCPF
    DVec3 up{0, 1, 0};                         // unit, PCPF (need not be orthogonal to forward)
    double fovY = 1.0471975511965976;          // radians
    double aspect = 16.0 / 9.0;
    double viewportHeight = 1080;              // pixels
};

class TileGpuBackend {
public:
    virtual ~TileGpuBackend() = default;
    virtual uint64_t upload(const TileMesh& m) = 0;  // returns a non-zero handle
    virtual void release(uint64_t handle) = 0;
    virtual size_t bytesFor(const TileMesh& m) const { return m.byteSize(); }
};

// Counts handles and bytes; used by the headless verifier and by the viewer's --headless mode.
class HeadlessGpuBackend : public TileGpuBackend {
public:
    uint64_t upload(const TileMesh& m) override {
        ++live;
        ++uploads;
        return ++next;
    }
    void release(uint64_t) override { --live; }
    uint64_t next = 0, uploads = 0;
    int64_t live = 0;
};

struct StreamingConfig {
    double pixelError = 1.5;      // target screen-space error (pixels)
    double hysteresis = 0.25;     // split above T*(1+h), merge below T*(1-h)
    int maxLevel = kMaxTileLevel;
    int workers = 0;              // 0 = hardware threads - 1 (at least 1)
    size_t cpuBudgetBytes = size_t(1024) << 20;
    size_t gpuBudgetBytes = size_t(640) << 20;
    int maxUploadsPerFrame = 16;
    size_t maxUploadBytesPerFrame = size_t(16) << 20;
    int maxQueue = 768;           // outstanding generation requests kept per frame
    bool frustumCulling = true;
    bool horizonCulling = true;
    bool balance = true;          // enforce 2:1 level difference between drawn neighbours
    bool diskCache = true;
    std::string diskCacheDir;     // empty = no disk cache
    size_t diskBudgetBytes = size_t(4096) << 20;
    bool structures = true;
    int pinnedLevels = 1;         // tiles at level <= this are never evicted
    int evictAfterFrames = 4;     // tiles not visited for this many frames can be evicted
};

struct DrawTile {
    TileKey key;
    std::shared_ptr<const TileMesh> mesh;
    uint64_t gpu = 0;
    uint8_t morphMask = 0;  // TileEdgeBits whose neighbour is one level coarser
    double sse = 0;
};

struct LatencySummary {
    uint64_t count = 0;
    double p50 = 0, p95 = 0, max = 0, mean = 0;  // milliseconds
};

struct StreamingStats {
    uint64_t frame = 0;
    int drawn = 0, visited = 0, culledFrustum = 0, culledHorizon = 0;
    int wanted = 0, queued = 0, inFlight = 0, pendingUpload = 0;
    int completedThisFrame = 0, uploadsThisFrame = 0;
    size_t uploadBytesThisFrame = 0;
    size_t cpuBytes = 0, gpuBytes = 0, peakCpuBytes = 0, peakGpuBytes = 0;
    int cpuTiles = 0, gpuTiles = 0, entries = 0;
    uint64_t evictedCpu = 0, evictedGpu = 0;
    uint64_t generated = 0, diskHits = 0, diskWrites = 0, diskRejects = 0;
    size_t diskBytesWritten = 0;
    int maxLevelDrawn = 0, minLevelDrawn = 0;
    int fallbackParents = 0;  // nodes drawn in place of children that were not ready
    int balanceSplits = 0, balanceUnmet = 0;
    double genMsMean = 0;
    LatencySummary latency;      // request -> drawable (GPU-ready), ms
    LatencySummary genLatency;   // request -> CPU mesh ready, ms
    bool settled = false;        // nothing wanted for the current view
};

class TileStreamer {
public:
    TileStreamer(const WorldSampler& ws, TileGpuBackend& gpu, const StreamingConfig& cfg, uint64_t contentKey);
    ~TileStreamer();
    TileStreamer(const TileStreamer&) = delete;
    TileStreamer& operator=(const TileStreamer&) = delete;

    // Generate (or load) and upload the six root tiles synchronously. Must be called once.
    void preloadRoots();
    void update(const ViewCamera& cam);
    const std::vector<DrawTile>& drawList() const { return draw_; }
    const StreamingStats& stats() const { return stats_; }
    const StreamingConfig& config() const { return cfg_; }
    void setPixelError(double px) { cfg_.pixelError = px; }
    void setBudgets(size_t cpuBytes, size_t gpuBytes) {
        cfg_.cpuBudgetBytes = cpuBytes;
        cfg_.gpuBudgetBytes = gpuBytes;
    }
    // Drop every resident tile (CPU and GPU) except the roots; used for cold-cache runs.
    void dropAll(bool keepRoots = true);
    // Resident CPU mesh for a key (nullptr if not resident).
    std::shared_ptr<const TileMesh> resident(const TileKey& k) const;
    // Synchronously make a tile resident (used by tests and by the probe tool).
    std::shared_ptr<const TileMesh> fetchNow(const TileKey& k);
    std::string tilePath(const TileKey& k) const;
    // Diagnostics: entry state, bounds and cull decision for a key under a camera.
    std::string debugTile(const TileKey& k, const ViewCamera& cam);
    uint64_t contentKey() const { return contentKey_; }
    double occluderRadius() const { return occluderRadius_; }

private:
    enum class State : uint8_t { None, Queued, InFlight, Cpu };
    struct Entry {
        TileKey key;
        std::shared_ptr<TileMesh> mesh;
        uint64_t gpu = 0;
        size_t gpuBytes = 0;
        State state = State::None;
        uint64_t lastVisit = 0;
        double requestedAt = -1;  // seconds (steady clock) of the first outstanding request
        double priority = 0;
        bool boundsReady = false;
        DVec3 boundCenter;
        double boundRadius = 0, maxElevation = 9000, angRadius = 0;
        DVec3 centerDir;
    };
    struct Job {
        double priority;
        TileKey key;
    };

    Entry& entry(const TileKey& k);
    void ensureBounds(Entry& e);
    bool culled(Entry& e, const ViewCamera& cam, bool& horizon) const;
    double sse(const Entry& e, const ViewCamera& cam) const;
    void visit(const TileKey& k, const ViewCamera& cam);
    bool drawable(const TileKey& k) const;
    void want(const TileKey& k, double priority);
    void integrateCompleted();
    void issueRequests();
    void doUploads();
    void evict();
    void balanceAndMorph(const ViewCamera& cam);
    std::shared_ptr<TileMesh> produce(const TileKey& k, bool& fromDisk);
    void workerLoop();
    double now() const;
    void recordLatency(std::vector<double>& ring, size_t& head, uint64_t& count, double ms);
    static LatencySummary summarize(const std::vector<double>& ring, uint64_t count);

    const WorldSampler& ws_;
    TileGpuBackend& gpu_;
    StreamingConfig cfg_;
    uint64_t contentKey_;
    double occluderRadius_;
    double tanHalfFov_ = 0.577;

    std::unordered_map<uint64_t, Entry> entries_;
    std::unordered_set<uint64_t> split_;  // nodes split last frame (hysteresis)
    std::vector<DrawTile> draw_;
    std::vector<TileKey> drawKeys_;
    std::unordered_map<uint64_t, double> wanted_;  // key -> priority (this frame)
    std::vector<uint64_t> requestedPrev_;          // keys wanted last frame
    StreamingStats stats_;
    uint64_t frame_ = 0;

    // worker side
    std::vector<std::thread> workers_;
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::vector<Job> queue_;  // sorted ascending by priority (pop from back)
    std::unordered_set<uint64_t> inFlight_;
    std::unordered_set<uint64_t> completedKeys_;  // produced by workers, not yet integrated
    std::vector<std::shared_ptr<TileMesh>> completed_;
    std::vector<uint64_t> completedFromDisk_;
    bool stop_ = false;
    std::atomic<uint64_t> generated_{0}, diskHits_{0}, diskWrites_{0}, diskRejects_{0};
    std::atomic<size_t> diskBytes_{0};
    std::atomic<uint64_t> genMicros_{0};

    std::vector<double> latRing_, genRing_;
    size_t latHead_ = 0, genHead_ = 0;
    uint64_t latCount_ = 0, genCount_ = 0;
    std::chrono::steady_clock::time_point t0_;
};

// Analytic bounds of a tile before its mesh exists (elevation range [minE, maxE]).
void tileAnalyticBounds(const TileKey& k, double minE, double maxE, DVec3& center, double& radius, double& angRadius);

}  // namespace eden
