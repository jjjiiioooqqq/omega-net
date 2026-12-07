// EDEN Planetary Workbench: window, main loop, atlas UI, map/globe projections, inspection,
// automation (scripted captures, UI manifest) and performance traces.
#pragma once
#include <atomic>
#include <chrono>
#include <deque>
#include <thread>
#include <memory>
#include <string>
#include <vector>

#include "camera_controller.h"
#include "eden/streaming.h"
#include "eden/world.h"
#include "places.h"
#include "renderer.h"
#include "settings.h"

struct SDL_Window;
union SDL_Event;
struct ImFont;

namespace eden {

struct AppOptions {
    std::string exeDir = ".";
    std::string contentDir, cacheDir, settingsPath, captureDir;
    int width = 0, height = 0;  // 0 = from settings / default
    int fullscreen = -1;        // -1 = from settings
    float renderScale = 0;      // 0 = from settings
    int vsync = -1;             // -1 = from settings
    bool noDiskCache = false;
    bool coldCache = false;     // delete the disk tile cache before starting
    bool resetSettings = false;
    bool noSaveSettings = false;
    // performance trace (multi-location tour), then exit
    std::string tracePath;
    int traceStops = 8;
    uint64_t traceSeed = 0;  // 0 = random per run (recorded in the trace)
    double traceSecondsPerStop = 22.0;
    // capture after the view settles
    std::string screenshotPath;
    bool hasView = false;
    double view[5] = {0, 0, 0, 0, -90};  // lat, lon, distance, heading, pitch
    bool exitAfterShot = false;
    // automation
    std::string scriptPath;
    std::string uiManifestPath;
    int maxFrames = 0;
    double maxSeconds = 0;
    std::string logPath;
};

class App {
public:
    explicit App(const AppOptions& o);
    ~App();
    int run();

    // ---- shared with the hazard / structure modules
    World& world() { return world_; }
    Renderer& renderer() { return renderer_; }
    CameraController& camera() { return *cam_; }
    TileStreamer& streamer() { return *streamer_; }
    double simClock() const { return clock_; }
    bool selection(DVec3& dir) const {
        if (!hasSelection_) return false;
        dir = selDir_;
        return true;
    }
    void setSelection(const DVec3& dir);
    void flyToDir(const DVec3& dir, double distance, double seconds = 2.5);
    void logLine(const std::string& s);
    void uiMark(const char* name);  // record the last ImGui item's rectangle in the UI manifest
    void uiState(const std::string& key, const std::string& value);
    ImFont* monoFont() const { return fontMono_; }
    const AppOptions& options() const { return opt_; }

private:
    // lifecycle
    bool initWindow(std::string* err);
    bool initWorld(std::string* err);
    void shutdown();
    void loadSettings();
    void saveSettings();
    void applyStreamingSettings();
    // frame
    void handleEvent(const SDL_Event& e);
    void updateFrame(double dt);
    void renderGlobe();
    void renderMap();
    void drawUi();
    void drawMenuBar();
    void drawAtlasPanel();
    void drawInspector();
    void drawStatusBar();
    void drawStatsWindow();
    void drawControlsWindow();
    void drawAboutWindow();
    void drawLabels();
    void drawScaleBar(float x, float y);
    void drawLoadingFrame(const char* text);
    // interaction helpers
    bool pickAt(int x, int y, DVec3& dirOut, DVec3* pcpfOut = nullptr);
    void updateHover();
    void selectAtCursor();
    void goHome();
    void setProjection(int p);
    bool parseCoordinates(const std::string& s, double& lat, double& lon, double* alt) const;
    DVec3 sunDirection() const;
    void takeScreenshot(const std::string& path);
    std::string defaultShotPath(const char* tag) const;
    // map projection
    void ensureMapTexture();
    void updateMapDetail(double dt);
    void captureWindow(const std::string& path);
    void mapToScreen(double lat, double lon, float& x, float& y) const;
    void screenToMap(float x, float y, double& lat, double& lon) const;
    // automation
    void writeUiManifest();
    void stepScript(double dt);
    void stepTrace(double dt);
    void startTrace();
    void finishTrace();
    bool streamingSettled() const;

    AppOptions opt_;
    Settings settings_;
    SDL_Window* window_ = nullptr;
    void* glContext_ = nullptr;
    int winW_ = 1600, winH_ = 900, drawW_ = 1600, drawH_ = 900;
    float renderScale_ = 1.0f;
    int vsync_ = 1;
    bool fullscreen_ = false;
    ImFont* fontUi_ = nullptr;
    ImFont* fontMono_ = nullptr;
    ImFont* fontLarge_ = nullptr;

    World world_;
    Renderer renderer_;
    std::unique_ptr<TileStreamer> streamer_;
    std::unique_ptr<CameraController> cam_;
    PlaceIndex places_;
    StreamingConfig streamCfg_;

    // state
    bool running_ = true;
    int projection_ = 0;  // 0 globe, 1 map
    int overlay_ = 0;
    int sunMode_ = 0;     // 0 daylight follows the view, 1 fixed UTC time
    double utcHours_ = 4.0;
    float exposure_ = 0.32f;
    bool showLabels_ = true, showStats_ = false, showControls_ = false, showAbout_ = false;
    bool showAtlas_ = true, showInspector_ = true, showGrid_ = false, wireframe_ = false;
    bool uiHidden_ = false;
    double clock_ = 0;
    uint64_t frame_ = 0;
    double fps_ = 0, cpuMs_ = 0, frameMs_ = 0;
    double lastSettingsSave_ = 0;

    // selection / hover
    bool hasSelection_ = false;
    DVec3 selDir_{1, 0, 0};
    bool hasHover_ = false;
    DVec3 hoverDir_{1, 0, 0};
    double hoverTimer_ = 0;
    int mouseX_ = 0, mouseY_ = 0;
    bool dragging_ = false, rdragging_ = false, dragMoved_ = false;
    int dragStartX_ = 0, dragStartY_ = 0;
    DVec3 lastPickPcpf_;
    bool lastPickValid_ = false;

    // atlas panel inputs
    char searchBuf_[128] = {0};
    char coordBuf_[128] = {0};
    std::string coordError_;
    std::vector<const Place*> searchHits_;
    bool focusSearch_ = false;

    // map projection
    unsigned mapTex_ = 0;
    double mapCenterLat_ = 0, mapCenterLon_ = 0, mapZoom_ = 1.0;  // zoom 1 = whole planet fits width
public:
    struct MapJob {
        std::thread th;
        std::atomic<bool> done{false};
        std::atomic<bool> cancel{false};
        std::vector<unsigned char> px;
        int w = 0, h = 0;
        double lat0 = 0, lat1 = 0, lon0 = 0, lon1 = 0;  // north, south, west, east (lon1 may exceed 180)
        double seconds = 0;
        double minWavelength = 60000.0;
        std::atomic<int> rowsDone{0};
    };
    void startMapJob(std::unique_ptr<MapJob>& slot, int w, int h, double lat0, double lat1, double lon0, double lon1, double minWavelength);

private:
    std::unique_ptr<MapJob> mapBase_, mapDetail_, mapDetailPending_;
    unsigned mapDetailTex_ = 0;
    double mapDetailBounds_[4] = {0, 0, 0, 0};
    bool mapDetailValid_ = false;
    double mapIdleTimer_ = 0;
    double mapViewSig_[3] = {0, 0, 0};
    std::vector<float> placeHeights_;

    // automation and UI manifest
    struct UiRect {
        std::string name;
        float x0, y0, x1, y1;
    };
    std::vector<UiRect> uiRects_, uiRectsPrev_;
    std::vector<std::pair<std::string, std::string>> uiStateKv_;
    double manifestTimer_ = 0;
    std::vector<std::string> script_;
    size_t scriptPc_ = 0;
    double scriptWait_ = 0;
    int scriptSettleFrames_ = 0;
    double scriptSettleTimeout_ = 0;
    bool scriptBlockingSettle_ = false;
    bool shotPending_ = false;
    double shotTimeout_ = 0;
    int settledFrames_ = 0;
    // frame recording (uncut frame dumps for captures)
    std::string recordDir_;
    int recordEvery_ = 1, recordIndex_ = 0;
    // scripted camera path (descent) driven by the script
    bool descentActive_ = false;
    double descentT_ = 0, descentSeconds_ = 30;
    DescentPath descent_;

    // performance trace
    struct TraceFrame {
        float t, frameMs, cpuMs, gpuMs, alt;
        uint32_t drawn, queued, inFlight, uploads;
        uint64_t cpuBytes, gpuBytes, rss;
        int stop;
    };
    bool traceActive_ = false;
    double traceT_ = 0;
    uint64_t traceSeed_ = 0;
    TourPath tour_;
    std::vector<std::string> tourNames_;
    std::vector<TraceFrame> traceFrames_;
    std::chrono::steady_clock::time_point traceStart_;

    std::deque<std::string> log_;
    FILE* logFile_ = nullptr;
    std::chrono::steady_clock::time_point startTime_;

    // camera override (scripted descent, trace tour) and UI-driven descents
    bool overridePose_ = false;
    CameraPose overrideValue_;
    double fovY_ = 0.9599310885968813;  // 55 degrees vertical
    float dpiScale_ = 1.0f;
    int exitCode_ = 0;
    CameraPose currentPose() const;
    OrbitState orbitFromPose(const CameraPose& p) const;
    void startDescentTo(double lat, double lon, double seconds, double endPitchDeg = -8.0);
    void finishDescent();
    void drawGlobeOverlays();
    void buildGraticule(double stepDeg, double lat0, double lat1, double lon0, double lon1);
    void refreshSelectionSample();
    // hover / selection samples
    SurfaceSample hoverSample_, selSample_;
    bool hoverSampleValid_ = false, selSampleValid_ = false;
    double hoverSampleAge_ = 1e9;
    int hoverSampleX_ = -1, hoverSampleY_ = -1;
    // graticule cache
    std::vector<LineVertex> gridVerts_;
    double gridKey_[5] = {0, 0, 0, 0, 0};
    std::string toast_;
    double toastTimer_ = 0;
    void toast(const std::string& s, double seconds = 4.0);
    double hudAltitude() const;
};

}  // namespace eden
