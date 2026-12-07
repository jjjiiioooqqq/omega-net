// EDEN Planetary Workbench: equirectangular atlas map. The map is drawn from the same WorldSampler
// as the globe: a whole-planet base image (built once in the background) plus a detail image of the
// current window, refined after the view stops moving.
#include <SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>

#include "app.h"
#include "app_util.h"
#include "eden/parallel.h"
#include "gl.h"
#include "imgui.h"

namespace eden {

namespace {
void runMapJob(const WorldSampler* ws, App::MapJob* job);
}

void App::startMapJob(std::unique_ptr<MapJob>& slot, int w, int h, double lat0, double lat1, double lon0, double lon1,
                      double minWavelength) {
    if (slot && slot->th.joinable()) {
        slot->cancel = true;
        slot->th.join();
    }
    slot = std::make_unique<MapJob>();
    slot->w = w;
    slot->h = h;
    slot->lat0 = lat0;
    slot->lat1 = lat1;
    slot->lon0 = lon0;
    slot->lon1 = lon1;
    slot->minWavelength = minWavelength;
    slot->px.assign(size_t(w) * h * 3, 0);
    MapJob* j = slot.get();
    const WorldSampler* ws = world_.sampler.get();
    slot->th = std::thread([ws, j]() { runMapJob(ws, j); });
}

namespace {
void runMapJob(const WorldSampler* ws, App::MapJob* job) {
    auto t0 = std::chrono::steady_clock::now();
    const int W = job->w, H = job->h;
    std::vector<float> elev(size_t(W) * H, 0.0f);
    std::vector<float> col(size_t(W) * H * 3, 0.0f);
    std::vector<uint8_t> land(size_t(W) * H, 0);
    SampleOptions o;
    o.minWavelength = job->minWavelength;
    o.structures = false;
    o.classify = true;
    o.slopeStep = 0;
    int threads = std::max(1, hardwareThreads() - 1);
    parallelFor(0, H, [&](int64_t y) {
        if (job->cancel) return;
        double lat = job->lat0 + (job->lat1 - job->lat0) * (double(y) + 0.5) / H;
        for (int x = 0; x < W; ++x) {
            double lon = job->lon0 + (job->lon1 - job->lon0) * (double(x) + 0.5) / W;
            SurfaceSample s = ws->sample(unitFromLatLon(lat, lon), o);
            float c[3];
            mapColor(s, c);
            size_t i = size_t(y) * W + x;
            elev[i] = float(s.isWet() ? std::max(s.elevation, -50.0) : s.elevation);
            land[i] = s.isWet() ? 0 : 1;
            col[i * 3 + 0] = c[0];
            col[i * 3 + 1] = c[1];
            col[i * 3 + 2] = c[2];
        }
        job->rowsDone++;
    }, threads, 1);
    if (job->cancel) return;
    // hillshade from pixel neighbours (light from the north-west)
    double dLat = std::fabs(job->lat0 - job->lat1) / H, dLon = (job->lon1 - job->lon0) / W;
    double mPerDeg = 2.0 * kPi * kPlanetRadius / 360.0;
    for (int y = 0; y < H; ++y) {
        double lat = job->lat0 + (job->lat1 - job->lat0) * (double(y) + 0.5) / H;
        double dxm = std::max(dLon * mPerDeg * std::cos(lat * kDegToRad), 1.0), dym = std::max(dLat * mPerDeg, 1.0);
        for (int x = 0; x < W; ++x) {
            size_t i = size_t(y) * W + x;
            int xe = std::min(x + 1, W - 1), xw = std::max(x - 1, 0), yn = std::max(y - 1, 0), ys = std::min(y + 1, H - 1);
            double gx = (elev[size_t(y) * W + xe] - elev[size_t(y) * W + xw]) / (dxm * (xe - xw > 0 ? xe - xw : 1));
            double gy = (elev[size_t(yn) * W + x] - elev[size_t(ys) * W + x]) / (dym * (ys - yn > 0 ? ys - yn : 1));
            double shade = 1.0;
            if (land[i]) {
                // Lambert-like relief shading with light from the north-west; slopes are exaggerated
                // when a pixel spans kilometres so that ranges stay legible at planet scale
                double pxm = std::max(dxm, dym);
                double k = std::clamp(0.9 + 17.1 * (pxm / 27000.0), 0.9, 18.0);
                shade = std::clamp(1.0 + k * (0.7 * gx - 0.7 * gy), 0.55, 1.35);
            }
            for (int k = 0; k < 3; ++k) {
                double v = std::pow(std::clamp(col[i * 3 + k] * shade, 0.0, 1.0), 1.0 / 2.2);
                job->px[i * 3 + k] = (unsigned char)std::lround(v * 255.0);
            }
        }
    }
    job->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    job->done = true;
}

GLuint uploadRgb(GLuint tex, int w, int h, const std::vector<unsigned char>& px, bool repeatS) {
    if (!tex) glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, px.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, repeatS ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}
}  // namespace

void App::ensureMapTexture() {
    if (mapBase_) return;
    startMapJob(mapBase_, 2048, 1024, 90.0, -90.0, -180.0, 180.0, 60000.0);
    logLine("map: building the 2048x1024 base map");
}

void App::mapToScreen(double lat, double lon, float& x, float& y) const {
    double ppd = std::max(drawW_, 1) * mapZoom_ / 360.0;
    x = float(drawW_ * 0.5 + longitudeDelta(mapCenterLon_, lon) * ppd);
    y = float(drawH_ * 0.5 - (lat - mapCenterLat_) * ppd);
}

void App::screenToMap(float x, float y, double& lat, double& lon) const {
    double ppd = std::max(drawW_, 1) * mapZoom_ / 360.0;
    lon = wrapLongitude(mapCenterLon_ + (x - drawW_ * 0.5) / ppd);
    lat = mapCenterLat_ - (y - drawH_ * 0.5) / ppd;
}

void App::updateMapDetail(double dt) {
    ensureMapTexture();
    if (mapBase_ && mapBase_->done && !mapTex_) {
        if (mapBase_->th.joinable()) mapBase_->th.join();
        mapTex_ = uploadRgb(0, mapBase_->w, mapBase_->h, mapBase_->px, true);
        logLine(strf("map: base map ready in %.1f s", mapBase_->seconds));
    }
    double sig[3] = {mapCenterLat_, mapCenterLon_, mapZoom_ * 1000.0 + drawW_ * 1e-3 + drawH_ * 1e-7};
    if (sig[0] != mapViewSig_[0] || sig[1] != mapViewSig_[1] || sig[2] != mapViewSig_[2]) {
        mapViewSig_[0] = sig[0];
        mapViewSig_[1] = sig[1];
        mapViewSig_[2] = sig[2];
        mapIdleTimer_ = 0;
        if (mapDetailPending_ && !mapDetailPending_->done) mapDetailPending_->cancel = true;
    } else {
        mapIdleTimer_ += dt;
    }
    if (mapDetailPending_ && mapDetailPending_->done) {
        if (mapDetailPending_->th.joinable()) mapDetailPending_->th.join();
        mapDetailTex_ = uploadRgb(mapDetailTex_, mapDetailPending_->w, mapDetailPending_->h, mapDetailPending_->px, false);
        mapDetailBounds_[0] = mapDetailPending_->lat0;
        mapDetailBounds_[1] = mapDetailPending_->lat1;
        mapDetailBounds_[2] = mapDetailPending_->lon0;
        mapDetailBounds_[3] = mapDetailPending_->lon1;
        mapDetailValid_ = true;
        mapDetail_ = std::move(mapDetailPending_);
    } else if (mapDetailPending_ && mapDetailPending_->cancel && mapDetailPending_->th.joinable()) {
        mapDetailPending_->th.join();
        mapDetailPending_.reset();
    }
    // refine the visible window once the view has been still for a moment
    if (mapZoom_ >= 2.5 && mapIdleTimer_ > 0.3 && !mapDetailPending_) {
        double ppd = std::max(drawW_, 1) * mapZoom_ / 360.0;
        double halfLon = drawW_ * 0.5 / ppd * 1.08, halfLat = drawH_ * 0.5 / ppd * 1.08;
        double lat0 = std::min(90.0, mapCenterLat_ + halfLat), lat1 = std::max(-90.0, mapCenterLat_ - halfLat);
        double lon0 = mapCenterLon_ - halfLon, lon1 = mapCenterLon_ + halfLon;
        bool same = mapDetailValid_ && std::fabs(mapDetailBounds_[0] - lat0) < 1e-9 && std::fabs(mapDetailBounds_[2] - lon0) < 1e-9 &&
                    std::fabs(mapDetailBounds_[3] - lon1) < 1e-9;
        if (!same) {
            int w = std::min(int(drawW_ * 1.08), 1800), h = std::max(16, int(w * (lat0 - lat1) / (lon1 - lon0)));
            h = std::min(h, 1400);
            double mpp = (lon1 - lon0) / w * (2.0 * kPi * kPlanetRadius / 360.0) * std::cos(mapCenterLat_ * kDegToRad);
            startMapJob(mapDetailPending_, w, h, lat0, lat1, lon0, lon1, std::max(2.5 * mpp, 40.0));
        }
    }
}

void App::renderMap() {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, drawW_, drawH_);
    glClearColor(0.02f, 0.05f, 0.09f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const double ppd = std::max(drawW_, 1) * mapZoom_ / 360.0;
    const double cx = drawW_ * 0.5, cy = drawH_ * 0.5;
    auto yOfLat = [&](double lat) { return float(cy - (lat - mapCenterLat_) * ppd); };
    float yTop = std::max(0.0f, yOfLat(90.0)), yBot = std::min(float(drawH_), yOfLat(-90.0));
    if (mapTex_ && yBot > yTop) {
        double lonL = mapCenterLon_ - cx / ppd, lonR = mapCenterLon_ + (drawW_ - cx) / ppd;
        double latT = mapCenterLat_ - (yTop - cy) / ppd, latB = mapCenterLat_ - (yBot - cy) / ppd;
        ImVec2 uv0(float((lonL + 180.0) / 360.0), float((90.0 - latT) / 180.0));
        ImVec2 uv1(float((lonR + 180.0) / 360.0), float((90.0 - latB) / 180.0));
        dl->AddImage(ImTextureID(intptr_t(mapTex_)), ImVec2(0, yTop), ImVec2(float(drawW_), yBot), uv0, uv1);
    } else if (mapBase_) {
        std::string t = strf("Building the atlas map from the world sampler... %d%%", mapBase_->rowsDone * 100 / std::max(mapBase_->h, 1));
        ImVec2 ts = ImGui::CalcTextSize(t.c_str());
        dl->AddText(ImVec2(float(cx) - ts.x * 0.5f, float(cy)), IM_COL32(200, 220, 230, 255), t.c_str());
    }
    if (mapDetailValid_ && mapDetailTex_ && mapZoom_ >= 2.0) {
        // place the detail image by its geographic bounds relative to the current centre
        double west = mapCenterLon_ + longitudeDelta(mapCenterLon_, mapDetailBounds_[2]);
        float x0 = float(cx + (west - mapCenterLon_) * ppd);
        float x1 = float(x0 + (mapDetailBounds_[3] - mapDetailBounds_[2]) * ppd);
        float y0 = yOfLat(mapDetailBounds_[0]), y1 = yOfLat(mapDetailBounds_[1]);
        dl->AddImage(ImTextureID(intptr_t(mapDetailTex_)), ImVec2(x0, y0), ImVec2(x1, y1));
    }
    if (showGrid_) {
        double step = mapZoom_ < 2 ? 30 : mapZoom_ < 6 ? 10 : mapZoom_ < 20 ? 5 : mapZoom_ < 80 ? 1 : mapZoom_ < 400 ? 0.25 : 0.05;
        double lonL = mapCenterLon_ - cx / ppd, lonR = mapCenterLon_ + (drawW_ - cx) / ppd;
        for (double lon = std::floor(lonL / step) * step; lon <= lonR; lon += step) {
            float x = float(cx + (lon - mapCenterLon_) * ppd);
            dl->AddLine(ImVec2(x, yTop), ImVec2(x, yBot), IM_COL32(220, 235, 245, 70));
            dl->AddText(ImVec2(x + 3, yTop + 2), IM_COL32(220, 235, 245, 150), strf("%g°", wrapLongitude(lon)).c_str());
        }
        for (double lat = std::ceil(-90.0 / step) * step; lat <= 90.0; lat += step) {
            float y = yOfLat(lat);
            if (y < yTop || y > yBot) continue;
            dl->AddLine(ImVec2(0, y), ImVec2(float(drawW_), y), IM_COL32(220, 235, 245, lat == 0 ? 120 : 70));
            dl->AddText(ImVec2(4, y + 2), IM_COL32(220, 235, 245, 150), strf("%g°", lat).c_str());
        }
    }
    if (hasSelection_) {
        GeoCoord g = pcpfToGeo(selDir_ * kPlanetRadius);
        float x, y;
        mapToScreen(g.latDeg, g.lonDeg, x, y);
        dl->AddCircle(ImVec2(x, y), 9, IM_COL32(0, 0, 0, 200), 24, 4);
        dl->AddCircle(ImVec2(x, y), 9, IM_COL32(255, 210, 90, 255), 24, 2);
        dl->AddLine(ImVec2(x - 15, y), ImVec2(x - 5, y), IM_COL32(255, 210, 90, 255), 2);
        dl->AddLine(ImVec2(x + 5, y), ImVec2(x + 15, y), IM_COL32(255, 210, 90, 255), 2);
        dl->AddLine(ImVec2(x, y - 15), ImVec2(x, y - 5), IM_COL32(255, 210, 90, 255), 2);
        dl->AddLine(ImVec2(x, y + 5), ImVec2(x, y + 15), IM_COL32(255, 210, 90, 255), 2);
    }
}

}  // namespace eden
