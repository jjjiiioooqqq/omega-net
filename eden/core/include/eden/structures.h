// Interface between the world sampler and the settlement/structure layer.
#pragma once
#include "eden/sampler.h"

namespace eden {

struct StructureHit {
    int32_t settlementId = -1;
    uint64_t structureId = 0;
    StructureKind kind = StructureKind::None;
    double surfaceElevation = 0;  // graded surface (road deck, pad, plaza) in metres
    double blend = 0;             // 0..1 weight applied to the graded surface
    Material material = Material::Concrete;
    bool marine = false;          // intentional water structure (pier, dock, bridge deck)
    bool aboveGround = false;     // bridge/pier deck: does not modify terrain, structure only
};

class SettlementIndex {
public:
    virtual ~SettlementIndex() = default;
    // Settlement whose footprint contains dir (-1 if none). Cheap; valid at any level of detail.
    virtual int32_t membership(const DVec3& dir) const = 0;
    // Structure grading and IDs at dir, given the natural terrain elevation there.
    virtual bool query(const DVec3& dir, double naturalElevation, double minWavelength, StructureHit& hit) const = 0;
};

}  // namespace eden
