// EDEN Planetary Workbench: lifecycle, main loop, input, globe rendering and labels.
#include "app.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>

#include "app_util.h"
#include "eden/content.h"
#include "eden/layout.h"
#include "eden/settlements_api.h"
#include "eden/sysinfo.h"
#include "gl.h"
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"
#include "stb_image_write.h"

namespace fs = std::filesystem;

namespace eden {

namespace {
double secondsSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}
}  // namespace

App::App(const AppOptions& o) : opt_(o) {
    startTime_ = std::chrono::steady_clock::now();
    if (!opt_.logPath.empty()) logFile_ = std::fopen(opt_.logPath.c_str(), "w");
}

App::~App() {
    if (logFile_) std::fclose(logFile_);
}

void App::logLine(const std::string& s) {
    std::string line = strf("[%8.3f] ", secondsSince(startTime_)) + s;
    std::fprintf(stdout, "%s\n", line.c_str());
    std::fflush(stdout);
    if (logFile_) {
        std::fprintf(logFile_, "%s\n", line.c_str());
        std::fflush(logFile_);
    }
    log_.push_back(line);
    while (log_.size() > 300) log_.pop_front();
}

void App::toast(const std::string& s, double seconds) {
    toast_ = s;
    toastTimer_ = seconds;
    logLine(s);
}

// ------------------------------------------------------------------ settings
void App::loadSettings() {
    if (opt_.resetSettings) {
        std::error_code ec;
        fs::remove(opt_.settingsPath, ec);  // start from defaults; the path is kept for saving
    }
    settings_.load(opt_.settingsPath);
    winW_ = opt_.width > 0 ? opt_.width : int(settings_.num("window.w", 1600));
    winH_ = opt_.height > 0 ? opt_.height : int(settings_.num("window.h", 900));
    fullscreen_ = opt_.fullscreen >= 0 ? opt_.fullscreen != 0 : settings_.flag("window.fullscreen", false);
    renderScale_ = opt_.renderScale > 0 ? opt_.renderScale : float(settings_.num("render.scale", 1.0));
    renderScale_ = std::clamp(renderScale_, 0.25f, 2.0f);
    vsync_ = opt_.vsync >= 0 ? opt_.vsync : int(settings_.num("render.vsync", 1));
    exposure_ = float(settings_.num("render.exposure", 0.32));
    overlay_ = int(settings_.num("ui.overlay", 0));
    showLabels_ = settings_.flag("ui.labels", true);
    showGrid_ = settings_.flag("ui.grid", false);
    showAtlas_ = settings_.flag("ui.atlas", true);
    showInspector_ = settings_.flag("ui.inspector", true);
    showStats_ = settings_.flag("ui.stats", false);
    sunMode_ = int(settings_.num("sun.mode", 0));
    utcHours_ = settings_.num("sun.utc", 4.0);
    projection_ = int(settings_.num("view.projection", 0));
}

void App::saveSettings() {
    if (opt_.noSaveSettings || !cam_) return;
    if (!fullscreen_) {
        settings_.set("window.w", double(winW_));
        settings_.set("window.h", double(winH_));
    }
    settings_.set("window.fullscreen", fullscreen_ ? 1.0 : 0.0);
    settings_.set("render.scale", double(renderScale_));
    settings_.set("render.vsync", double(vsync_));
    settings_.set("render.exposure", double(exposure_));
    settings_.set("render.pixelError", streamCfg_.pixelError);
    settings_.set("ui.overlay", double(overlay_));
    settings_.set("ui.labels", showLabels_ ? 1.0 : 0.0);
    settings_.set("ui.grid", showGrid_ ? 1.0 : 0.0);
    settings_.set("ui.atlas", showAtlas_ ? 1.0 : 0.0);
    settings_.set("ui.inspector", showInspector_ ? 1.0 : 0.0);
    settings_.set("ui.stats", showStats_ ? 1.0 : 0.0);
    settings_.set("sun.mode", double(sunMode_));
    settings_.set("sun.utc", utcHours_);
    settings_.set("view.projection", double(projection_));
    OrbitState s = cam_->mode() == CameraController::Mode::Fly ? orbitFromPose(cam_->pose()) : cam_->state();
    GeoCoord g = pcpfToGeo(s.target * kPlanetRadius);
    settings_.set("view.lat", g.latDeg);
    settings_.set("view.lon", g.lonDeg);
    settings_.set("view.distance", s.distance);
    settings_.set("view.heading", s.heading);
    settings_.set("view.pitch", s.pitch);
    if (hasSelection_) {
        GeoCoord sg = pcpfToGeo(selDir_ * kPlanetRadius);
        settings_.set("select.lat", sg.latDeg);
        settings_.set("select.lon", sg.lonDeg);
        settings_.set("select.valid", 1.0);
    } else {
        settings_.set("select.valid", 0.0);
    }
    if (!settings_.save()) logLine("settings: could not write " + settings_.path());
    lastSettingsSave_ = clock_;
}

void App::applyStreamingSettings() {
    streamCfg_.pixelError = std::clamp(settings_.num("render.pixelError", 1.5), 0.75, 8.0);
    streamCfg_.cpuBudgetBytes = size_t(std::clamp(settings_.num("budget.cpuMiB", 1024), 256.0, 8192.0)) << 20;
    streamCfg_.gpuBudgetBytes = size_t(std::clamp(settings_.num("budget.gpuMiB", 640), 192.0, 8192.0)) << 20;
    if (streamer_) {
        streamer_->setPixelError(streamCfg_.pixelError);
        streamer_->setBudgets(streamCfg_.cpuBudgetBytes, streamCfg_.gpuBudgetBytes);
    }
}

// ------------------------------------------------------------------ lifecycle
bool App::initWindow(std::string* err) {
#ifdef _WIN32
    SDL_SetHint("SDL_WINDOWS_DPI_AWARENESS", "permonitorv2");
#endif
    SDL_SetHint(SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR, "0");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_EVENTS) != 0) {
        *err = std::string("SDL_Init: ") + SDL_GetError();
        return false;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE;
    if (fullscreen_) flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    window_ = SDL_CreateWindow("EDEN Planetary Workbench - Anteva Studios", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               winW_, winH_, flags);
    if (!window_) {
        *err = std::string("SDL_CreateWindow: ") + SDL_GetError();
        return false;
    }
    glContext_ = SDL_GL_CreateContext(window_);
    if (!glContext_) {
        *err = std::string("OpenGL 3.3 core context: ") + SDL_GetError();
        return false;
    }
    SDL_GL_MakeCurrent(window_, glContext_);
    SDL_GL_SetSwapInterval(vsync_ ? 1 : 0);
    const char* missing = nullptr;
    if (!gl::load(&missing)) {
        *err = std::string("OpenGL entry point missing: ") + (missing ? missing : "?");
        return false;
    }
    SDL_GetWindowSize(window_, &winW_, &winH_);
    SDL_GL_GetDrawableSize(window_, &drawW_, &drawH_);
    if (!renderer_.init(drawW_, drawH_, err)) return false;
    renderer_.resize(drawW_, drawH_, renderScale_);
    float ddpi = 96, hdpi = 96, vdpi = 96;
    if (SDL_GetDisplayDPI(0, &ddpi, &hdpi, &vdpi) == 0 && hdpi > 0) dpiScale_ = std::clamp(hdpi / 96.0f, 1.0f, 3.0f);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // window layout is ours, not imgui.ini next to the user's files
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 6;
    st.FrameRounding = 4;
    st.GrabRounding = 4;
    st.WindowBorderSize = 1;
    st.Colors[ImGuiCol_WindowBg] = ImVec4(0.055f, 0.07f, 0.095f, 0.92f);
    st.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.10f, 0.20f, 0.26f, 1.0f);
    st.Colors[ImGuiCol_Header] = ImVec4(0.12f, 0.30f, 0.36f, 0.75f);
    st.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.16f, 0.42f, 0.48f, 0.85f);
    st.Colors[ImGuiCol_Button] = ImVec4(0.12f, 0.30f, 0.36f, 0.85f);
    st.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.18f, 0.45f, 0.52f, 1.0f);
    st.Colors[ImGuiCol_FrameBg] = ImVec4(0.10f, 0.14f, 0.18f, 1.0f);
    st.ScaleAllSizes(dpiScale_);
    std::string fontDir = opt_.contentDir + "/fonts/";
    float px = 16.0f * dpiScale_;
    if (fs::exists(fontDir + "DejaVuSans.ttf")) {
        fontUi_ = io.Fonts->AddFontFromFileTTF((fontDir + "DejaVuSans.ttf").c_str(), px);
        static const ImWchar ranges[] = {0x0020, 0x00FF, 0x2010, 0x2027, 0x2190, 0x21FF, 0x2212, 0x2212, 0};
        ImFontConfig cfg;
        cfg.MergeMode = true;
        io.Fonts->AddFontFromFileTTF((fontDir + "DejaVuSans.ttf").c_str(), px, &cfg, ranges);
        fontLarge_ = io.Fonts->AddFontFromFileTTF((fontDir + "DejaVuSans.ttf").c_str(), px * 1.9f);
    }
    if (fs::exists(fontDir + "JetBrainsMono-Regular.ttf"))
        fontMono_ = io.Fonts->AddFontFromFileTTF((fontDir + "JetBrainsMono-Regular.ttf").c_str(), px * 0.92f);
    if (!fontUi_) {
        ImFontConfig cfg;
        cfg.SizePixels = 13.0f * dpiScale_;
        fontUi_ = io.Fonts->AddFontDefault(&cfg);
    }
    if (!fontLarge_) fontLarge_ = fontUi_;
    if (!fontMono_) fontMono_ = fontUi_;
    io.FontDefault = fontUi_;
    ImGui_ImplSDL2_InitForOpenGL(window_, glContext_);
    ImGui_ImplOpenGL3_Init("#version 330 core");
    logLine(strf("window %dx%d (drawable %dx%d), render scale %.2f, vsync %d", winW_, winH_, drawW_, drawH_, renderScale_, vsync_));
    logLine("GL: " + renderer_.glRenderer + " | " + renderer_.glVendor + " | " + renderer_.glVersion +
            (renderer_.reversedZ() ? " | reversed-Z" : " | log depth"));
    return true;
}

void App::drawLoadingFrame(const char* text) {
    SDL_PumpEvents();
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImVec2 ds = ImGui::GetIO().DisplaySize;
    dl->AddRectFilled(ImVec2(0, 0), ds, IM_COL32(5, 8, 12, 255));
    const char* title = "EDEN Planetary Workbench";
    ImVec2 ts = fontLarge_->CalcTextSizeA(fontLarge_->FontSize, 1e9f, 0, title);
    dl->AddText(fontLarge_, fontLarge_->FontSize, ImVec2((ds.x - ts.x) * 0.5f, ds.y * 0.42f), IM_COL32(150, 220, 230, 255), title);
    ImVec2 ss = ImGui::CalcTextSize(text);
    dl->AddText(ImVec2((ds.x - ss.x) * 0.5f, ds.y * 0.42f + ts.y + 14), IM_COL32(170, 180, 190, 255), text);
    const char* by = "Anteva Studios";
    ImVec2 bs = ImGui::CalcTextSize(by);
    dl->AddText(ImVec2((ds.x - bs.x) * 0.5f, ds.y - bs.y - 24), IM_COL32(90, 110, 120, 255), by);
    ImGui::Render();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, drawW_, drawH_);
    glClearColor(0.02f, 0.03f, 0.05f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    SDL_GL_SwapWindow(window_);
}

bool App::initWorld(std::string* err) {
    auto t0 = std::chrono::steady_clock::now();
    if (!world_.load(opt_.contentDir, true, err)) return false;
    logLine(strf("world ready in %.2f s: atlas %s, land %.1f %%, %zu catalogued rivers%s", secondsSince(t0),
                 hex64(world_.atlas.contentKey()).c_str(), world_.atlas.landFraction * 100.0, world_.atlas.majorRivers.size(),
                 world_.atlasWasBaked ? " (baked at startup)" : ""));
    applyStreamingSettings();
    streamCfg_.diskCache = !opt_.noDiskCache;
    if (streamCfg_.diskCache) {
        streamCfg_.diskCacheDir = tileCacheDir(opt_.cacheDir, world_.atlas.params.seed);
        std::error_code ec;
        if (opt_.coldCache) {
            fs::remove_all(streamCfg_.diskCacheDir, ec);
            logLine("cold cache: removed " + streamCfg_.diskCacheDir);
        }
        fs::create_directories(streamCfg_.diskCacheDir, ec);
        if (ec) {
            logLine("tile cache disabled (cannot create " + streamCfg_.diskCacheDir + ": " + ec.message() + ")");
            streamCfg_.diskCache = false;
            streamCfg_.diskCacheDir.clear();
        }
    }
    streamer_ = std::make_unique<TileStreamer>(*world_.sampler, renderer_.tileBackend(), streamCfg_, world_.tileContentKey());
    streamer_->preloadRoots();
    cam_ = std::make_unique<CameraController>(*world_.sampler);
    places_.build(world_);
    placeHeights_.resize(places_.all().size());
    for (size_t i = 0; i < places_.all().size(); ++i) {
        const Place& p = places_.all()[i];
        SurfaceSample s = world_.sampler->sampleGeo(p.lat, p.lon, SampleDetail::Regional);
        placeHeights_[i] = float(s.waterDepth > 0 && std::isfinite(s.waterSurface) ? s.waterSurface : std::max(s.elevation, 0.0));
    }
    logLine(strf("%zu named places indexed; tile cache %s", places_.all().size(),
                 streamCfg_.diskCache ? streamCfg_.diskCacheDir.c_str() : "off"));
    return true;
}

void App::shutdown() {
    if (mapBase_ && mapBase_->th.joinable()) { mapBase_->cancel = true; mapBase_->th.join(); }
    if (mapDetail_ && mapDetail_->th.joinable()) { mapDetail_->cancel = true; mapDetail_->th.join(); }
    if (mapDetailPending_ && mapDetailPending_->th.joinable()) { mapDetailPending_->cancel = true; mapDetailPending_->th.join(); }
    streamer_.reset();
    if (ImGui::GetCurrentContext()) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
    }
    renderer_.shutdown();
    if (glContext_) SDL_GL_DeleteContext(glContext_);
    if (window_) SDL_DestroyWindow(window_);
    glContext_ = nullptr;
    window_ = nullptr;
    SDL_Quit();
}

int App::run() {
    loadSettings();
    std::string err;
    if (!initWindow(&err)) {
        logLine("startup failed: " + err);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "EDEN Planetary Workbench", err.c_str(), window_);
        shutdown();
        return 2;
    }
    drawLoadingFrame("Loading the Eden atlas...");
    if (!initWorld(&err)) {
        logLine("world load failed: " + err);
        std::string msg = "The Eden atlas could not be loaded:\n" + err + "\n\nContent folder: " + opt_.contentDir;
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "EDEN Planetary Workbench", msg.c_str(), window_);
        shutdown();
        return 3;
    }
    // initial view: command line, then the last saved view, then home
    if (opt_.hasView) {
        cam_->lookAt(opt_.view[0], opt_.view[1], opt_.view[2], opt_.view[3], opt_.view[4]);
    } else if (settings_.loaded() && settings_.num("view.distance", 0) > 0) {
        cam_->lookAt(settings_.num("view.lat", 0), settings_.num("view.lon", 0), settings_.num("view.distance", 1.5e7),
                     settings_.num("view.heading", 0), settings_.num("view.pitch", -90));
        if (settings_.flag("select.valid", false))
            setSelection(unitFromLatLon(settings_.num("select.lat", 0), settings_.num("select.lon", 0)));
    } else {
        cam_->setState(CameraController::homeState());
    }
    if (projection_ == 1) setProjection(1);
    if (!opt_.scriptPath.empty()) {
        FILE* f = std::fopen(opt_.scriptPath.c_str(), "r");
        if (!f) {
            logLine("script: cannot open " + opt_.scriptPath);
            exitCode_ = 4;
            running_ = false;
        } else {
            char line[1024];
            while (std::fgets(line, sizeof line, f)) {
                std::string l = line;
                while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
                script_.push_back(l);
            }
            std::fclose(f);
            logLine(strf("script: %zu lines from %s", script_.size(), opt_.scriptPath.c_str()));
        }
    }
    if (!opt_.tracePath.empty()) startTrace();
    if (!opt_.screenshotPath.empty()) {
        shotPending_ = true;
        shotTimeout_ = 90.0;
    }

    auto last = std::chrono::steady_clock::now();
    double smooth = 16.7;
    while (running_) {
        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - last).count();
        last = now;
        frameMs_ = dt * 1000.0;
        smooth = smooth * 0.9 + frameMs_ * 0.1;
        fps_ = smooth > 0 ? 1000.0 / smooth : 0;
        dt = std::min(dt, 0.25);

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL2_ProcessEvent(&e);
            handleEvent(e);
        }
        auto c0 = std::chrono::steady_clock::now();
        updateFrame(dt);
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        if (projection_ == 0) renderGlobe();
        else renderMap();
        drawUi();
        ImGui::Render();
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, drawW_, drawH_);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        cpuMs_ = secondsSince(c0) * 1000.0;

        // captures read the finished back buffer (scene + UI) before the swap
        if (shotPending_) {
            shotTimeout_ -= dt;
            if (streamingSettled() || shotTimeout_ <= 0) {
                if (++settledFrames_ >= 3 || shotTimeout_ <= 0) {
                    captureWindow(opt_.screenshotPath);
                    logLine(strf("screenshot %s (%s)", opt_.screenshotPath.c_str(),
                                 !script_.empty() ? "script" : shotTimeout_ <= 0 ? "timeout" : "settled"));
                    shotPending_ = false;
                    settledFrames_ = 0;
                    if (opt_.exitAfterShot) running_ = false;
                }
            } else {
                settledFrames_ = 0;
            }
        }
        if (!recordDir_.empty() && (frame_ % uint64_t(std::max(1, recordEvery_))) == 0)
            captureWindow(strf("%s/frame_%06d.png", recordDir_.c_str(), recordIndex_++));
        SDL_GL_SwapWindow(window_);
        ++frame_;
        clock_ += dt;
        if (toastTimer_ > 0) toastTimer_ -= dt;
        if (opt_.maxFrames > 0 && int(frame_) >= opt_.maxFrames) running_ = false;
        if (opt_.maxSeconds > 0 && secondsSince(startTime_) >= opt_.maxSeconds) running_ = false;
        if (clock_ - lastSettingsSave_ > 30.0) saveSettings();
    }
    if (traceActive_) finishTrace();
    saveSettings();
    logLine(strf("exit after %llu frames, %.1f s, peak RSS %s", (unsigned long long)frame_, secondsSince(startTime_),
                 fmtBytes(double(processPeakRssBytes())).c_str()));
    shutdown();
    return exitCode_;
}

// ------------------------------------------------------------------ input
void App::handleEvent(const SDL_Event& e) {
    ImGuiIO& io = ImGui::GetIO();
    const double sx = winW_ > 0 ? double(drawW_) / winW_ : 1.0;
    switch (e.type) {
        case SDL_QUIT: running_ = false; break;
        case SDL_WINDOWEVENT:
            if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_RESIZED) {
                SDL_GetWindowSize(window_, &winW_, &winH_);
                SDL_GL_GetDrawableSize(window_, &drawW_, &drawH_);
                renderer_.resize(drawW_, drawH_, renderScale_);
            }
            break;
        case SDL_MOUSEBUTTONDOWN:
            if (io.WantCaptureMouse || traceActive_) break;
            mouseX_ = int(e.button.x * sx);
            mouseY_ = int(e.button.y * sx);
            if (e.button.button == SDL_BUTTON_LEFT) {
                if (e.button.clicks >= 2) {
                    // double click: fly in toward the clicked point
                    DVec3 dir;
                    if (pickAt(mouseX_, mouseY_, dir)) {
                        setSelection(dir);
                        if (projection_ == 0) {
                            const OrbitState& s = cam_->state();
                            flyToDir(dir, std::max(s.distance * 0.35, 30.0), 1.6);
                        } else {
                            GeoCoord g = pcpfToGeo(dir * kPlanetRadius);
                            mapCenterLat_ = g.latDeg;
                            mapCenterLon_ = g.lonDeg;
                            mapZoom_ = std::min(mapZoom_ * 2.5, 4096.0);
                        }
                    }
                    break;
                }
                dragging_ = true;
                dragMoved_ = false;
                dragStartX_ = mouseX_;
                dragStartY_ = mouseY_;
            } else if (e.button.button == SDL_BUTTON_RIGHT) {
                rdragging_ = true;
                dragMoved_ = false;
                dragStartX_ = mouseX_;
                dragStartY_ = mouseY_;
            } else if (e.button.button == SDL_BUTTON_MIDDLE) {
                selectAtCursor();
            }
            break;
        case SDL_MOUSEBUTTONUP:
            mouseX_ = int(e.button.x * sx);
            mouseY_ = int(e.button.y * sx);
            if (e.button.button == SDL_BUTTON_LEFT) {
                if (dragging_ && !dragMoved_ && !io.WantCaptureMouse) selectAtCursor();
                dragging_ = false;
            } else if (e.button.button == SDL_BUTTON_RIGHT) {
                rdragging_ = false;
            }
            break;
        case SDL_MOUSEMOTION: {
            mouseX_ = int(e.motion.x * sx);
            mouseY_ = int(e.motion.y * sx);
            double dx = e.motion.xrel * sx, dy = e.motion.yrel * sx;
            if ((dragging_ || rdragging_) && (std::abs(mouseX_ - dragStartX_) + std::abs(mouseY_ - dragStartY_)) > 3) dragMoved_ = true;
            if (traceActive_ || descentActive_) break;
            if (dragging_ && dragMoved_) {
                if (projection_ == 0) {
                    if (cam_->mode() == CameraController::Mode::Fly) cam_->look(dx, dy);
                    else cam_->drag(dx, dy, drawH_, fovY_);
                } else {
                    double degPerPx = 360.0 / (std::max(drawW_, 1) * mapZoom_);
                    mapCenterLon_ = wrapLongitude(mapCenterLon_ - dx * degPerPx);
                    mapCenterLat_ = std::clamp(mapCenterLat_ + dy * degPerPx, -85.0, 85.0);
                }
            } else if (rdragging_ && dragMoved_ && projection_ == 0) {
                cam_->look(dx, dy);
            }
            break;
        }
        case SDL_MOUSEWHEEL: {
            if (io.WantCaptureMouse || traceActive_) break;
            double steps = e.wheel.preciseY != 0 ? e.wheel.preciseY : e.wheel.y;
            if (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) steps = -steps;
            if (projection_ == 0) {
                if (descentActive_) break;
                DVec3 dir, pcpf;
                bool hit = pickAt(mouseX_, mouseY_, dir, &pcpf);
                cam_->zoom(steps, hit, hit ? pcpf : DVec3{});
            } else {
                double lat, lon;
                screenToMap(float(mouseX_), float(mouseY_), lat, lon);
                double nz = std::clamp(mapZoom_ * std::pow(1.25, steps), 0.6, 4096.0);
                // keep the point under the cursor fixed
                double degPerPxOld = 360.0 / (std::max(drawW_, 1) * mapZoom_), degPerPxNew = 360.0 / (std::max(drawW_, 1) * nz);
                double cx = drawW_ * 0.5, cy = drawH_ * 0.5;
                mapCenterLon_ = wrapLongitude(lon - (mouseX_ - cx) * degPerPxNew);
                mapCenterLat_ = std::clamp(lat + (mouseY_ - cy) * degPerPxNew, -85.0, 85.0);
                (void)degPerPxOld;
                mapZoom_ = nz;
            }
            break;
        }
        case SDL_KEYDOWN: {
            if (io.WantCaptureKeyboard || traceActive_) break;
            SDL_Keycode k = e.key.keysym.sym;
            bool ctrl = (e.key.keysym.mod & KMOD_CTRL) != 0;
            if (ctrl && k == SDLK_f) focusSearch_ = true;
            else if (ctrl && k == SDLK_s) saveSettings();
            else if (k == SDLK_h || k == SDLK_HOME) goHome();
            else if (k == SDLK_m) setProjection(projection_ == 0 ? 1 : 0);
            else if (k == SDLK_l) showLabels_ = !showLabels_;
            else if (k == SDLK_g) showGrid_ = !showGrid_;
            else if (k == SDLK_i) showInspector_ = !showInspector_;
            else if (k == SDLK_TAB) uiHidden_ = !uiHidden_;
            else if (k == SDLK_F1) showControls_ = !showControls_;
            else if (k == SDLK_F2) showStats_ = !showStats_;
            else if (k == SDLK_F3) wireframe_ = !wireframe_;
            else if (k == SDLK_F12) {
                std::string p = defaultShotPath("view");
                captureWindow(p);
                toast("Saved " + p);
            } else if (k >= SDLK_0 && k <= SDLK_3) overlay_ = int(k - SDLK_0);
            else if (k == SDLK_o && projection_ == 0) {
                cam_->setMode(cam_->mode() == CameraController::Mode::Fly ? CameraController::Mode::Orbit : CameraController::Mode::Fly);
                toast(cam_->mode() == CameraController::Mode::Fly ? "Fly mode (WASD, Space/C, drag to look)" : "Orbit mode");
            } else if (k == SDLK_RETURN && hasSelection_) {
                flyToDir(selDir_, std::min(cam_->state().distance, 6000.0), 2.5);
            } else if (k == SDLK_ESCAPE) {
                if (descentActive_) finishDescent();
                else if (cam_->flying()) cam_->cancelFlight();
                else hasSelection_ = false;
            }
            break;
        }
        default: break;
    }
}

void App::updateFrame(double dt) {
    ImGuiIO& io = ImGui::GetIO();
    if (projection_ == 0 && !io.WantCaptureKeyboard && !traceActive_ && !descentActive_) {
        const Uint8* ks = SDL_GetKeyboardState(nullptr);
        bool fast = ks[SDL_SCANCODE_LSHIFT] || ks[SDL_SCANCODE_RSHIFT];
        cam_->keys(dt, ks, fast);
    }
    stepScript(dt);
    stepTrace(dt);
    if (descentActive_) {
        descentT_ += dt;
        double t = std::min(1.0, descentT_ / std::max(descentSeconds_, 0.1));
        overrideValue_ = descent_.at(t);
        overridePose_ = true;
        if (t >= 1.0) finishDescent();
    }
    cam_->update(dt);
    hoverSampleAge_ += dt;
    if (projection_ == 1) updateMapDetail(dt);
}

CameraPose App::currentPose() const { return overridePose_ ? overrideValue_ : cam_->pose(); }

double App::hudAltitude() const {
    CameraPose p = currentPose();
    DVec3 d = normalize(p.position);
    double alt = length(p.position) - kPlanetRadius;
    if (alt < 5.0e5) {
        SampleOptions o;
        o.minWavelength = std::clamp(alt * 0.05, 1.0, 20000.0);
        o.classify = false;
        o.structures = alt < 3000;
        SurfaceSample s = world_.sampler->sampleTerrain(d, o);
        double h = s.waterDepth > 0 && std::isfinite(s.waterSurface) ? std::max(s.elevation, s.waterSurface) : s.elevation;
        return alt - h;
    }
    return alt;
}

OrbitState App::orbitFromPose(const CameraPose& p) const {
    OrbitState s;
    GeoCoord g = pcpfToGeo(p.position);
    EnuFrame f = makeEnuFrameAt(p.position, g.lonDeg);
    DVec3 d = f.dirFromPcpf(p.forward);
    double heading = std::atan2(d.x, d.y) * kRadToDeg;
    double pitch = std::asin(std::clamp(d.z, -1.0, 1.0)) * kRadToDeg;
    double ground = surfaceHeightAt(*world_.sampler, normalize(p.position));
    double alt = std::max(g.elevation - ground, 2.0);
    double pd = std::min(pitch, -8.0);
    double dist = std::min(alt / std::sin(-pd * kDegToRad), 2.0e7);
    DVec3 hit = p.position + normalize(p.forward) * dist;
    if (pitch > -8.0) {
        // looking near the horizon: orbit the ground point under the camera direction instead
        dist = alt / std::sin(8.0 * kDegToRad);
        hit = p.position + f.dirToPcpf(DVec3{std::sin(heading * kDegToRad) * std::cos(8.0 * kDegToRad),
                                              std::cos(heading * kDegToRad) * std::cos(8.0 * kDegToRad), -std::sin(8.0 * kDegToRad)}) *
                               dist;
    }
    s.target = normalize(hit);
    s.distance = dist;
    // heading/pitch are measured at the target in the controller; the frames are nearly parallel
    s.heading = heading < 0 ? heading + 360.0 : heading;
    s.pitch = pd;
    return s;
}

void App::setSelection(const DVec3& dir) {
    selDir_ = normalize(dir);
    hasSelection_ = true;
    refreshSelectionSample();
    GeoCoord g = pcpfToGeo(selDir_ * kPlanetRadius);
    uiState("selection", fmtLatLon(g.latDeg, g.lonDeg));
}

void App::refreshSelectionSample() {
    if (!hasSelection_) return;
    SampleOptions o = SampleOptions::forDetail(SampleDetail::Ground);
    o.slopeStep = 2.0;
    selSample_ = world_.sampler->sample(selDir_, o);
    selSampleValid_ = true;
}

void App::flyToDir(const DVec3& dir, double distance, double seconds) {
    if (descentActive_) finishDescent();
    GeoCoord g = pcpfToGeo(normalize(dir) * kPlanetRadius);
    const OrbitState& s = cam_->state();
    double pitch = distance > 2.0e6 ? -90.0 : (distance > 1.0e5 ? -70.0 : (distance > 5000 ? -55.0 : -35.0));
    if (projection_ == 1) {
        mapCenterLat_ = g.latDeg;
        mapCenterLon_ = g.lonDeg;
        mapZoom_ = std::clamp(4.0e7 / std::max(distance * 2.0, 1.0), 0.6, 4096.0);
    }
    cam_->flyTo(g.latDeg, g.lonDeg, distance, distance > 2.0e6 ? 0.0 : s.heading, pitch, seconds);
}

void App::goHome() {
    if (descentActive_) finishDescent();
    OrbitState h = CameraController::homeState();
    GeoCoord g = pcpfToGeo(h.target * kPlanetRadius);
    cam_->flyTo(g.latDeg, g.lonDeg, h.distance, h.heading, h.pitch, 3.0);
    if (projection_ == 1) {
        mapCenterLat_ = 0;
        mapCenterLon_ = g.lonDeg;
        mapZoom_ = 1.0;
    }
}

void App::startDescentTo(double lat, double lon, double seconds, double endPitchDeg) {
    CameraPose p = currentPose();
    GeoCoord from = pcpfToGeo(p.position);
    descent_ = DescentPath{};
    descent_.from = GeoCoord{from.latDeg, from.lonDeg, 0};
    descent_.to = GeoCoord{lat, lon, 0};
    descent_.startAltitude = std::max(from.elevation, 2000.0);
    descent_.endAboveGround = 2.0;
    descent_.endPitchDeg = endPitchDeg;
    descent_.groundAtTarget = surfaceHeightAt(*world_.sampler, unitFromLatLon(lat, lon));
    descentSeconds_ = std::max(seconds, 1.0);
    descentT_ = 0;
    descentActive_ = true;
    cam_->cancelFlight();
    logLine(strf("descent from %s (%.0f km) to %s, ground %.1f m, %.0f s", fmtLatLon(from.latDeg, from.lonDeg).c_str(),
                 descent_.startAltitude / 1000.0, fmtLatLon(lat, lon).c_str(), descent_.groundAtTarget, descentSeconds_));
}

void App::finishDescent() {
    if (!descentActive_) return;
    descentActive_ = false;
    CameraPose p = overrideValue_;
    overridePose_ = false;
    cam_->setState(orbitFromPose(p));
}

void App::setProjection(int p) {
    if (p == projection_ && p == 0) return;
    if (p == 1) {
        // keep the point of interest: selection if visible, else the camera target
        GeoCoord g = cam_->targetGeo();
        mapCenterLat_ = std::clamp(g.latDeg, -80.0, 80.0);
        mapCenterLon_ = g.lonDeg;
        double alt = std::max(cam_->state().distance, 100.0);
        mapZoom_ = std::clamp(4.0e7 / (alt * 2.2), 0.6, 4096.0);
        ensureMapTexture();
    } else if (projection_ == 1) {
        // back to the globe over the map centre, at the matching scale
        double dist = std::clamp(4.0e7 / (mapZoom_ * 2.2), 50.0, 1.6e7);
        cam_->lookAt(mapCenterLat_, mapCenterLon_, dist, 0.0, dist > 2.0e5 ? -90.0 : -60.0);
    }
    projection_ = p;
    uiState("projection", p == 0 ? "globe" : "map");
}

DVec3 App::sunDirection() const {
    if (sunMode_ == 1) {
        double lon = (12.0 - utcHours_) * 15.0;
        return unitFromLatLon(0.0, lon);
    }
    // daylight follows the view: sun high in the north-west of the point being looked at
    DVec3 t = cam_ ? normalize(cam_->state().target) : DVec3{1, 0, 0};
    GeoCoord g = pcpfToGeo(t * kPlanetRadius);
    EnuFrame f = makeEnuFrameAt(t * kPlanetRadius, g.lonDeg);
    return normalize(t * 0.80 + f.north * 0.42 - f.east * 0.42);
}

// ------------------------------------------------------------------ picking
bool App::pickAt(int x, int y, DVec3& dirOut, DVec3* pcpfOut) {
    if (projection_ == 1) {
        double lat, lon;
        screenToMap(float(x), float(y), lat, lon);
        if (lat < -90 || lat > 90) return false;
        dirOut = unitFromLatLon(lat, lon);
        if (pcpfOut) *pcpfOut = dirOut * kPlanetRadius;
        return true;
    }
    DVec3 p;
    if (renderer_.pick(x, y, p)) {
        dirOut = normalize(p);
        if (pcpfOut) *pcpfOut = p;
        return true;
    }
    // sky: intersect the view ray with the reference sphere (limb clicks)
    CameraPose cp = currentPose();
    double ty = std::tan(fovY_ * 0.5), tx = ty * double(drawW_) / std::max(drawH_, 1);
    double nx = (x + 0.5) / drawW_ * 2.0 - 1.0, ny = 1.0 - (y + 0.5) / drawH_ * 2.0;
    DVec3 right = normalize(cross(cp.forward, cp.up)), up = cross(right, cp.forward);
    DVec3 d = normalize(cp.forward + right * (nx * tx) + up * (ny * ty));
    double b = dot(cp.position, d), c = dot(cp.position, cp.position) - kPlanetRadius * kPlanetRadius;
    double disc = b * b - c;
    if (disc < 0) return false;
    double t = -b - std::sqrt(disc);
    if (t < 0) return false;
    p = cp.position + d * t;
    dirOut = normalize(p);
    if (pcpfOut) *pcpfOut = p;
    return true;
}

void App::selectAtCursor() {
    DVec3 d;
    if (pickAt(mouseX_, mouseY_, d)) setSelection(d);
}

void App::updateHover() {
    hasHover_ = false;
    if (ImGui::GetIO().WantCaptureMouse) return;
    DVec3 d;
    if (!pickAt(mouseX_, mouseY_, d)) return;
    hasHover_ = true;
    hoverDir_ = d;
    bool moved = mouseX_ != hoverSampleX_ || mouseY_ != hoverSampleY_;
    if ((moved && hoverSampleAge_ > 0.05) || hoverSampleAge_ > 0.5) {
        SampleOptions o = SampleOptions::forDetail(SampleDetail::Regional);
        if (projection_ == 0 && hudAltitude() < 20000) o = SampleOptions::forDetail(SampleDetail::Ground);
        hoverSample_ = world_.sampler->sample(d, o);
        hoverSampleValid_ = true;
        hoverSampleAge_ = 0;
        hoverSampleX_ = mouseX_;
        hoverSampleY_ = mouseY_;
    }
}

// ------------------------------------------------------------------ globe
void App::renderGlobe() {
    CameraPose p = currentPose();
    ViewCamera vc = toViewCamera(p, fovY_, double(renderer_.renderW()) / std::max(renderer_.renderH(), 1), renderer_.renderH());
    streamer_->update(vc);
    Renderer::View v;
    v.cam = vc;
    v.sunDir = sunDirection();
    v.timeSeconds = clock_;
    v.exposure = exposure_;
    v.overlay = overlay_;
    v.wireframe = wireframe_;
    if (hasSelection_) {
        double h = selSampleValid_ ? (selSample_.isWet() ? selSample_.waterSurface : selSample_.elevation) : 0.0;
        v.highlightPos = selDir_ * (kPlanetRadius + h);
        double dist = length(p.position - v.highlightPos);
        v.highlightRadius = std::clamp(dist * 0.012, 0.6, 1.5e5);
    }
    renderer_.beginFrame(v);
    renderer_.drawTerrain(streamer_->drawList());
    renderer_.drawSky();
    renderer_.drawWater(streamer_->drawList());
    drawGlobeOverlays();
    renderer_.endFrame(drawW_, drawH_);
}

void App::buildGraticule(double stepDeg, double lat0, double lat1, double lon0, double lon1) {
    gridVerts_.clear();
    auto push = [&](double lat, double lon, bool major) {
        DVec3 d = unitFromLatLon(lat, lon);
        double e = std::max(world_.atlas.sampleElevation(d), 0.0);
        LineVertex v;
        v.pos = d * (kPlanetRadius + e + 30.0);
        uint8_t a = major ? 150 : 90;
        v.rgba[0] = 200; v.rgba[1] = 230; v.rgba[2] = 240; v.rgba[3] = a;
        gridVerts_.push_back(v);
    };
    double sub = std::max(stepDeg / 24.0, 0.002);
    for (double lon = std::floor(lon0 / stepDeg) * stepDeg; lon <= lon1 + 1e-9; lon += stepDeg) {
        bool major = std::fmod(std::fabs(lon), stepDeg * 3) < 1e-6;
        for (double lat = lat0; lat < lat1 - 1e-9; lat += sub) {
            push(lat, lon, major);
            push(std::min(lat + sub, lat1), lon, major);
        }
    }
    for (double lat = std::ceil(lat0 / stepDeg) * stepDeg; lat <= lat1 + 1e-9; lat += stepDeg) {
        bool major = std::fmod(std::fabs(lat), stepDeg * 3) < 1e-6 || std::fabs(lat) < 1e-9;
        double s2 = sub / std::max(std::cos(lat * kDegToRad), 0.05);
        s2 = std::min(s2, stepDeg);
        for (double lon = lon0; lon < lon1 - 1e-9; lon += s2) {
            push(lat, lon, major);
            push(lat, std::min(lon + s2, lon1), major);
        }
    }
}

void App::drawGlobeOverlays() {
    CameraPose p = currentPose();
    double alt = length(p.position) - kPlanetRadius;
    if (showGrid_) {
        double step = alt > 4.0e6 ? 10.0 : alt > 1.0e6 ? 5.0 : alt > 2.5e5 ? 1.0 : alt > 4.0e4 ? 0.25 : alt > 6000 ? 0.05 : 0.01;
        GeoCoord c = pcpfToGeo(p.position);
        double span = step >= 10.0 ? 360.0 : step * 16.0;
        double lat0 = step >= 10.0 ? -90.0 : std::max(-90.0, std::floor((c.latDeg - span * 0.5) / step) * step);
        double lat1 = step >= 10.0 ? 90.0 : std::min(90.0, lat0 + span);
        double lon0 = step >= 10.0 ? -180.0 : std::floor((c.lonDeg - span * 0.5) / step) * step;
        double lon1 = step >= 10.0 ? 180.0 : lon0 + span;
        double key[5] = {step, lat0, lat1, lon0, lon1};
        if (std::memcmp(key, gridKey_, sizeof key) != 0) {
            buildGraticule(step, lat0, lat1, lon0, lon1);
            std::memcpy(gridKey_, key, sizeof key);
        }
        renderer_.drawLines(gridVerts_, false, 1.0f, true);
    }
    if (hasSelection_) {
        // pin: a vertical line from the surface up, visible through terrain while on this hemisphere
        double h = selSampleValid_ ? (selSample_.isWet() ? selSample_.waterSurface : selSample_.elevation) : 0.0;
        DVec3 base = selDir_ * (kPlanetRadius + h);
        if (dot(normalize(base), p.position - base) > 0) {
            double dist = length(p.position - base);
            double len = std::clamp(dist * 0.06, 1.5, 4.0e5);
            std::vector<LineVertex> v(2);
            v[0].pos = base;
            v[1].pos = base + selDir_ * len;
            for (auto& q : v) { q.rgba[0] = 255; q.rgba[1] = 210; q.rgba[2] = 90; q.rgba[3] = 230; }
            renderer_.drawLines(v, false, 2.0f, false);
        }
    }
}

void App::drawLabels() {
    if (!showLabels_) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const auto& all = places_.all();
    CameraPose p = currentPose();
    const bool map = projection_ == 1;
    // the map uses the camera distance that shows the same ground width
    double alt = map ? 4.0e7 / (mapZoom_ * 2.2) : std::max(length(p.position) - kPlanetRadius, 1.0);
    struct Cand {
        int idx;
        float x, y;
        int prio;
    };
    std::vector<Cand> cands;
    for (size_t i = 0; i < all.size(); ++i) {
        const Place& pl = all[i];
        int prio;
        double maxAlt, minAlt = 0;
        if (pl.kind == "region") { prio = 0; maxAlt = 4.5e7; minAlt = 9.0e5; }
        else if (pl.kind == "major city") { prio = 1; maxAlt = 4.5e7; }
        else if (pl.kind == "city" || pl.kind == "submerged site" || pl.kind == "landmark" || pl.kind == "basin") { prio = 2; maxAlt = 7.0e6; }
        else if (pl.kind == "volcano" || pl.kind == "crater" || pl.kind == "range" || pl.kind == "volcanic range") { prio = 3; maxAlt = 3.5e6; }
        else if (pl.kind == "river") { prio = 4; maxAlt = 2.5e6; minAlt = 1.5e4; }
        else if (pl.kind == "river mouth") { prio = 5; maxAlt = 2.5e5; }
        else { prio = 6; maxAlt = std::clamp(pl.population * 4.0, 2.0e4, 1.5e6); }
        if (alt > maxAlt || alt < minAlt) continue;
        float x, y;
        if (map) {
            mapToScreen(pl.lat, pl.lon, x, y);
        } else {
            DVec3 pos = unitFromLatLon(pl.lat, pl.lon) * (kPlanetRadius + placeHeights_[i] + 5.0);
            DVec3 toCam = p.position - pos;
            if (dot(normalize(pos), toCam) <= 0) continue;  // beyond the horizon
            if (length(toCam) > std::max(alt * 6.0, 2.0e4) && alt < 2.0e6) continue;
            if (!renderer_.project(pos, x, y)) continue;
        }
        if (x < -50 || y < -20 || x > drawW_ + 50 || y > drawH_ + 20) continue;
        // drawable pixels -> ImGui (window) coordinates
        const double sx = drawW_ > 0 ? double(winW_) / drawW_ : 1.0;
        cands.push_back({int(i), float(x * sx), float(y * sx), prio});
    }
    std::stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.prio < b.prio; });
    std::vector<ImVec4> placed;
    for (const Cand& c : cands) {
        const Place& pl = all[size_t(c.idx)];
        const char* txt = pl.name.c_str();
        ImVec2 ts = ImGui::CalcTextSize(txt);
        bool region = c.prio == 0;
        float tx = region ? c.x - ts.x * 0.5f : c.x + 7, ty = region ? c.y - ts.y * 0.5f : c.y - ts.y * 0.5f;
        ImVec4 r(tx - 3, ty - 2, tx + ts.x + 3, ty + ts.y + 2);
        bool overlap = false;
        for (auto& q : placed)
            if (!(r.z < q.x || r.x > q.z || r.w < q.y || r.y > q.w)) { overlap = true; break; }
        if (overlap) continue;
        placed.push_back(r);
        ImU32 col = region ? IM_COL32(235, 225, 190, 235) : c.prio == 1 ? IM_COL32(255, 255, 255, 255)
                    : c.prio == 4 || c.prio == 5 ? IM_COL32(150, 210, 255, 240) : IM_COL32(225, 235, 240, 240);
        if (!region) {
            ImU32 dot = c.prio <= 2 ? IM_COL32(255, 200, 90, 255) : c.prio == 3 ? IM_COL32(255, 120, 80, 255) : IM_COL32(170, 220, 255, 255);
            dl->AddCircleFilled(ImVec2(c.x, c.y), c.prio <= 1 ? 4.0f : 3.0f, IM_COL32(0, 0, 0, 160));
            dl->AddCircleFilled(ImVec2(c.x, c.y), c.prio <= 1 ? 3.0f : 2.2f, dot);
        }
        dl->AddText(ImVec2(tx + 1, ty + 1), IM_COL32(0, 0, 0, 200), txt);
        dl->AddText(ImVec2(tx, ty), col, txt);
    }
}

// ------------------------------------------------------------------ captures
std::string App::defaultShotPath(const char* tag) const {
    std::error_code ec;
    fs::create_directories(opt_.captureDir, ec);
    std::string t = isoTimeNow();
    for (auto& c : t)
        if (c == ':' || c == '+') c = '-';
    return opt_.captureDir + "/eden_" + tag + "_" + t.substr(0, 19) + strf("_%llu.png", (unsigned long long)frame_);
}

void App::takeScreenshot(const std::string& path) {
    if (!renderer_.screenshot(path)) logLine("screenshot failed: " + path);
}

void App::captureWindow(const std::string& path) {
    std::vector<unsigned char> px(size_t(drawW_) * drawH_ * 3);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, drawW_, drawH_, GL_RGB, GL_UNSIGNED_BYTE, px.data());
    // flip rows in place
    size_t row = size_t(drawW_) * 3;
    std::vector<unsigned char> tmp(row);
    for (int y = 0; y < drawH_ / 2; ++y) {
        unsigned char* a = &px[size_t(y) * row];
        unsigned char* b = &px[size_t(drawH_ - 1 - y) * row];
        std::memcpy(tmp.data(), a, row);
        std::memcpy(a, b, row);
        std::memcpy(b, tmp.data(), row);
    }
    std::error_code ec;
    fs::path parent = fs::path(path).parent_path();
    if (!parent.empty()) fs::create_directories(parent, ec);
    stbi_write_png_compression_level = recordDir_.empty() ? 6 : 1;
    if (!stbi_write_png(path.c_str(), drawW_, drawH_, 3, px.data(), int(row))) logLine("capture failed: " + path);
}

bool App::streamingSettled() const {
    if (!streamer_ || cam_->flying() || descentActive_) return false;
    if (projection_ == 1) return mapBase_ && mapBase_->done && (!mapDetail_ || mapDetail_->done);
    const StreamingStats& s = streamer_->stats();
    return s.settled && s.queued == 0 && s.inFlight == 0 && s.pendingUpload == 0;
}

}  // namespace eden
