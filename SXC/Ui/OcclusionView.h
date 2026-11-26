#pragma once

#include <cstdint>
#include <vector>
#include "Engine/Source/Tempest/C3Vector.h"

// What 3.3.5's occlusion did this frame, recorded for the Ray panel's Occlusion section (kb: modern-wmos): the edges
// that fed the clip buffer (each terrain chunk's far edge rows, the occluder lines: antiportals' top edges and the world
// occluders) in world space, whether a segment raised the buffer, and what the buffer then culled. Recording only while
// the view is on (CWorldOcclusion asks Recording()).
namespace SXC::OcclusionView {
    enum Kind : uint8_t { kTerrain = 0, kTerrainHoles = 1, kOccluder = 2 };

    struct Segment {
        C3Vector a, b;
        Kind kind;
        bool raised;   // set a column's height (it hides what's behind)
    };

    struct Culled {
        C3Vector centre;
        float radius;   // a sphere's; a box's half diagonal
        bool box;
    };

    bool Recording();
    void SetRecording(bool on);
    void BeginFrame();
    void AddSegment(const C3Vector& a, const C3Vector& b, Kind kind, bool raised);
    void AddCulled(const C3Vector& centre, float radius, bool box);

    // The last finished frame's.
    const std::vector<Segment>& Segments();
    const std::vector<Culled>& CulledThings();
}
