#include "SXC/Ui/OcclusionView.h"

namespace {
    bool s_on = false;
    std::vector<SXC::OcclusionView::Segment> s_segments[2];
    std::vector<SXC::OcclusionView::Culled> s_culled[2];
    int s_writing = 0;   // the frame being recorded; the other is the last finished one
    constexpr size_t kMax = 200000;
}

namespace SXC::OcclusionView {
    bool Recording() { return s_on; }

    void SetRecording(bool on) {
        s_on = on;

        if (!on) {
            for (int i = 0; i < 2; i++) {
                s_segments[i].clear();
                s_culled[i].clear();
            }
        }
    }

    void BeginFrame() {
        if (!s_on) {
            return;
        }

        s_writing ^= 1;
        s_segments[s_writing].clear();
        s_culled[s_writing].clear();
    }

    void AddSegment(const C3Vector& a, const C3Vector& b, Kind kind, bool raised) {
        if (s_on && s_segments[s_writing].size() < kMax) {
            s_segments[s_writing].push_back(Segment{ a, b, kind, raised });
        }
    }

    void AddCulled(const C3Vector& centre, float radius, bool box) {
        if (s_on && s_culled[s_writing].size() < kMax) {
            s_culled[s_writing].push_back(Culled{ centre, radius, box });
        }
    }

    const std::vector<Segment>& Segments() { return s_segments[s_writing ^ 1]; }
    const std::vector<Culled>& CulledThings() { return s_culled[s_writing ^ 1]; }
}
