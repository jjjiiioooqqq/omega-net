// EDEN Planetary Workbench: ImGui panels (menu, atlas panel, inspector, status bar, reference windows).
#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

#include "app.h"
#include "app_util.h"
#include "eden/content.h"
#include "eden/layout.h"
#include "eden/settlements_api.h"
#include "eden/sysinfo.h"
#include "imgui.h"

namespace eden {

namespace {
const char* kOverlayNames[] = {"Natural colour", "Slope", "Biome tint", "Elevation bands"};

void keyRow(const char* key, const char* what) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.95f, 1), "%s", key);
    ImGui::TableSetColumnIndex(1);
    ImGui::TextUnformatted(what);
}
}  // namespace

// ------------------------------------------------------------------ coordinate entry
bool App::parseCoordinates(const std::string& in, double& lat, double& lon, double* alt) const {
    // Accepts "-24, 114", "24S 114E", "24°S 114°E", "S24 E114", "24 30 0 S 114 15 0 E",
    // "24°30'00\"S 114°15'00\"E" and an optional trailing view distance in metres ("-24 114 1500").
    std::string s;
    for (size_t i = 0; i < in.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(in[i]);
        if (c >= 0x80) { s += ' '; continue; }  // degree sign / primes (UTF-8 bytes)
        if (c == '\'' || c == '"' || c == ',' || c == ';' || c == '/') { s += ' '; continue; }
        s += char(std::toupper(c));
    }
    struct Tok { bool num; double v; char h; };
    std::vector<Tok> toks;
    for (size_t i = 0; i < s.size();) {
        char c = s[i];
        if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }
        if (c == 'N' || c == 'S' || c == 'E' || c == 'W') { toks.push_back({false, 0, c}); ++i; continue; }
        if (std::isdigit(static_cast<unsigned char>(c)) || c == '-' || c == '+' || c == '.') {
            size_t j = i + 1;
            while (j < s.size() && (std::isdigit(static_cast<unsigned char>(s[j])) || s[j] == '.')) ++j;
            std::string num = s.substr(i, j - i);
            char* end = nullptr;
            double v = std::strtod(num.c_str(), &end);
            if (!end || end == num.c_str()) return false;
            toks.push_back({true, v, 0});
            i = j;
            continue;
        }
        return false;
    }
    if (toks.empty()) return false;
    auto groupValue = [](const std::vector<double>& g, double& out) {
        if (g.empty() || g.size() > 3) return false;
        double sign = g[0] < 0 ? -1 : 1;
        double v = std::fabs(g[0]);
        if (g.size() > 1) { if (g[1] < 0 || g[1] >= 60) return false; v += g[1] / 60.0; }
        if (g.size() > 2) { if (g[2] < 0 || g[2] >= 60) return false; v += g[2] / 3600.0; }
        out = sign * v;
        return true;
    };
    bool hasLetters = false;
    for (auto& t : toks) hasLetters |= !t.num;
    bool haveLat = false, haveLon = false;
    double extra = std::nan("");
    if (!hasLetters) {
        std::vector<double> n;
        for (auto& t : toks) n.push_back(t.v);
        std::vector<double> a, b;
        if (n.size() == 2 || n.size() == 3) { a = {n[0]}; b = {n[1]}; if (n.size() == 3) extra = n[2]; }
        else if (n.size() == 4) { a = {n[0], n[1]}; b = {n[2], n[3]}; }
        else if (n.size() == 6 || n.size() == 7) { a = {n[0], n[1], n[2]}; b = {n[3], n[4], n[5]}; if (n.size() == 7) extra = n[6]; }
        else return false;
        if (!groupValue(a, lat) || !groupValue(b, lon)) return false;
        haveLat = haveLon = true;
    } else {
        bool prefix = !toks[0].num;
        std::vector<double> g;
        char pending = 0;
        auto close = [&](char h) {
            double v;
            if (!groupValue(g, v)) return false;
            if (h == 'S' || h == 'W') v = -std::fabs(v);
            if (h == 'N' || h == 'S') { if (haveLat) return false; lat = v; haveLat = true; }
            else { if (haveLon) return false; lon = v; haveLon = true; }
            g.clear();
            return true;
        };
        for (size_t i = 0; i < toks.size(); ++i) {
            const Tok& t = toks[i];
            if (t.num) { g.push_back(t.v); continue; }
            if (prefix) {
                if (pending && !close(pending)) return false;
                pending = t.h;
            } else {
                if (!close(t.h)) return false;
            }
        }
        if (prefix) {
            if (!pending || !close(pending)) return false;
        } else if (!g.empty()) {
            if (g.size() != 1) return false;
            extra = g[0];
        }
    }
    if (!haveLat || !haveLon || std::fabs(lat) > 90.0 || std::fabs(lon) > 360.0) return false;
    lon = wrapLongitude(lon);
    if (alt) *alt = extra;
    return true;
}

// ------------------------------------------------------------------ frame UI
void App::drawUi() {
    updateHover();
    drawLabels();
    if (uiHidden_) {
        drawScaleBar(16.0f, float(drawH_) - 40.0f);
        return;
    }
    uiRects_.clear();
    drawMenuBar();
    if (showAtlas_) drawAtlasPanel();
    if (showInspector_) drawInspector();
    drawStatusBar();
    if (showStats_) drawStatsWindow();
    if (showControls_) drawControlsWindow();
    if (showAbout_) drawAboutWindow();
    drawScaleBar(showAtlas_ ? 372.0f * dpiScale_ : 16.0f, float(drawH_) - 64.0f * dpiScale_);
    if (toastTimer_ > 0 && !toast_.empty()) {
        ImVec2 ts = ImGui::CalcTextSize(toast_.c_str());
        ImGui::SetNextWindowPos(ImVec2((drawW_ - ts.x) * 0.5f - 12, 44 * dpiScale_));
        ImGui::SetNextWindowBgAlpha(std::min(1.0, toastTimer_) * 0.85f);
        ImGui::Begin("##toast", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                                              ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::TextUnformatted(toast_.c_str());
        ImGui::End();
    }
    if (descentActive_) {
        ImGui::SetNextWindowPos(ImVec2(drawW_ * 0.5f, 84 * dpiScale_), 0, ImVec2(0.5f, 0));
        ImGui::Begin("##descent", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing);
        ImGui::Text("Descending to %s  -  %s above ground", fmtLatLon(descent_.to.latDeg, descent_.to.lonDeg).c_str(),
                    fmtDistance(hudAltitude()).c_str());
        ImGui::ProgressBar(float(std::min(1.0, descentT_ / descentSeconds_)), ImVec2(320 * dpiScale_, 0));
        if (ImGui::Button("Stop here (Esc)")) finishDescent();
        uiMark("descent.stop");
        ImGui::End();
    }
    manifestTimer_ -= 1.0 / 60.0;
    if (!opt_.uiManifestPath.empty() && manifestTimer_ <= 0) {
        writeUiManifest();
        manifestTimer_ = 0.25;
    }
}

void App::drawMenuBar() {
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Save screenshot", "F12")) {
            std::string p = defaultShotPath("view");
            captureWindow(p);
            toast("Saved " + p);
        }
        if (ImGui::MenuItem("Save settings and view", "Ctrl+S")) { saveSettings(); toast("Settings saved to " + settings_.path()); }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", "Alt+F4")) running_ = false;
        ImGui::EndMenu();
    }
    uiMark("menu.file");
    if (ImGui::BeginMenu("View")) {
        if (ImGui::MenuItem("Globe", "M", projection_ == 0)) setProjection(0);
        if (ImGui::MenuItem("Map (equirectangular)", "M", projection_ == 1)) setProjection(1);
        ImGui::Separator();
        ImGui::MenuItem("Labels", "L", &showLabels_);
        ImGui::MenuItem("Latitude / longitude grid", "G", &showGrid_);
        if (ImGui::BeginMenu("Overlay")) {
            for (int i = 0; i < 4; ++i)
                if (ImGui::MenuItem(kOverlayNames[i], strf("%d", i).c_str(), overlay_ == i)) overlay_ = i;
            ImGui::EndMenu();
        }
        ImGui::Separator();
        ImGui::MenuItem("Atlas panel", nullptr, &showAtlas_);
        ImGui::MenuItem("Inspector", "I", &showInspector_);
        ImGui::MenuItem("Streaming statistics", "F2", &showStats_);
        ImGui::MenuItem("Wireframe", "F3", &wireframe_);
        ImGui::MenuItem("Hide interface", "Tab", &uiHidden_);
        ImGui::EndMenu();
    }
    uiMark("menu.view");
    if (ImGui::BeginMenu("Camera")) {
        if (ImGui::MenuItem("Home (orbit view)", "H")) goHome();
        bool fly = cam_->mode() == CameraController::Mode::Fly;
        if (ImGui::MenuItem("Fly mode", "O", fly)) cam_->setMode(fly ? CameraController::Mode::Orbit : CameraController::Mode::Fly);
        if (ImGui::MenuItem("Descend to the selected point", nullptr, false, hasSelection_)) {
            GeoCoord g = pcpfToGeo(selDir_ * kPlanetRadius);
            startDescentTo(g.latDeg, g.lonDeg, 14.0);
        }
        ImGui::EndMenu();
    }
    uiMark("menu.camera");
    if (ImGui::BeginMenu("Help")) {
        ImGui::MenuItem("Keys and mouse", "F1", &showControls_);
        ImGui::MenuItem("About EDEN", nullptr, &showAbout_);
        ImGui::EndMenu();
    }
    uiMark("menu.help");
    ImGui::EndMainMenuBar();
}

void App::drawAtlasPanel() {
    const float w = 356.0f * dpiScale_;
    float top = ImGui::GetFrameHeight();
    ImGui::SetNextWindowPos(ImVec2(8, top + 8), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w, 0), ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0), ImVec2(w, float(drawH_) - top - 60 * dpiScale_));
    ImGui::Begin("Atlas", &showAtlas_, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize);
    // projection
    ImGui::TextDisabled("Projection");
    ImGui::SameLine(110 * dpiScale_);
    if (ImGui::RadioButton("Globe", projection_ == 0)) setProjection(0);
    uiMark("projection.globe");
    ImGui::SameLine();
    if (ImGui::RadioButton("Map", projection_ == 1)) setProjection(1);
    uiMark("projection.map");
    ImGui::SameLine();
    if (ImGui::Button("Home")) goHome();
    uiMark("camera.home");

    // search
    ImGui::Separator();
    ImGui::TextDisabled("Find a place");
    if (focusSearch_) {
        ImGui::SetKeyboardFocusHere();
        focusSearch_ = false;
    }
    ImGui::SetNextItemWidth(-1);
    bool enter = ImGui::InputTextWithHint("##search", "city, region, river, basin...", searchBuf_, sizeof searchBuf_,
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    uiMark("search.input");
    searchHits_ = places_.search(searchBuf_, 10);
    auto goPlace = [&](const Place* p) {
        DVec3 d = unitFromLatLon(p->lat, p->lon);
        setSelection(d);
        flyToDir(d, p->viewDistance, 3.0);
        toast("Flying to " + p->name);
    };
    if (searchBuf_[0]) {
        if (enter && !searchHits_.empty()) goPlace(searchHits_[0]);
        if (ImGui::BeginListBox("##hits", ImVec2(-1, std::min<float>(10, float(searchHits_.size()) + 0.4f) * ImGui::GetTextLineHeightWithSpacing()))) {
            for (size_t i = 0; i < searchHits_.size(); ++i) {
                const Place* p = searchHits_[i];
                std::string label = p->name + "##" + std::to_string(i);
                if (ImGui::Selectable(label.c_str())) goPlace(p);
                uiMark(strf("search.hit%zu", i).c_str());
                ImGui::SameLine(w - 120 * dpiScale_);
                ImGui::TextDisabled("%s", p->kind.c_str());
            }
            if (searchHits_.empty()) ImGui::TextDisabled("no match");
            ImGui::EndListBox();
        }
    }

    // coordinates
    ImGui::Separator();
    ImGui::TextDisabled("Go to coordinates");
    ImGui::SetNextItemWidth(-1);
    bool cEnter = ImGui::InputTextWithHint("##coord", "e.g. 12.5S 101.25E  or  -12.5, 101.25", coordBuf_, sizeof coordBuf_,
                                           ImGuiInputTextFlags_EnterReturnsTrue);
    uiMark("coord.input");
    bool fly = ImGui::Button("Fly to");
    uiMark("coord.fly");
    ImGui::SameLine();
    bool descend = ImGui::Button("Descend to ground");
    uiMark("coord.descend");
    ImGui::SameLine();
    bool selOnly = ImGui::Button("Select");
    uiMark("coord.select");
    if (cEnter || fly || descend || selOnly) {
        double lat, lon, alt = std::nan("");
        if (parseCoordinates(coordBuf_, lat, lon, &alt)) {
            coordError_.clear();
            DVec3 d = unitFromLatLon(lat, lon);
            setSelection(d);
            if (descend) {
                startDescentTo(lat, lon, 14.0);
            } else if (!selOnly) {
                double dist = std::isfinite(alt) && alt > 2.0 ? alt : 2500.0;
                flyToDir(d, dist, 3.0);
            }
            toast(strf("%s %s", descend ? "Descending to" : selOnly ? "Selected" : "Flying to", fmtLatLon(lat, lon).c_str()));
        } else {
            coordError_ = "Could not read that. Use decimal degrees (lat, lon) or 24S 114E.";
        }
    }
    if (!coordError_.empty()) ImGui::TextColored(ImVec4(1, 0.55f, 0.45f, 1), "%s", coordError_.c_str());

    // named anchors
    ImGui::Separator();
    if (ImGui::CollapsingHeader("Cities and landmarks")) {
        for (const Place& p : places_.all()) {
            if (p.kind != "major city" && p.kind != "city" && p.kind != "landmark" && p.kind != "submerged site" && p.kind != "basin" &&
                p.kind != "volcano" && p.kind != "crater")
                continue;
            if (ImGui::Selectable((p.name + "##anchor").c_str())) goPlace(&p);
            ImGui::SameLine(w - 120 * dpiScale_);
            ImGui::TextDisabled("%s", p.kind.c_str());
        }
    }
    uiMark("places.header");
    if (ImGui::CollapsingHeader("Regions")) {
        for (const Place& p : places_.all()) {
            if (p.kind != "region") continue;
            if (ImGui::Selectable((p.name + "##region").c_str())) goPlace(&p);
        }
    }

    // display
    ImGui::Separator();
    ImGui::TextDisabled("Display");
    ImGui::SetNextItemWidth(170 * dpiScale_);
    ImGui::Combo("Overlay", &overlay_, kOverlayNames, 4);
    uiMark("display.overlay");
    ImGui::Checkbox("Labels", &showLabels_);
    ImGui::SameLine();
    ImGui::Checkbox("Grid", &showGrid_);
    ImGui::SameLine();
    ImGui::Checkbox("Wireframe", &wireframe_);
    int sm = sunMode_;
    ImGui::RadioButton("Daylight follows view", &sm, 0);
    ImGui::SameLine();
    ImGui::RadioButton("UTC time", &sm, 1);
    sunMode_ = sm;
    if (sunMode_ == 1) {
        float h = float(utcHours_);
        ImGui::SetNextItemWidth(200 * dpiScale_);
        if (ImGui::SliderFloat("UTC hour", &h, 0.0f, 24.0f, "%.2f h")) utcHours_ = h;
    }
    ImGui::SetNextItemWidth(200 * dpiScale_);
    ImGui::SliderFloat("Exposure", &exposure_, 0.1f, 1.2f, "%.2f");
    float pe = float(streamCfg_.pixelError);
    ImGui::SetNextItemWidth(200 * dpiScale_);
    if (ImGui::SliderFloat("Detail (px error)", &pe, 0.75f, 6.0f, "%.2f")) {
        streamCfg_.pixelError = pe;
        streamer_->setPixelError(pe);
    }
    float rs = renderScale_;
    ImGui::SetNextItemWidth(200 * dpiScale_);
    if (ImGui::SliderFloat("Render scale", &rs, 0.5f, 1.0f, "%.2f")) {
        renderScale_ = rs;
        renderer_.resize(drawW_, drawH_, renderScale_);
    }
    ImGui::End();
}

void App::drawInspector() {
    const float w = 340.0f * dpiScale_;
    float top = ImGui::GetFrameHeight();
    ImGui::SetNextWindowPos(ImVec2(float(drawW_) - w - 8, top + 8), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w, 0), ImGuiCond_Always);
    ImGui::Begin("Inspector", &showInspector_, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize);
    if (!hasSelection_ || !selSampleValid_) {
        ImGui::TextWrapped("Click the globe or map to inspect a point, or enter coordinates in the Atlas panel.");
        ImGui::End();
        return;
    }
    const SurfaceSample& s = selSample_;
    // nearest named place
    const Place* nearest = nullptr;
    double nd = 1e18;
    for (const Place& p : places_.all()) {
        if (p.kind == "region" || p.kind == "river") continue;
        double d = greatCircleDistance(s.latDeg, s.lonDeg, p.lat, p.lon);
        if (d < nd) { nd = d; nearest = &p; }
    }
    ImGui::PushFont(fontMono_);
    ImGui::TextUnformatted(fmtLatLon(s.latDeg, s.lonDeg, 5).c_str());
    ImGui::TextDisabled("%s", fmtDms(s.latDeg, s.lonDeg).c_str());
    ImGui::PopFont();
    ImGui::Separator();
    if (ImGui::BeginTable("insp", 2, ImGuiTableFlags_SizingStretchProp)) {
        auto row = [](const char* k, const std::string& v) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextDisabled("%s", k);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(v.c_str());
        };
        if (s.isWet()) {
            row("Water depth", strf("%.1f m", s.waterDepth));
            row("Water surface", strf("%.1f m", s.waterSurface));
            row(s.water == WaterKind::Ocean ? "Seafloor" : "Bed", strf("%.1f m", s.elevation));
        } else {
            row("Elevation", strf("%.1f m", s.elevation));
        }
        row("Water", s.water == WaterKind::None ? std::string("dry land") : std::string(waterKindName(s.water)));
        row("Biome", biomeInfo(s.biome).name);
        row("Material", materialName(s.material));
        row("Region", regionName(s.region));
        if (s.settlementId >= 0 && world_.settlementsPtr()) {
            SettlementInfo si = settlementInfo(*world_.settlementsPtr(), s.settlementId);
            row("Settlement", si.name + " (" + si.kindName + ")");
        } else {
            row("Settlement", "none");
        }
        if (s.structure != StructureKind::None) row("Structure", strf("%s #%llu", structureKindName(s.structure), (unsigned long long)s.structureId));
        row("Coast", s.coastDistKm >= 0 ? strf("%.1f km inland", s.coastDistKm) : strf("%.1f km offshore", -s.coastDistKm));
        row("Temperature", strf("%.1f °C", s.temperature));
        row("Moisture", strf("%.2f", s.moisture));
        row("Slope", strf("%.1f°", std::atan(s.slope) * kRadToDeg));
        if (s.vegetation > 0) row("Vegetation", strf("%.1f plants / 100 m²", s.vegetation));
        if (s.riverDistM < 5000) row("River channel", fmtDistance(s.riverDistM) + " away");
        if (nearest) row("Nearest place", nearest->name + " (" + fmtDistance(nd) + ")");
        ImGui::EndTable();
    }
    ImGui::Separator();
    if (ImGui::Button("Fly here")) flyToDir(selDir_, std::min(std::max(cam_->state().distance * 0.3, 1500.0), 2.0e5), 2.5);
    uiMark("inspect.fly");
    ImGui::SameLine();
    if (ImGui::Button("Descend to ground")) startDescentTo(s.latDeg, s.lonDeg, 14.0);
    uiMark("inspect.descend");
    ImGui::SameLine();
    if (ImGui::Button("Copy")) SDL_SetClipboardText(strf("%.6f, %.6f", s.latDeg, s.lonDeg).c_str());
    uiMark("inspect.copy");
    ImGui::SameLine();
    if (ImGui::Button("Clear")) hasSelection_ = false;
    uiMark("inspect.clear");
    ImGui::End();
}

void App::drawStatusBar() {
    float h = ImGui::GetFrameHeight() + 8;
    ImGui::SetNextWindowPos(ImVec2(0, float(drawH_) - h));
    ImGui::SetNextWindowSize(ImVec2(float(drawW_), h));
    ImGui::Begin("##status", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                          ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::PushFont(fontMono_);
    if (hasHover_ && hoverSampleValid_) {
        const SurfaceSample& s = hoverSample_;
        std::string z = s.isWet() ? strf("depth %.0f m", s.waterDepth) : strf("elev %.0f m", s.elevation);
        std::string where = biomeInfo(s.biome).name;
        if (s.settlementId >= 0 && world_.settlementsPtr()) where = settlementInfo(*world_.settlementsPtr(), s.settlementId).name;
        ImGui::Text("%s  %s  %s, %s", fmtLatLon(s.latDeg, s.lonDeg).c_str(), z.c_str(), where.c_str(), regionName(s.region));
    } else {
        ImGui::TextDisabled("cursor off the planet");
    }
    ImGui::SameLine(float(drawW_) * 0.50f);
    if (projection_ == 0) {
        double alt = hudAltitude();
        ImGui::Text("alt %s", fmtDistance(alt).c_str());
    } else {
        ImGui::Text("map zoom %.1fx", mapZoom_);
    }
    ImGui::SameLine(float(drawW_) * 0.63f);
    const StreamingStats& st = streamer_->stats();
    ImGui::Text("%.0f fps %.1f ms | tiles %d L%d | %s", fps_, frameMs_, st.drawn, st.maxLevelDrawn,
                streamingSettled() ? "settled" : strf("streaming %d", st.queued + st.inFlight + st.pendingUpload).c_str());
    ImGui::PopFont();
    ImGui::End();
}

void App::drawScaleBar(float x, float y) {
    double mpp;
    if (projection_ == 0) {
        CameraPose p = currentPose();
        double d = std::max(hudAltitude(), 1.0);
        if (!overridePose_ && cam_->mode() == CameraController::Mode::Orbit) d = cam_->state().distance;
        mpp = d * 2.0 * std::tan(fovY_ * 0.5) / std::max(drawH_, 1);
        (void)p;
    } else {
        mpp = (2.0 * kPi * kPlanetRadius / 360.0) * (360.0 / (std::max(drawW_, 1) * mapZoom_)) * std::cos(mapCenterLat_ * kDegToRad);
    }
    double len = niceLength(mpp * 160.0 * dpiScale_);
    float px = float(len / mpp);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImU32 c = IM_COL32(240, 245, 250, 230), sh = IM_COL32(0, 0, 0, 170);
    dl->AddRectFilled(ImVec2(x - 1, y - 1), ImVec2(x + px + 1, y + 5), sh);
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + px * 0.5f, y + 4), c);
    dl->AddRect(ImVec2(x, y), ImVec2(x + px, y + 4), c);
    std::string t = fmtDistance(len);
    dl->AddText(ImVec2(x + 1, y - 19), sh, t.c_str());
    dl->AddText(ImVec2(x, y - 20), c, t.c_str());
    if (projection_ == 0) {
        std::string a = "camera " + fmtDistance(hudAltitude()) + " above ground";
        dl->AddText(ImVec2(x + px + 15, y - 7), sh, a.c_str());
        dl->AddText(ImVec2(x + px + 14, y - 8), c, a.c_str());
    }
}

void App::drawStatsWindow() {
    ImGui::SetNextWindowPos(ImVec2(float(drawW_) - 360 * dpiScale_ - 8, float(drawH_) * 0.52f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(360 * dpiScale_, 0), ImGuiCond_FirstUseEver);
    ImGui::Begin("Streaming statistics", &showStats_);
    const StreamingStats& s = streamer_->stats();
    FrameTimes ft = renderer_.times();
    ImGui::PushFont(fontMono_);
    ImGui::Text("frame %.2f ms  cpu %.2f ms  gpu %s", frameMs_, cpuMs_, ft.gpuValid ? strf("%.2f ms", ft.gpuMs).c_str() : "n/a");
    ImGui::Text("render %dx%d (scale %.2f)  draw calls %d", renderer_.renderW(), renderer_.renderH(), renderScale_, renderer_.drawCalls());
    ImGui::Text("triangles %.2f M", double(renderer_.triangles()) / 1e6);
    ImGui::Separator();
    ImGui::Text("drawn %d  levels %d..%d  fallback %d", s.drawn, s.minLevelDrawn, s.maxLevelDrawn, s.fallbackParents);
    ImGui::Text("visited %d  culled frustum %d horizon %d", s.visited, s.culledFrustum, s.culledHorizon);
    ImGui::Text("wanted %d  queued %d  in flight %d  upload %d", s.wanted, s.queued, s.inFlight, s.pendingUpload);
    ImGui::Text("CPU tiles %d (%s)  peak %s", s.cpuTiles, fmtBytes(double(s.cpuBytes)).c_str(), fmtBytes(double(s.peakCpuBytes)).c_str());
    ImGui::Text("GPU tiles %d (%s)  peak %s", s.gpuTiles, fmtBytes(double(s.gpuBytes)).c_str(), fmtBytes(double(s.peakGpuBytes)).c_str());
    ImGui::Text("generated %llu  disk hits %llu  writes %llu", (unsigned long long)s.generated, (unsigned long long)s.diskHits,
                (unsigned long long)s.diskWrites);
    ImGui::Text("tile latency p50 %.0f p95 %.0f max %.0f ms", s.latency.p50, s.latency.p95, s.latency.max);
    ImGui::Text("generation mean %.1f ms", s.genMsMean);
    ImGui::Text("process RSS %s  peak %s", fmtBytes(double(processRssBytes())).c_str(), fmtBytes(double(processPeakRssBytes())).c_str());
    ImGui::PopFont();
    ImGui::Separator();
    ImGui::TextWrapped("%s", renderer_.glRenderer.c_str());
    ImGui::TextDisabled("%s", renderer_.glVersion.c_str());
    if (ImGui::CollapsingHeader("Log")) {
        ImGui::BeginChild("log", ImVec2(0, 160 * dpiScale_), true);
        ImGui::PushFont(fontMono_);
        for (auto& l : log_) ImGui::TextUnformatted(l.c_str());
        ImGui::SetScrollHereY(1.0f);
        ImGui::PopFont();
        ImGui::EndChild();
    }
    ImGui::End();
}

void App::drawControlsWindow() {
    ImGui::SetNextWindowPos(ImVec2(float(drawW_) * 0.5f, float(drawH_) * 0.5f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::Begin("Keys and mouse", &showControls_, ImGuiWindowFlags_AlwaysAutoResize);
    if (ImGui::BeginTable("keys", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
        keyRow("Left drag", "Pan: the ground under the cursor follows it (fly mode: look)");
        keyRow("Mouse wheel", "Zoom toward the point under the cursor");
        keyRow("Right drag", "Turn and tilt the view");
        keyRow("Click", "Select and inspect a point");
        keyRow("Double click", "Fly in toward the clicked point");
        keyRow("Middle click", "Select without moving");
        keyRow("W A S D / arrows", "Move (Shift = faster)");
        keyRow("Q / E", "Turn left / right");
        keyRow("R / F", "Tilt up / down");
        keyRow("+ / - / PgUp / PgDn", "Zoom in / out");
        keyRow("Space / C", "Fly mode: up / down");
        keyRow("O", "Toggle orbit / fly mode");
        keyRow("Enter", "Fly to the selected point");
        keyRow("H / Home", "Home (orbit view of the whole planet)");
        keyRow("M", "Switch globe / map projection (keeps the point of interest)");
        keyRow("0 1 2 3", "Overlay: natural, slope, biome tint, elevation bands");
        keyRow("L / G / I", "Labels / grid / inspector");
        keyRow("Ctrl+F", "Find a place");
        keyRow("Ctrl+S", "Save settings and the current view");
        keyRow("Tab", "Hide / show the interface");
        keyRow("F1 / F2 / F3", "This reference / statistics / wireframe");
        keyRow("F12", "Save a screenshot");
        keyRow("Esc", "Stop a flight or descent, clear the selection");
        ImGui::EndTable();
    }
    ImGui::End();
}

void App::drawAboutWindow() {
    ImGui::SetNextWindowPos(ImVec2(float(drawW_) * 0.5f, float(drawH_) * 0.5f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::Begin("About EDEN", &showAbout_, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PushFont(fontLarge_);
    ImGui::TextUnformatted("EDEN Planetary Workbench");
    ImGui::PopFont();
    ImGui::TextDisabled("Anteva Studios - synthetic planet atlas and hazard testbed");
    ImGui::Separator();
    ImGui::Text("Atlas generator %u, sampler %u, seed %016llx", kGeneratorVersion, kSamplerVersion,
                (unsigned long long)world_.atlas.params.seed);
    ImGui::Text("Atlas content key %s", hex64(world_.atlas.contentKey()).c_str());
    ImGui::Text("Concept trace %s", hex64(world_.atlas.traceHash).c_str());
    ImGui::Text("Land %.1f %%, %zu catalogued rivers", world_.atlas.landFraction * 100.0, world_.atlas.majorRivers.size());
    ImGui::Separator();
    ImGui::TextUnformatted("Third-party components (see NOTICES.txt):");
    ImGui::BulletText("SDL2 2.30 (zlib)");
    ImGui::BulletText("Dear ImGui 1.91.5 (MIT)");
    ImGui::BulletText("Jolt Physics 5.2 (MIT)");
    ImGui::BulletText("stb_image / stb_image_write (public domain / MIT)");
    ImGui::BulletText("DejaVu Sans (Bitstream Vera licence), JetBrains Mono (SIL OFL 1.1)");
    ImGui::End();
}

}  // namespace eden
