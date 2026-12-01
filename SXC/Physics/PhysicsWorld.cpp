#include "SXC/Physics/PhysicsWorld.h"

#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2PhysicsSim.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Tempest/C3Vector.h"
#include "Engine/Source/Tempest/CAaBox.h"
#include "Engine/Source/Tempest/CFacet.h"
#include "WoW/Source/WorldClient/World.h"

namespace {
    constexpr uint32_t kSolid = 0x100111;   // the player's collision query (CMovement_C::GetFacetQueryFlags)
    const CM2Model* s_ignored = nullptr;    // main thread only
}

namespace SXC::PhysicsWorld {
    const CM2Model* IgnoredModel() {
        return s_ignored;
    }

    void GatherWorld(CM2Scene* scene) {
        // The world's scene only: a character preview's models stand in a scene of their own, not over the map.
        if (!scene || scene != World::s_m2Scene || !M2Physics::Control().enabled || !M2Physics::Control().floors) {
            return;
        }

        static World::FacetData facets;

        for (CM2Model* model = scene->m_animateList; model; model = model->m_animateNext) {
            M2Physics::WorldQuery* query = M2Physics::WorldQueryOf(model);

            if (!query || !query->wanted) {
                continue;
            }

            CAaBox box;
            box.b = C3Vector(query->lo[0], query->lo[1], query->lo[2]);
            box.t = C3Vector(query->hi[0], query->hi[1], query->hi[2]);
            s_ignored = model;
            query->triangles.clear();

            if (World::GetFacets(&box, &facets, kSolid, nullptr)) {
                query->triangles.reserve(facets.facets.Count());

                for (uint32_t i = 0; i < static_cast<uint32_t>(facets.facets.Count()); ++i) {
                    const CFacet& f = facets.facets[i];
                    M2Physics::WorldTriangle t;

                    for (int k = 0; k < 3; ++k) {
                        t.v[k * 3 + 0] = f.v[k].x;
                        t.v[k * 3 + 1] = f.v[k].y;
                        t.v[k * 3 + 2] = f.v[k].z;
                    }

                    t.n[0] = f.plane.n.x;
                    t.n[1] = f.plane.n.y;
                    t.n[2] = f.plane.n.z;
                    query->triangles.push_back(t);
                }
            }

            s_ignored = nullptr;
            query->wanted = false;
            query->ready = true;
        }
    }
}
