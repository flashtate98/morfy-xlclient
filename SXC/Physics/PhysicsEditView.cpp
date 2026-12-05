#include "SXC/Physics/PhysicsEditView.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Physics.h"
#include "Engine/Source/Model2/M2PhysicsSim.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "SXC/Api/sxc_world.h"
#include "SXC/Models/ModelBones.h"
#include "SXC/Physics/PhysicsEdits.h"
#include "SXC/ThirdParty/imgui/imgui.h"
#include "SXC/Ui/Ui.h"
#include "SXC/Web/Web.h"
#include "SXC/World/World.h"
#include "WoW/Source/WorldClient/World.h"

namespace SXC::WorldApi {
    const sxc_world_api* Api();
}

namespace {
    constexpr int kMaxAttachDepth = 4;

    const CM2Model* g_selected = nullptr;
    int g_bone = -1;
    bool g_marker = false;
    bool g_limits = false;   // the page's "show limits": cones and hinge pins drawn too

    struct Found {
        CM2Model* model;
        float distance;
    };

    bool Player(C3Vector& out) {
        sxc_world_snapshot s{};
        s.struct_size = sizeof(s);
        SXC::WorldApi::Api()->snapshot(&s);

        if (!s.in_world) {
            return false;
        }

        out = C3Vector(s.player_position.x, s.player_position.y, s.player_position.z);
        return true;
    }

    // Posed this scene frame, with bones.
    bool Current(const CM2Model* model) {
        return model && model->m_boneMatrices && model->m_scene && model->m_shared && model->m_shared->m_data &&
            model->m_shared->m_data->m_bones.m_count > 0 && model->m_frameStamp == model->m_scene->m_frameStamp;
    }

    C3Vector BoneAt(const CM2Model* model, uint32_t bone) {
        return model->m_shared->m_data->m_bones[bone].m_pivot * model->m_boneMatrices[bone] * model->m_scene->m_viewInv;
    }

    C3Vector PointOn(const CM2Model* model, uint32_t bone, const float* local) {
        const C3Vector& pivot = model->m_shared->m_data->m_bones[bone].m_pivot;
        return C3Vector(pivot.x + local[0], pivot.y + local[1], pivot.z + local[2]) * model->m_boneMatrices[bone] * model->m_scene->m_viewInv;
    }

    float Distance(const C3Vector& a, const C3Vector& b) {
        const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
        return std::sqrt(x * x + y * y + z * z);
    }

    void Collect(CM2Model* model, int depth, const C3Vector& player, float range, std::vector<Found>& out) {
        if (!model || depth > kMaxAttachDepth) {
            return;
        }

        const bool listed = std::any_of(out.begin(), out.end(), [model](const Found& f) { return f.model == model; });

        if (!listed && Current(model)) {
            const float distance = Distance(BoneAt(model, 0), player);

            if (distance <= range) {
                out.push_back(Found{ model, distance });
            }
        }

        for (CM2Model* child = model->m_attachList; child; child = child->m_attachNext) {
            Collect(child, depth + 1, player, range, out);
        }
    }

    bool Near(float range, std::vector<Found>& found) {
        C3Vector player;
        const CM2Scene* scene = World::s_m2Scene;

        if (!scene || !Player(player)) {
            return false;
        }

        for (CM2Model* model = scene->m_modelList; model; model = model->m_sceneNext) {
            Collect(model, 0, player, range, found);
        }

        std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.distance < b.distance; });
        return true;
    }

    std::string IdOf(const CM2Model* model) {
        char text[24];
        std::snprintf(text, sizeof(text), "%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(model)));
        return text;
    }

    // The model a page names, if it's still in the scene and posed (never a pointer taken on trust).
    CM2Model* ModelById(const std::string& id) {
        const uintptr_t wanted = static_cast<uintptr_t>(std::strtoull(id.c_str(), nullptr, 16));
        std::vector<Found> found;

        if (!wanted || !Near(1e9f, found)) {
            return nullptr;
        }

        for (const Found& f : found) {
            if (reinterpret_cast<uintptr_t>(f.model) == wanted) {
                return f.model;
            }
        }

        return nullptr;
    }

    const char* NameOf(const CM2Model* model) {
        return model->m_shared->m_fileNameWithoutPath ? model->m_shared->m_fileNameWithoutPath : model->m_shared->m_fileName;
    }

    const char* SourceOf(const CM2Shared* shared) {
        return !shared->m_sxcPhysics ? "none" : SXC::PhysicsEdits::IsOurs(shared) ? "editor" : "file";
    }

    std::string Vector(const C3Vector& v) {
        return "[" + SXC::Web::Number(v.x) + "," + SXC::Web::Number(v.y) + "," + SXC::Web::Number(v.z) + "]";
    }

    // --- readouts and commands -----------------------------------------------------------------------------------------------

    std::string ModelsReadout(const std::string& arg) {
        const float range = arg.empty() ? 30.0f : std::max(1.0f, static_cast<float>(std::atof(arg.c_str())));
        std::vector<Found> found;

        if (!Near(range, found)) {
            return "{\"inWorld\":false,\"models\":[]}";
        }

        std::string out = "{\"inWorld\":true,\"selected\":{\"model\":" + SXC::Web::Quote(g_selected ? IdOf(g_selected) : "") +
                          ",\"bone\":" + std::to_string(g_bone) + "},\"models\":[";
        const size_t count = std::min<size_t>(found.size(), 80);

        for (size_t i = 0; i < count; i++) {
            const CM2Model* m = found[i].model;
            out += i ? "," : "";
            out += "{\"id\":" + SXC::Web::Quote(IdOf(m)) + ",\"name\":" + SXC::Web::Quote(NameOf(m)) +
                   ",\"key\":" + SXC::Web::Quote(SXC::PhysicsEdits::ModelKey(m->m_shared->m_fileName)) +
                   ",\"distance\":" + SXC::Web::Number(found[i].distance) + ",\"bones\":" + std::to_string(m->m_shared->m_data->m_bones.m_count) +
                   ",\"physics\":" + SXC::Web::Quote(SourceOf(m->m_shared)) + "}";
        }

        return out + "]}";
    }

    std::string ModelReadout(const std::string& arg) {
        CM2Model* model = ModelById(arg);

        if (!model) {
            return "{\"error\":\"the model is gone (out of range, or unloaded)\"}";
        }

        const CM2Shared* shared = model->m_shared;
        const M2Data* data = shared->m_data;
        std::string out = "{\"id\":" + SXC::Web::Quote(IdOf(model)) + ",\"name\":" + SXC::Web::Quote(NameOf(model)) +
                          ",\"path\":" + SXC::Web::Quote(shared->m_fileName ? shared->m_fileName : "") +
                          ",\"key\":" + SXC::Web::Quote(SXC::PhysicsEdits::ModelKey(shared->m_fileName)) +
                          ",\"physics\":" + SXC::Web::Quote(SourceOf(shared));

        M2Physics::Stats stats{};

        if (M2Physics::StatsOf(model, stats)) {
            out += ",\"simulated\":{\"outOfRange\":" + std::string(stats.outOfRange ? "true" : "false") +
                   ",\"carried\":" + std::to_string(stats.carried) + ",\"unwritten\":" + std::to_string(stats.unwritten) + "}";
        }

        // Bones added to the model (SXC::ModelBones): how many, how many taken, rows waiting for the model to load again.
        SXC::ModelBones::Status added;
        const bool hasAdded = SXC::ModelBones::StatusOf(shared, added);
        out += ",\"added\":{\"loaded\":" + std::string(hasAdded ? "true" : "false") + ",\"original\":" + std::to_string(added.original) +
               ",\"total\":" + std::to_string(added.total) + ",\"used\":" + std::to_string(added.used) + ",\"waiting\":" + std::to_string(added.waiting) + "}";

        std::vector<SXC::ModelBones::Geoset> geosets;
        SXC::ModelBones::GeosetsOf(shared, geosets);
        out += ",\"geosets\":[";
        for (size_t i = 0; i < geosets.size(); i++) {
            out += (i ? "," : "") + std::string("{\"id\":") + std::to_string(geosets[i].id) + ",\"vertices\":" + std::to_string(geosets[i].vertices) + "}";
        }
        out += "]";

        out += ",\"bones\":[";

        for (uint32_t i = 0; i < data->m_bones.m_count; i++) {
            const M2CompBone& b = data->m_bones[i];
            out += i ? "," : "";
            out += "{\"index\":" + std::to_string(i) + ",\"parent\":" + std::to_string(b.m_parentIndex < data->m_bones.m_count ? static_cast<int>(b.m_parentIndex) : -1) +
                   ",\"keyBone\":" + std::to_string(static_cast<int32_t>(b.m_boneId)) + ",\"flags\":" + std::to_string(b.m_flags) +
                   ",\"animated\":" + (SXC::PhysicsEdits::Animated(shared, i) ? "true" : "false") +
                   ",\"vertices\":" + std::to_string(SXC::PhysicsEdits::VerticesOn(shared, i)) +
                   ",\"added\":" + (i >= added.original ? "true" : "false") + ",\"row\":" + std::to_string(SXC::ModelBones::RowOf(shared, i)) +
                   ",\"pivot\":" + Vector(b.m_pivot) + ",\"at\":" + Vector(BoneAt(model, i)) + "}";
        }

        return out + "]}";
    }

    // A model's islands (connected pieces of mesh), biggest first: where they are and which bone holds most of each.
    std::string IslandsReadout(const std::string& arg) {
        CM2Model* model = ModelById(arg);

        if (!model) {
            return "{\"error\":\"the model is gone (out of range, or unloaded)\"}";
        }

        std::vector<SXC::ModelBones::Island> islands;
        SXC::ModelBones::IslandsOf(model->m_shared, islands);
        std::string out = "{\"islands\":[";
        const size_t count = std::min<size_t>(islands.size(), 100);

        for (size_t i = 0; i < count; i++) {
            const SXC::ModelBones::Island& is = islands[i];
            out += (i ? "," : "") + std::string("{\"vertices\":") + std::to_string(is.vertices) + ",\"bone\":" + std::to_string(is.bone) +
                   ",\"geoset\":" + std::to_string(is.geoset) + ",\"centre\":" + Vector(C3Vector(is.centre[0], is.centre[1], is.centre[2])) +
                   ",\"top\":" + Vector(C3Vector(is.top[0], is.top[1], is.top[2])) + "}";
        }

        return out + "],\"count\":" + std::to_string(islands.size()) + "}";
    }

    // "model:bone" selects (the bone marked in the world, the overlay hidden too); "" clears.
    std::string SelectCommand(const std::string& arg) {
        if (arg.empty()) {
            g_marker = false;
            return "{\"ok\":true}";
        }

        const size_t colon = arg.find(':');
        CM2Model* model = ModelById(arg.substr(0, colon));

        if (!model) {
            return "{\"error\":\"the model is gone (out of range, or unloaded)\"}";
        }

        g_selected = model;
        g_bone = colon == std::string::npos ? -1 : std::atoi(arg.c_str() + colon + 1);
        g_marker = true;
        return "{\"ok\":true}";
    }

    // "model:bone": a fitted body and its joint (two rows).
    std::string AddCommand(const std::string& arg) {
        const size_t colon = arg.find(':');
        CM2Model* model = colon == std::string::npos ? nullptr : ModelById(arg.substr(0, colon));

        if (!model) {
            return "{\"error\":\"the model is gone (out of range, or unloaded)\"}";
        }

        std::string error;
        const uint32_t id = SXC::PhysicsEdits::AddBody(model, static_cast<uint32_t>(std::atoi(arg.c_str() + colon + 1)), error);
        return id ? "{\"body\":" + std::to_string(id) + "}" : "{\"error\":" + SXC::Web::Quote(error) + "}";
    }

    // "limits=1" / "limits=0": the joints' limits drawn too.
    std::string ShowCommand(const std::string& arg) {
        if (arg.rfind("limits=", 0) == 0) {
            g_limits = arg.size() > 7 && arg[7] == '1';
        }

        return "{\"ok\":true,\"limits\":" + std::string(g_limits ? "true" : "false") + "}";
    }

    // "model:body": the body's shape fitted again to its bone.
    std::string RefitCommand(const std::string& arg) {
        const size_t colon = arg.find(':');
        CM2Model* model = colon == std::string::npos ? nullptr : ModelById(arg.substr(0, colon));

        if (!model) {
            return "{\"error\":\"the model is gone (out of range, or unloaded)\"}";
        }

        std::string error;
        return SXC::PhysicsEdits::Refit(model, static_cast<uint32_t>(std::atoi(arg.c_str() + colon + 1)), error)
            ? "{\"ok\":true}" : "{\"error\":" + SXC::Web::Quote(error) + "}";
    }

    // --- the marker over the world -----------------------------------------------------------------------------------------

    bool ToScreen(const C3Vector& p, ImVec2& out) {
        float x, y;

        if (!SXC::WorldApi::ToWindow(p.x, p.y, p.z, x, y)) {
            return false;
        }

        const ImVec2 size = ImGui::GetMainViewport()->Size;
        out = ImVec2(x * size.x, y * size.y);
        return true;
    }

    bool MarkerActive() {
        if (!g_marker || !g_selected) {
            return false;
        }

        if (!ModelById(IdOf(g_selected))) {
            g_marker = false;
            return false;
        }

        return true;
    }

    // A model-space point on a bone, in the world (the bone's pose this frame, the simulation's written over it).
    C3Vector ModelPoint(const CM2Model* model, uint32_t bone, float x, float y, float z) {
        return C3Vector(x, y, z) * model->m_boneMatrices[bone] * model->m_scene->m_viewInv;
    }

    // A model-space direction on a bone, in the world (unit length).
    C3Vector ModelDirection(const CM2Model* model, uint32_t bone, const float* from, const float* dir) {
        const C3Vector a = ModelPoint(model, bone, from[0], from[1], from[2]);
        const C3Vector b = ModelPoint(model, bone, from[0] + dir[0], from[1] + dir[1], from[2] + dir[2]);
        C3Vector d(b.x - a.x, b.y - a.y, b.z - a.z);
        const float l = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        return l > 1e-6f ? C3Vector(d.x / l, d.y / l, d.z / l) : C3Vector(0.0f, 0.0f, -1.0f);
    }

    // Where a body's shape sits (its first shape's middle; its position without one), in the world.
    C3Vector BodyCentre(const CM2Model* model, const M2Physics::Data& d, const M2Physics::Body& body) {
        float p[3] = { body.position[0], body.position[1], body.position[2] };

        if (body.shapeCount) {
            const M2Physics::Shape& s = d.shapes[body.firstShape];

            if (s.type == M2Physics::ShapeCapsule) {
                const M2Physics::Capsule& c = d.capsules[s.index];
                for (int k = 0; k < 3; k++) p[k] += (c.a[k] + c.b[k]) * 0.5f;
            } else if (s.type == M2Physics::ShapeSphere) {
                for (int k = 0; k < 3; k++) p[k] += d.spheres[s.index].center[k];
            } else if (s.type == M2Physics::ShapeBox) {
                for (int k = 0; k < 3; k++) p[k] += d.boxes[s.index].frame.origin[k];
            }
        }

        return ModelPoint(model, body.bone, p[0], p[1], p[2]);
    }

    // Each joint: its anchor (a dot) with lines to the two bodies it ties (grey to the side it hangs from, orange to the
    // hanging one), red between its two ends when they've come apart. With the limits: a shoulder's cone as a ring around
    // its axis, a hinge's pin as a line. The selected bone's joints brighter.
    void DrawJoints(ImDrawList* draw, const M2Physics::Data& d) {
        const uint32_t boneCount = g_selected->m_shared->m_data->m_bones.m_count;

        for (const M2Physics::Joint& j : d.joints) {
            if (j.bodyA >= d.bodies.size() || j.bodyB >= d.bodies.size()) continue;
            const M2Physics::Body& a = d.bodies[j.bodyA];
            const M2Physics::Body& b = d.bodies[j.bodyB];
            if (a.bone >= boneCount || b.bone >= boneCount) continue;

            const M2Physics::Frame* fa = nullptr;
            const M2Physics::Frame* fb = nullptr;
            M2Physics::Frame pa, pb;
            float cone = 0.0f;

            switch (j.type) {
                case M2Physics::JointShoulder: fa = &d.shoulders[j.index].a; fb = &d.shoulders[j.index].b; cone = d.shoulders[j.index].cone; break;
                case M2Physics::JointRevolute: fa = &d.revolutes[j.index].a; fb = &d.revolutes[j.index].b; break;
                case M2Physics::JointWeld: fa = &d.welds[j.index].a; fb = &d.welds[j.index].b; break;
                case M2Physics::JointSpherical:
                    std::copy(d.sphericals[j.index].anchorA, d.sphericals[j.index].anchorA + 3, pa.origin);
                    std::copy(d.sphericals[j.index].anchorB, d.sphericals[j.index].anchorB + 3, pb.origin);
                    fa = &pa; fb = &pb;
                    break;
                default: continue;
            }

            const float atA[3] = { a.position[0] + fa->origin[0], a.position[1] + fa->origin[1], a.position[2] + fa->origin[2] };
            const float atB[3] = { b.position[0] + fb->origin[0], b.position[1] + fb->origin[1], b.position[2] + fb->origin[2] };
            const C3Vector endA = ModelPoint(g_selected, a.bone, atA[0], atA[1], atA[2]);
            const C3Vector endB = ModelPoint(g_selected, b.bone, atB[0], atB[1], atB[2]);
            const bool chosen = static_cast<int>(b.bone) == g_bone;
            const int alpha = chosen ? 255 : 150;
            ImVec2 sa, sb, s;

            if (!ToScreen(endB, sb)) continue;

            if (ToScreen(BodyCentre(g_selected, d, a), s)) draw->AddLine(sb, s, IM_COL32(170, 170, 180, alpha), 1.5f);
            if (ToScreen(BodyCentre(g_selected, d, b), s)) draw->AddLine(sb, s, IM_COL32(255, 160, 90, alpha), 1.5f);

            if (ToScreen(endA, sa) && Distance(endA, endB) > 0.02f) {
                draw->AddLine(sa, sb, IM_COL32(255, 60, 60, 255), 2.5f);
            }

            draw->AddCircleFilled(sb, chosen ? 6.0f : 4.5f, IM_COL32(255, 230, 60, alpha));
            draw->AddCircle(sb, chosen ? 7.0f : 5.5f, IM_COL32(0, 0, 0, alpha), 0, 1.0f);

            if (!g_limits) continue;

            // The axis on the side it hangs from (the limits are measured against that side).
            const C3Vector z = ModelDirection(g_selected, a.bone, atA, fa->axes + 6);
            const float length = std::max(0.15f, Distance(endB, BodyCentre(g_selected, d, b)));

            if (j.type == M2Physics::JointShoulder) {
                const C3Vector x = ModelDirection(g_selected, a.bone, atA, fa->axes);
                const C3Vector y(z.y * x.z - z.z * x.y, z.z * x.x - z.x * x.z, z.x * x.y - z.y * x.x);
                const float c = std::min(170.0f, std::max(10.0f, cone)) * 3.14159265f / 180.0f;
                ImVec2 previous;
                bool havePrevious = false;

                for (int k = 0; k <= 32; k++) {
                    const float t = k * 2.0f * 3.14159265f / 32.0f;
                    const float r = std::sin(c) * length, h = std::cos(c) * length;
                    const C3Vector p(endB.x + z.x * h + (x.x * std::cos(t) + y.x * std::sin(t)) * r,
                                     endB.y + z.y * h + (x.y * std::cos(t) + y.y * std::sin(t)) * r,
                                     endB.z + z.z * h + (x.z * std::cos(t) + y.z * std::sin(t)) * r);
                    ImVec2 q;

                    if (!ToScreen(p, q)) { havePrevious = false; continue; }
                    if (havePrevious) draw->AddLine(previous, q, IM_COL32(120, 255, 160, alpha), 1.5f);
                    if (k % 8 == 0) draw->AddLine(sb, q, IM_COL32(120, 255, 160, alpha / 2), 1.0f);
                    previous = q;
                    havePrevious = true;
                }
            } else if (j.type == M2Physics::JointRevolute) {
                const C3Vector p(endB.x - z.x * 0.25f, endB.y - z.y * 0.25f, endB.z - z.z * 0.25f);
                const C3Vector q(endB.x + z.x * 0.25f, endB.y + z.y * 0.25f, endB.z + z.z * 0.25f);
                ImVec2 sp, sq;

                if (ToScreen(p, sp) && ToScreen(q, sq)) draw->AddLine(sp, sq, IM_COL32(120, 255, 160, alpha), 3.0f);
            }
        }
    }

    // The selected model's bones (dots, lines to their parents), the selected bone yellow, the bodies' shapes as their axes.
    void DrawMarker(void*) {
        if (!Current(g_selected)) {
            return;
        }

        ImDrawList* draw = ImGui::GetBackgroundDrawList(ImGui::GetMainViewport());
        const M2Data* data = g_selected->m_shared->m_data;

        for (uint32_t i = 0; i < data->m_bones.m_count; i++) {
            ImVec2 p, q;

            if (!ToScreen(BoneAt(g_selected, i), p)) {
                continue;
            }

            const uint16_t parent = data->m_bones[i].m_parentIndex;

            if (parent < data->m_bones.m_count && ToScreen(BoneAt(g_selected, parent), q)) {
                draw->AddLine(q, p, IM_COL32(150, 150, 160, 120), 1.0f);
            }

            const bool chosen = static_cast<int>(i) == g_bone;
            draw->AddCircleFilled(p, chosen ? 6.0f : 3.0f, chosen ? IM_COL32(255, 230, 60, 255) : IM_COL32(200, 200, 210, 170));

            if (chosen) {
                char text[12];
                std::snprintf(text, sizeof(text), "%u", i);
                draw->AddText(ImVec2(p.x + 8.0f, p.y - 7.0f), IM_COL32(255, 230, 60, 255), text);
            }
        }

        // The selected bone's vertices, by weight (yellow all of it, red a little): what an added bone takes, or what a
        // file's bone moves. Read again twice a second (rules change live).
        if (g_bone >= 0 && static_cast<uint32_t>(g_bone) < data->m_bones.m_count) {
            static const CM2Model* s_for = nullptr;
            static int s_bone = -1;
            static uint32_t s_time = 0;
            static std::vector<float> s_points;
            const uint32_t now = static_cast<uint32_t>(ImGui::GetTime() * 1000.0);

            if (s_for != g_selected || s_bone != g_bone || now - s_time > 500) {
                s_for = g_selected;
                s_bone = g_bone;
                s_time = now;
                SXC::ModelBones::WeightsOf(g_selected->m_shared, static_cast<uint32_t>(g_bone), s_points);
            }

            const size_t step = std::max<size_t>(1, s_points.size() / 4 / 4000);

            for (size_t i = 0; i + 3 < s_points.size(); i += 4 * step) {
                const C3Vector p = ModelPoint(g_selected, static_cast<uint32_t>(g_bone), s_points[i], s_points[i + 1], s_points[i + 2]);
                ImVec2 q;

                if (ToScreen(p, q)) {
                    const float w = s_points[i + 3];
                    draw->AddCircleFilled(q, 2.0f, IM_COL32(255, static_cast<int>(60 + 170 * w), 40, static_cast<int>(90 + 165 * w)));
                }
            }
        }

        const std::shared_ptr<const M2Physics::Data> physics = g_selected->m_shared->m_sxcPhysics;

        if (!physics) {
            return;
        }

        DrawJoints(draw, *physics);

        for (const M2Physics::Body& body : physics->bodies) {
            for (uint32_t k = 0; k < body.shapeCount; k++) {
                const M2Physics::Shape& s = physics->shapes[body.firstShape + k];

                if (s.type != M2Physics::ShapeCapsule || body.bone >= data->m_bones.m_count) {
                    continue;
                }

                const M2Physics::Capsule& c = physics->capsules[s.index];
                ImVec2 a, b;

                if (ToScreen(PointOn(g_selected, body.bone, c.a), a) && ToScreen(PointOn(g_selected, body.bone, c.b), b)) {
                    // As the Physics panel: simulated orange, following blue.
                    const ImU32 colour = body.type == M2Physics::BodyDynamic ? IM_COL32(255, 160, 90, 230) : IM_COL32(120, 220, 255, 230);
                    draw->AddLine(a, b, colour, 3.0f);
                }
            }
        }
    }
}

namespace SXC::PhysicsEditView {
    void Register() {
        SXC::Web::AddReadout("physics.models", "Models with bones near the player (arg: the range in yd, 30), nearest first, and "
                                               "where their physics comes from (none, file, editor).", ModelsReadout);
        SXC::Web::AddReadout("physics.model", "A model's bones (arg: its id): parent, key bone, flags, animated, vertices on it, "
                                              "pivot, where it is now.", ModelReadout);
        SXC::Web::AddCommand("physics.select", "Select a model's bone (arg: \"id:bone\"; \"\" clears): marked in the world.", SelectCommand);
        SXC::Web::AddCommand("physics.add", "A body fitted to a bone, and its joint (arg: \"id:bone\"): two rows.", AddCommand);
        SXC::Web::AddCommand("physics.refit", "Fit a body's shape again to its bone (arg: \"id:body\").", RefitCommand);
        SXC::Web::AddCommand("physics.show", "Draw the joints' limits too (arg: \"limits=1\" or \"limits=0\").", ShowCommand);
        SXC::Web::AddReadout("physics.islands", "A model's islands - connected pieces of mesh, welded by position (arg: its id), "
                                                "biggest first.", IslandsReadout);
        SXC::Ui::AddMarkers(MarkerActive, DrawMarker);
    }
}
