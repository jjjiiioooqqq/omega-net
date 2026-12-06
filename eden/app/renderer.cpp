#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "eden/tile.h"
#include "shaders.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace eden {

Mat4 mul(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int c = 0; c < 4; ++c)
        for (int rr = 0; rr < 4; ++rr) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a.m[k * 4 + rr] * b.m[c * 4 + k];
            r.m[c * 4 + rr] = s;
        }
    return r;
}

// ------------------------------------------------------------------ tile backend
class GlTileBackend : public TileGpuBackend {
public:
    struct Slot {
        GLuint vaoT = 0, vboT = 0, vaoW = 0, vboW = 0;
        size_t bytes = 0;
        bool used = false;
    };
    GLuint ebo = 0;
    std::vector<Slot> slots;
    std::vector<uint32_t> freeList;
    size_t bytes = 0;

    uint64_t upload(const TileMesh& m) override {
        uint32_t id;
        if (!freeList.empty()) {
            id = freeList.back();
            freeList.pop_back();
        } else {
            id = uint32_t(slots.size());
            slots.emplace_back();
        }
        Slot& s = slots[id];
        s.used = true;
        glGenVertexArrays(1, &s.vaoT);
        glBindVertexArray(s.vaoT);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
        glGenBuffers(1, &s.vboT);
        glBindBuffer(GL_ARRAY_BUFFER, s.vboT);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(m.terrain.size() * sizeof(TerrainVertex)), m.terrain.data(), GL_STATIC_DRAW);
        const GLsizei st = sizeof(TerrainVertex);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(12));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(24));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, st, reinterpret_cast<void*>(36));
        glEnableVertexAttribArray(4);
        glVertexAttribIPointer(4, 4, GL_UNSIGNED_BYTE, st, reinterpret_cast<void*>(40));
        glEnableVertexAttribArray(5);
        glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(44));
        s.bytes = m.terrain.size() * sizeof(TerrainVertex);
        if (!m.water.empty()) {
            glGenVertexArrays(1, &s.vaoW);
            glBindVertexArray(s.vaoW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
            glGenBuffers(1, &s.vboW);
            glBindBuffer(GL_ARRAY_BUFFER, s.vboW);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(m.water.size() * sizeof(WaterVertex)), m.water.data(), GL_STATIC_DRAW);
            const GLsizei sw = sizeof(WaterVertex);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sw, reinterpret_cast<void*>(0));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sw, reinterpret_cast<void*>(12));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sw, reinterpret_cast<void*>(24));
            glEnableVertexAttribArray(3);
            glVertexAttribIPointer(3, 2, GL_UNSIGNED_BYTE, sw, reinterpret_cast<void*>(28));
            s.bytes += m.water.size() * sizeof(WaterVertex);
        }
        glBindVertexArray(0);
        bytes += s.bytes;
        return uint64_t(id) + 1;
    }
    void release(uint64_t h) override {
        uint32_t id = uint32_t(h - 1);
        if (id >= slots.size() || !slots[id].used) return;
        Slot& s = slots[id];
        if (s.vaoT) glDeleteVertexArrays(1, &s.vaoT);
        if (s.vboT) glDeleteBuffers(1, &s.vboT);
        if (s.vaoW) glDeleteVertexArrays(1, &s.vaoW);
        if (s.vboW) glDeleteBuffers(1, &s.vboW);
        bytes -= s.bytes;
        s = Slot{};
        freeList.push_back(id);
    }
    size_t bytesFor(const TileMesh& m) const override {
        return m.terrain.size() * sizeof(TerrainVertex) + m.water.size() * sizeof(WaterVertex);
    }
    const Slot* slot(uint64_t h) const {
        uint32_t id = uint32_t(h - 1);
        return id < slots.size() && slots[id].used ? &slots[id] : nullptr;
    }
};

TileGpuBackend& Renderer::tileBackend() { return *backend_; }
size_t Renderer::uploadedBytes() const { return backend_ ? backend_->bytes : 0; }

GLuint Renderer::compile(const char* vs, const char* fs, const char* name, std::string* err) {
    std::string head = std::string("#version 330 core\n#define LOG_DEPTH ") + (reversedZ_ ? "0" : "1") + "\n";
    std::string vsrc = head + shaders::kCommon + vs;
    std::string fsrc = head + shaders::kCommon + fs;
    auto one = [&](GLenum type, const std::string& src) -> GLuint {
        GLuint s = glCreateShader(type);
        const char* p = src.c_str();
        glShaderSource(s, 1, &p, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[4096];
            glGetShaderInfoLog(s, sizeof log, nullptr, log);
            if (err) *err = std::string(name) + (type == GL_VERTEX_SHADER ? " VS: " : " FS: ") + log;
            glDeleteShader(s);
            return 0;
        }
        return s;
    };
    GLuint v = one(GL_VERTEX_SHADER, vsrc);
    if (!v) return 0;
    GLuint f = one(GL_FRAGMENT_SHADER, fsrc);
    if (!f) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(p, sizeof log, nullptr, log);
        if (err) *err = std::string(name) + " link: " + log;
        return 0;
    }
    return p;
}

bool Renderer::init(int windowW, int windowH, std::string* err) {
    glRenderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    glVendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    glVersion = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    reversedZ_ = eden_glClipControl != nullptr && (gl::hasExtension("GL_ARB_clip_control") || std::atof(glVersion.c_str()) >= 4.5);
    if (reversedZ_) eden_glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    logC_ = float(2.0 / std::log2(1.0e10 + 1.0));
    progTerrain_ = compile(shaders::kTerrainVS, shaders::kTerrainFS, "terrain", err);
    progWater_ = compile(shaders::kWaterVS, shaders::kWaterFS, "water", err);
    progSky_ = compile(shaders::kSkyVS, shaders::kSkyFS, "sky", err);
    progLine_ = compile(shaders::kLineVS, shaders::kLineFS, "line", err);
    progMesh_ = compile(shaders::kMeshVS, shaders::kMeshFS, "mesh", err);
    if (!progTerrain_ || !progWater_ || !progSky_ || !progLine_ || !progMesh_) return false;
    backend_ = new GlTileBackend();
    const auto& idx = tileIndices();
    indexCount_ = int(idx.size());
    glGenBuffers(1, &ebo_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * sizeof(uint16_t)), idx.data(), GL_STATIC_DRAW);
    backend_->ebo = ebo_;
    glGenVertexArrays(1, &emptyVao_);
    glGenVertexArrays(1, &lineVao_);
    glGenBuffers(1, &lineVbo_);
    glBindVertexArray(lineVao_);
    glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, 16, reinterpret_cast<void*>(12));
    // unit box (base on z = 0) with per-face normals
    {
        const float P[8][3] = {{-0.5f, -0.5f, 0}, {0.5f, -0.5f, 0}, {0.5f, 0.5f, 0}, {-0.5f, 0.5f, 0},
                               {-0.5f, -0.5f, 1}, {0.5f, -0.5f, 1}, {0.5f, 0.5f, 1}, {-0.5f, 0.5f, 1}};
        const int F[6][4] = {{0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}, {4, 5, 6, 7}, {3, 2, 1, 0}};
        const float N[6][3] = {{0, -1, 0}, {1, 0, 0}, {0, 1, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
        std::vector<float> v;
        std::vector<uint16_t> ix;
        for (int f = 0; f < 6; ++f) {
            uint16_t b = uint16_t(v.size() / 6);
            for (int k = 0; k < 4; ++k) {
                v.insert(v.end(), {P[F[f][k]][0], P[F[f][k]][1], P[F[f][k]][2], N[f][0], N[f][1], N[f][2]});
            }
            ix.insert(ix.end(), {b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3)});
        }
        glGenVertexArrays(1, &boxVao_);
        glBindVertexArray(boxVao_);
        glGenBuffers(1, &boxVbo_);
        glBindBuffer(GL_ARRAY_BUFFER, boxVbo_);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(v.size() * sizeof(float)), v.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, reinterpret_cast<void*>(12));
        glGenBuffers(1, &boxEbo_);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, boxEbo_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(ix.size() * sizeof(uint16_t)), ix.data(), GL_STATIC_DRAW);
        glGenBuffers(1, &instVbo_);
        glBindBuffer(GL_ARRAY_BUFFER, instVbo_);
        for (int a = 0; a < 4; ++a) {
            glEnableVertexAttribArray(GLuint(2 + a));
            glVertexAttribPointer(GLuint(2 + a), 4, GL_FLOAT, GL_FALSE, 64, reinterpret_cast<void*>(size_t(a) * 16));
            glVertexAttribDivisor(GLuint(2 + a), 1);
        }
    }
    glBindVertexArray(0);
    glGenQueries(4, queries_);
    resize(windowW, windowH, 1.0f);
    return true;
}

void Renderer::shutdown() {
    delete backend_;
    backend_ = nullptr;
}

void Renderer::createTargets() {
    if (fbo_) {
        glDeleteFramebuffers(1, &fbo_);
        glDeleteTextures(1, &colorTex_);
        glDeleteTextures(1, &depthTex_);
    }
    glGenTextures(1, &colorTex_);
    glBindTexture(GL_TEXTURE_2D, colorTex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, rw_, rh_, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenTextures(1, &depthTex_);
    glBindTexture(GL_TEXTURE_2D, depthTex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, rw_, rh_, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colorTex_, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depthTex_, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::resize(int windowW, int windowH, float renderScale) {
    int nrw = std::max(16, int(windowW * renderScale)), nrh = std::max(16, int(windowH * renderScale));
    ww_ = windowW;
    wh_ = windowH;
    scale_ = renderScale;
    if (nrw == rw_ && nrh == rh_ && fbo_) return;
    rw_ = nrw;
    rh_ = nrh;
    createTargets();
}

void Renderer::setCommon(GLuint p) {
    glUseProgram(p);
    DVec3 cp = view_.cam.position;
    glUniform3f(glGetUniformLocation(p, "uCamPos"), float(cp.x), float(cp.y), float(cp.z));
    glUniform3f(glGetUniformLocation(p, "uSunDir"), float(view_.sunDir.x), float(view_.sunDir.y), float(view_.sunDir.z));
    glUniform1f(glGetUniformLocation(p, "uExposure"), view_.exposure);
    glUniformMatrix4fv(glGetUniformLocation(p, "uViewProj"), 1, GL_FALSE, viewProj_.m);
    glUniform1f(glGetUniformLocation(p, "uLogC"), logC_);
    auto md = [](double v) { return float(v - 4096.0 * std::floor(v / 4096.0)); };
    glUniform3f(glGetUniformLocation(p, "uCamMod"), md(cp.x), md(cp.y), md(cp.z));
}

void Renderer::beginFrame(const View& v) {
    view_ = v;
    drawCalls_ = 0;
    triangles_ = 0;
    fwd_ = normalize(v.cam.forward);
    right_ = normalize(cross(fwd_, v.cam.up));
    up_ = cross(right_, fwd_);
    double f = 1.0 / std::tan(v.cam.fovY * 0.5);
    double a = double(rw_) / double(rh_);
    near_ = 0.1;
    Mat4 view;
    // rows: right, up, -forward
    const DVec3 r = right_, u = up_, b = -fwd_;
    view.m[0] = float(r.x); view.m[4] = float(r.y); view.m[8] = float(r.z);
    view.m[1] = float(u.x); view.m[5] = float(u.y); view.m[9] = float(u.z);
    view.m[2] = float(b.x); view.m[6] = float(b.y); view.m[10] = float(b.z);
    view.m[3] = view.m[7] = view.m[11] = 0; view.m[12] = view.m[13] = view.m[14] = 0; view.m[15] = 1;
    Mat4 proj;
    std::memset(proj.m, 0, sizeof proj.m);
    proj.m[0] = float(f / a);
    proj.m[5] = float(f);
    proj.m[11] = -1.0f;
    if (reversedZ_) {
        proj.m[10] = 0.0f;
        proj.m[14] = float(near_);
    } else {
        double n = near_, fa = 1.0e10;
        proj.m[10] = float(-(fa + n) / (fa - n));
        proj.m[14] = float(-2.0 * fa * n / (fa - n));
    }
    viewProj_ = mul(proj, view);
    // GPU timer: resolve the oldest query, issue a new one
    int qi = queryFrame_ % 4;
    if (queryIssued_[qi]) {
        GLint avail = 0;
        glGetQueryObjectiv(queries_[qi], GL_QUERY_RESULT_AVAILABLE, &avail);
        if (avail) {
            GLuint64 ns = 0;
            glGetQueryObjectui64v(queries_[qi], GL_QUERY_RESULT, &ns);
            times_.gpuMs = double(ns) * 1e-6;
            times_.gpuValid = true;
        }
    }
    glBeginQuery(GL_TIME_ELAPSED, queries_[qi]);
    queryIssued_[qi] = true;

    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, rw_, rh_);
    glClearColor(0, 0, 0, 1);
    glClearDepth(reversedZ_ ? 0.0 : 1.0);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(reversedZ_ ? GL_GREATER : GL_LESS);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
}

void Renderer::drawTerrain(const std::vector<DrawTile>& tiles) {
    setCommon(progTerrain_);
    GLint uOff = glGetUniformLocation(progTerrain_, "uOffset");
    GLint uMask = glGetUniformLocation(progTerrain_, "uMorphMask");
    glUniform1i(glGetUniformLocation(progTerrain_, "uOverlay"), view_.overlay);
    DVec3 hl = view_.highlightPos - view_.cam.position;
    glUniform4f(glGetUniformLocation(progTerrain_, "uHighlight"), float(hl.x), float(hl.y), float(hl.z), float(view_.highlightRadius));
    if (view_.wireframe) glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    // front to back for early depth rejection
    std::vector<std::pair<double, const DrawTile*>> order;
    order.reserve(tiles.size());
    for (auto& t : tiles) order.push_back({length2(t.mesh->boundCenter - view_.cam.position), &t});
    std::sort(order.begin(), order.end(), [](auto& a, auto& b) { return a.first < b.first; });
    for (auto& [d2, t] : order) {
        const GlTileBackend::Slot* s = backend_->slot(t->gpu);
        if (!s) continue;
        DVec3 off = t->mesh->center - view_.cam.position;
        glUniform3f(uOff, float(off.x), float(off.y), float(off.z));
        glUniform1ui(uMask, t->morphMask);
        glBindVertexArray(s->vaoT);
        glDrawElements(GL_TRIANGLES, indexCount_, GL_UNSIGNED_SHORT, nullptr);
        drawCalls_++;
        triangles_ += uint64_t(indexCount_ / 3);
    }
    if (view_.wireframe) glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glBindVertexArray(0);
}

void Renderer::drawSky() {
    setCommon(progSky_);
    double ty = std::tan(view_.cam.fovY * 0.5), tx = ty * double(rw_) / double(rh_);
    glUniform3f(glGetUniformLocation(progSky_, "uFwd"), float(fwd_.x), float(fwd_.y), float(fwd_.z));
    glUniform3f(glGetUniformLocation(progSky_, "uRight"), float(right_.x), float(right_.y), float(right_.z));
    glUniform3f(glGetUniformLocation(progSky_, "uUp"), float(up_.x), float(up_.y), float(up_.z));
    glUniform2f(glGetUniformLocation(progSky_, "uTan"), float(tx), float(ty));
    // the fullscreen triangle sits on the far plane: depth 0 (reversed) or 1; draw only where empty
    glDepthMask(GL_FALSE);
    glDepthFunc(reversedZ_ ? GL_GEQUAL : GL_LEQUAL);
    glBindVertexArray(emptyVao_);
    if (!reversedZ_) {
        // standard depth: put the triangle at z = 1 via the default VS (z = 0) is not on the far plane;
        // emulate with a depth range trick
        glDepthRange(1.0, 1.0);
    }
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (!reversedZ_) glDepthRange(0.0, 1.0);
    drawCalls_++;
    glDepthMask(GL_TRUE);
    glDepthFunc(reversedZ_ ? GL_GREATER : GL_LESS);
}

void Renderer::drawWater(const std::vector<DrawTile>& tiles) {
    setCommon(progWater_);
    GLint uOff = glGetUniformLocation(progWater_, "uOffset");
    GLint uMask = glGetUniformLocation(progWater_, "uMorphMask");
    GeoCoord g = pcpfToGeo(view_.cam.position);
    EnuFrame f = makeEnuFrameAt(view_.cam.position, g.lonDeg);
    glUniform3f(glGetUniformLocation(progWater_, "uEast"), float(f.east.x), float(f.east.y), float(f.east.z));
    glUniform3f(glGetUniformLocation(progWater_, "uNorth"), float(f.north.x), float(f.north.y), float(f.north.z));
    glUniform1f(glGetUniformLocation(progWater_, "uTime"), float(std::fmod(view_.timeSeconds, 3600.0)));
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    for (auto& t : tiles) {
        if (!t.mesh->hasWater) continue;
        const GlTileBackend::Slot* s = backend_->slot(t.gpu);
        if (!s || !s->vaoW) continue;
        DVec3 off = t.mesh->center - view_.cam.position;
        glUniform3f(uOff, float(off.x), float(off.y), float(off.z));
        glUniform1ui(uMask, t.morphMask);
        glBindVertexArray(s->vaoW);
        glDrawElements(GL_TRIANGLES, indexCount_, GL_UNSIGNED_SHORT, nullptr);
        drawCalls_++;
        triangles_ += uint64_t(indexCount_ / 3);
    }
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

void Renderer::drawLines(const std::vector<LineVertex>& verts, bool strip, float width, bool depthTest) {
    if (verts.empty()) return;
    std::vector<float> buf(verts.size() * 4);
    for (size_t i = 0; i < verts.size(); ++i) {
        DVec3 r = verts[i].pos - view_.cam.position;
        buf[i * 4 + 0] = float(r.x);
        buf[i * 4 + 1] = float(r.y);
        buf[i * 4 + 2] = float(r.z);
        std::memcpy(&buf[i * 4 + 3], verts[i].rgba, 4);
    }
    setCommon(progLine_);
    glUniform3f(glGetUniformLocation(progLine_, "uOffset"), 0, 0, 0);
    glBindVertexArray(lineVao_);
    glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(buf.size() * sizeof(float)), buf.data(), GL_STREAM_DRAW);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    if (!depthTest) glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glLineWidth(width);
    glDrawArrays(strip ? GL_LINE_STRIP : GL_LINES, 0, GLsizei(verts.size()));
    drawCalls_++;
    glLineWidth(1.0f);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
}

void Renderer::drawPoints(const std::vector<LineVertex>& verts, bool depthTest) {
    if (verts.empty()) return;
    std::vector<float> buf(verts.size() * 4);
    for (size_t i = 0; i < verts.size(); ++i) {
        DVec3 r = verts[i].pos - view_.cam.position;
        buf[i * 4 + 0] = float(r.x);
        buf[i * 4 + 1] = float(r.y);
        buf[i * 4 + 2] = float(r.z);
        std::memcpy(&buf[i * 4 + 3], verts[i].rgba, 4);
    }
    setCommon(progLine_);
    glUniform3f(glGetUniformLocation(progLine_, "uOffset"), 0, 0, 0);
    glBindVertexArray(lineVao_);
    glBindBuffer(GL_ARRAY_BUFFER, lineVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(buf.size() * sizeof(float)), buf.data(), GL_STREAM_DRAW);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_PROGRAM_POINT_SIZE);
    if (!depthTest) glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDrawArrays(GL_POINTS, 0, GLsizei(verts.size()));
    drawCalls_++;
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
}

void Renderer::drawBoxes(const std::vector<MeshInstance>& inst) {
    if (inst.empty()) return;
    std::vector<float> buf(inst.size() * 16);
    for (size_t i = 0; i < inst.size(); ++i) {
        const MeshInstance& m = inst[i];
        DVec3 r = m.pos - view_.cam.position;
        float* o = &buf[i * 16];
        o[0] = m.basis[0]; o[1] = m.basis[1]; o[2] = m.basis[2]; o[3] = m.color[0];
        o[4] = m.basis[3]; o[5] = m.basis[4]; o[6] = m.basis[5]; o[7] = m.color[1];
        o[8] = m.basis[6]; o[9] = m.basis[7]; o[10] = m.basis[8]; o[11] = m.color[2];
        o[12] = float(r.x); o[13] = float(r.y); o[14] = float(r.z); o[15] = 0;
    }
    setCommon(progMesh_);
    glBindVertexArray(boxVao_);
    glBindBuffer(GL_ARRAY_BUFFER, instVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(buf.size() * sizeof(float)), buf.data(), GL_STREAM_DRAW);
    glDrawElementsInstanced(GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, nullptr, GLsizei(inst.size()));
    drawCalls_++;
    triangles_ += uint64_t(inst.size()) * 12;
    glBindVertexArray(0);
}

void Renderer::endFrame(int windowW, int windowH) {
    glEndQuery(GL_TIME_ELAPSED);
    queryFrame_++;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, rw_, rh_, 0, 0, windowW, windowH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, windowW, windowH);
}

bool Renderer::pick(int windowX, int windowY, DVec3& pcpf) {
    int x = std::clamp(int(windowX * double(rw_) / ww_), 0, rw_ - 1);
    int y = std::clamp(rh_ - 1 - int(windowY * double(rh_) / wh_), 0, rh_ - 1);
    float d = 0;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo_);
    glReadPixels(x, y, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &d);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    double w;
    if (reversedZ_) {
        if (d <= 0.0f) return false;
        w = near_ / double(d);
    } else {
        if (d >= 1.0f) return false;
        w = std::exp2(2.0 * double(d) / logC_) - 1.0;
    }
    double nx = (x + 0.5) / rw_ * 2.0 - 1.0, ny = (y + 0.5) / rh_ * 2.0 - 1.0;
    double ty = std::tan(view_.cam.fovY * 0.5), tx = ty * double(rw_) / double(rh_);
    DVec3 dir = fwd_ + right_ * (nx * tx) + up_ * (ny * ty);  // forward component = 1
    pcpf = view_.cam.position + dir * w;
    return true;
}

bool Renderer::project(const DVec3& pcpf, float& x, float& y) const {
    DVec3 r = pcpf - view_.cam.position;
    double z = dot(r, fwd_);
    if (z <= 1e-3) return false;
    double ty = std::tan(view_.cam.fovY * 0.5), tx = ty * double(ww_) / double(wh_);
    double nx = dot(r, right_) / (z * tx), ny = dot(r, up_) / (z * ty);
    x = float((nx * 0.5 + 0.5) * ww_);
    y = float((0.5 - ny * 0.5) * wh_);
    return true;
}

bool Renderer::screenshot(const std::string& path) {
    std::vector<unsigned char> px(size_t(rw_) * rh_ * 4), flip(size_t(rw_) * rh_ * 3);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo_);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, rw_, rh_, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    for (int y = 0; y < rh_; ++y)
        for (int x = 0; x < rw_; ++x)
            for (int c = 0; c < 3; ++c) flip[(size_t(rh_ - 1 - y) * rw_ + x) * 3 + c] = px[(size_t(y) * rw_ + x) * 4 + c];
    return stbi_write_png(path.c_str(), rw_, rh_, 3, flip.data(), rw_ * 3) != 0;
}

}  // namespace eden
