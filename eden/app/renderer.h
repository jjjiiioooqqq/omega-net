// OpenGL renderer for the globe: tile meshes, water, atmosphere/sky, overlay lines and instanced
// meshes. All geometry is drawn camera-relative; the view matrix is rotation-only.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "eden/streaming.h"
#include "gl.h"

namespace eden {

struct Mat4 {
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};  // column-major
};
Mat4 mul(const Mat4& a, const Mat4& b);

struct LineVertex {
    DVec3 pos;          // PCPF (double); converted to camera-relative float at draw time
    uint8_t rgba[4];
};

// Instanced lit box/mesh: basis columns (scaled) + camera-independent PCPF position.
struct MeshInstance {
    DVec3 pos;            // PCPF of the instance origin
    float basis[9];       // column-major 3x3 (includes scale), PCPF axes
    float color[3];       // linear-ish albedo (sqrt-encoded like terrain)
};

struct FrameTimes {
    double gpuMs = 0;     // last resolved GPU time (scene)
    bool gpuValid = false;
};

class GlTileBackend;

class Renderer {
public:
    bool init(int windowW, int windowH, std::string* err);
    void shutdown();
    void resize(int windowW, int windowH, float renderScale);
    TileGpuBackend& tileBackend();

    struct View {
        ViewCamera cam;
        DVec3 sunDir{1, 0, 0};
        double timeSeconds = 0;
        float exposure = 1.0f;
        int overlay = 0;
        DVec3 highlightPos{0, 0, 0};
        double highlightRadius = 0;
        bool wireframe = false;
    };
    void beginFrame(const View& v);
    void drawTerrain(const std::vector<DrawTile>& tiles);
    void drawSky();
    void drawWater(const std::vector<DrawTile>& tiles);
    void drawLines(const std::vector<LineVertex>& verts, bool strip, float width, bool depthTest);
    void drawPoints(const std::vector<LineVertex>& verts, bool depthTest);
    void drawBoxes(const std::vector<MeshInstance>& inst);
    void endFrame(int windowW, int windowH);  // blits to the default framebuffer

    // camera-relative position under a window pixel from the depth buffer (false = sky)
    bool pick(int windowX, int windowY, DVec3& pcpf);
    // world -> window pixel (false if behind the camera)
    bool project(const DVec3& pcpf, float& x, float& y) const;
    bool screenshot(const std::string& path);
    FrameTimes times() const { return times_; }
    bool reversedZ() const { return reversedZ_; }
    std::string glRenderer, glVendor, glVersion;
    int renderW() const { return rw_; }
    int renderH() const { return rh_; }
    size_t uploadedBytes() const;
    int drawCalls() const { return drawCalls_; }
    uint64_t triangles() const { return triangles_; }

private:
    GLuint compile(const char* vs, const char* fs, const char* name, std::string* err);
    void createTargets();
    void setCommon(GLuint prog);

    GlTileBackend* backend_ = nullptr;
    GLuint progTerrain_ = 0, progWater_ = 0, progSky_ = 0, progLine_ = 0, progMesh_ = 0;
    GLuint ebo_ = 0, emptyVao_ = 0, lineVao_ = 0, lineVbo_ = 0;
    GLuint boxVao_ = 0, boxVbo_ = 0, boxEbo_ = 0, instVbo_ = 0;
    GLuint fbo_ = 0, colorTex_ = 0, depthTex_ = 0;
    GLuint queries_[4] = {0, 0, 0, 0};
    int queryFrame_ = 0;
    bool queryIssued_[4] = {false, false, false, false};
    int ww_ = 1280, wh_ = 720, rw_ = 1280, rh_ = 720;
    float scale_ = 1.0f;
    bool reversedZ_ = false;
    float logC_ = 0;
    View view_;
    Mat4 viewProj_;
    DVec3 right_, up_, fwd_;
    double near_ = 0.1;
    FrameTimes times_;
    int drawCalls_ = 0;
    uint64_t triangles_ = 0;
    int indexCount_ = 0;
};

}  // namespace eden
