// Concept-atlas trace: rasters traced from the owner's illustrated world map
// (tools/trace_concept_atlas.py, reference/eden_concept_atlas.webp).
//
// The atlas bake uses them only as priors: land/ocean, biome family, relief strength and region.
// Heights, depths, rivers and everything downstream are generated, never read from map pixels.
// Rasters are equirectangular: row 0 = 90 N, column 0 = 180 W.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace eden {

enum TraceClass : uint8_t {
    kTraceOcean = 0,
    kTraceBluegreen,
    kTraceCrimson,
    kTraceMarsh,
    kTraceDesert,
    kTraceVolcanic,
    kTraceHighland,
    kTraceFrost,
    kTraceClassCount
};
const char* traceClassName(int c);

struct ConceptTrace {
    int w = 0, h = 0;
    std::vector<uint8_t> landness, cls, relief, region;
    // Smoothed climate priors built from the class raster (land texels only; NaN-free).
    std::vector<float> landWeight;  // 0..1 share of land in the smoothing window
    std::vector<float> priorTemp;   // sea-level annual mean target (C)
    std::vector<float> priorMoist;  // 0..1
    std::vector<float> priorVolc;   // 0..1
    uint64_t hash = 0;              // over the decoded rasters

    bool valid() const { return w > 0 && h > 0; }
    double landnessAt(double latDeg, double lonDeg) const;  // bilinear 0..1
    double reliefAt(double latDeg, double lonDeg) const;    // bilinear 0..1
    int classAt(double latDeg, double lonDeg) const;        // nearest texel
    // Region of the nearest land texel within `radius` texels (0 if none).
    int regionNear(double latDeg, double lonDeg, int radius = 4) const;
    // Bilinear priors: land weight, temperature, moisture, volcanic.
    void priors(double latDeg, double lonDeg, double& landW, double& temp, double& moist, double& volc) const;
};

bool loadConceptTrace(const std::string& dir, ConceptTrace& out, std::string* err);
// Hash of the raster files' bytes (same value as ConceptTrace::hash); ok=false if any is missing.
uint64_t hashTraceFiles(const std::string& dir, bool* ok);

}  // namespace eden
