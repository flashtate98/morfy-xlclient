#include "SXC/Physics/PhysicsWorld.h"

#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2PhysicsSim.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Tempest/C3Vector.h"
#include "SXC/Profiler/Profiler.h"
#include "WoW/Source/WorldClient/World.h"

namespace {
    constexpr uint32_t kSolid = 0x100171;   // the camera's collision mask: terrain, WMOs, doodads with collision meshes
}

namespace SXC::PhysicsWorld {
    void ProbeFloors(CM2Scene* scene) {
        // The world's scene only: a character preview's models stand in a scene of their own, not over the map.
        if (!scene || scene != World::s_m2Scene || !M2Physics::Control().enabled || !M2Physics::Control().floors) {
            return;
        }

        for (CM2Model* model = scene->m_animateList; model; model = model->m_animateNext) {
            std::vector<M2Physics::FloorProbe>* probes = M2Physics::FloorProbes(model);

            if (!probes) {
                continue;
            }

            for (M2Physics::FloorProbe& p : *probes) {
                if (!p.active) {
                    continue;
                }

                const C3Vector start(p.x, p.y, p.top), end(p.x, p.y, p.bottom);
                C3Vector hit;
                float distance = 1.0f;
                p.hit = World::Intersect(start, end, &hit, &distance, kSolid, nullptr) != 0;
                p.floor = p.hit ? hit.z : 0.0f;
            }
        }
    }
}
