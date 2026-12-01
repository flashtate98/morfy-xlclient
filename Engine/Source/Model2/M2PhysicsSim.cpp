#include "Engine/Source/Model2/M2PhysicsSim.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Physics.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "SXC/Grass/Grass.h"  // our wind (the grass's wind grid)

// Not in the original: SXC (kb: item-physics). XPBD after Mueller et al., "Detailed Rigid Body Simulation with Extended
// Position Based Dynamics" (2020): small substeps, one pass over the constraints each, velocities from the positions.
// Inertia is taken as a sphere's about the centre of mass (parallel-axis from each shape): enough for swinging parts.

namespace {
using namespace M2Physics;

constexpr float kPi = 3.14159265f;
constexpr float kDegrees = kPi / 180.0f;
constexpr float kGravity = 10.73f;          // 9.81 m/s in yd/s
constexpr float kMaxGap = 0.5f;             // s: a longer gap (out of view, a hitch) starts again from the pose
constexpr float kTeleport = 5.0f;           // yd an anchor may move in one frame before the simulation starts again
constexpr uint32_t kMaxSubsteps = 8;

struct V {
    float x = 0, y = 0, z = 0;
    V() = default;
    V(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
};
V operator+(V a, V b) { return V(a.x + b.x, a.y + b.y, a.z + b.z); }
V operator-(V a, V b) { return V(a.x - b.x, a.y - b.y, a.z - b.z); }
V operator*(V a, float s) { return V(a.x * s, a.y * s, a.z * s); }
float Dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V Cross(V a, V b) { return V(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
float Length(V a) { return std::sqrt(Dot(a, a)); }
V Normal(V a) { const float l = Length(a); return l > 1e-12f ? a * (1.0f / l) : V(0, 0, 0); }
V Of(const float* f) { return V(f[0], f[1], f[2]); }

struct Q {
    float x = 0, y = 0, z = 0, w = 1;
    Q() = default;
    Q(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}
};
Q operator*(Q a, Q b) {
    return Q(a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
             a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
             a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z);
}
Q Conj(Q q) { return Q(-q.x, -q.y, -q.z, q.w); }
Q Norm(Q q) {
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 1e-12f ? Q(q.x / l, q.y / l, q.z / l, q.w / l) : Q();
}
V Rotate(Q q, V v) {
    const V u(q.x, q.y, q.z);
    const V t = Cross(u, v) * 2.0f;
    return v + t * q.w + Cross(u, t);
}
// Turned by the world-space rotation vector `phi` (small): q + 1/2 [phi, 0] q.
Q Turn(Q q, V phi) {
    const Q d = Q(phi.x, phi.y, phi.z, 0.0f) * q;
    return Norm(Q(q.x + 0.5f * d.x, q.y + 0.5f * d.y, q.z + 0.5f * d.z, q.w + 0.5f * d.w));
}
// The rotation vector (axis x angle) of q.
V AxisAngle(Q q) {
    if (q.w < 0.0f) q = Q(-q.x, -q.y, -q.z, -q.w);
    const V u(q.x, q.y, q.z);
    const float s = Length(u);
    if (s < 1e-7f) return u * 2.0f;
    return u * (2.0f * std::atan2(s, q.w) / s);
}
// The rotation whose rows (row-vector convention: world = local * R) are r0, r1, r2: the images of x, y and z.
Q FromRows(V r0, V r1, V r2) {
    // As a column matrix M = R transposed: M[i][j] = row j, component i.
    const float m00 = r0.x, m01 = r1.x, m02 = r2.x;
    const float m10 = r0.y, m11 = r1.y, m12 = r2.y;
    const float m20 = r0.z, m21 = r1.z, m22 = r2.z;
    const float trace = m00 + m11 + m22;
    Q q;
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q = Q((m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s);
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q = Q(0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s);
    } else if (m11 > m22) {
        const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q = Q((m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s);
    } else {
        const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q = Q((m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s);
    }
    return Norm(q);
}
Q Nlerp(Q a, Q b, float t) {
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f) b = Q(-b.x, -b.y, -b.z, -b.w);
    return Norm(Q(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t));
}

// A joint frame: its orientation in the body (from the file's axes) and its origin from the body's centre of mass.
struct LocalFrame {
    Q rotation;
    V axisX, axisZ;     // unit, body-local (model axes)
    V origin;           // body-local, world units (x the model's scale), from the centre of mass
};

struct SimBody {
    bool dynamic = false;
    uint16_t bone = 0;
    V restPosition;     // the body's position (model space)
    V centre;           // its centre of mass from restPosition (model units)
    float scale = 1.0f;
    float invMass = 0.0f, invInertia = 0.0f;
    float gravityScale = 1.0f, linearDamping = 0.0f, angularDamping = 0.0f;
    V x, xPrev, v, w;
    Q q, qPrev;
    V fromX, toX;       // an anchor's pose last frame and now, followed across the substeps
    Q fromQ, toQ;
    // Its shapes for collisions, as capsules from the centre of mass (body-local, world units): a hull or box fitted
    // along its longest side, a sphere as a capsule of no length. `reach`: how far they reach from the centre.
    struct Capsule { V a, b; float radius; float friction; };
    std::vector<Capsule> shapes;
    float reach = 0.0f;
};

struct SimJoint {
    uint32_t a = 0, b = 0;
    JointType type = JointWeld;
    uint16_t index = 0;
    LocalFrame fa, fb;
    bool supported = true;
};

}

struct M2PhysicsModel {
    std::shared_ptr<const M2Physics::Data> data;
    std::vector<SimBody> bodies;
    std::vector<SimJoint> joints;
    std::vector<C44Matrix> old;
    std::vector<uint8_t> changed;
    bool started = false;
    uint32_t lastTime = 0;
    uint32_t kickSeen = 0;
    uint32_t stepSeen = 0;
    M2Physics::Stats stats;
    // Pairs of bodies that collide (one of them dynamic, not joined); `touching` the ones already touching at rest, left out.
    struct Pair { uint32_t a, b; bool touching; };
    std::vector<Pair> pairs;
    std::vector<M2Physics::FloorProbe> probes;
    SimBody world;      // the floor's side of a contact: immovable
};

namespace {

// A bone's matrix in the world (the bone matrices are in the scene's view space).
C44Matrix BoneWorld(const CM2Model* model, uint16_t bone) {
    return model->m_boneMatrices[bone] * model->m_scene->m_viewInv;
}

// The pose of a body on its bone now: its centre of mass in the world, the bone's rotation and scale.
void PoseFromBone(const CM2Model* model, const SimBody& body, V& x, Q& q, float& scale) {
    const C44Matrix w = BoneWorld(model, body.bone);
    const V r0(w.a0, w.a1, w.a2), r1(w.b0, w.b1, w.b2), r2(w.c0, w.c1, w.c2);
    scale = Length(r0);
    const float inv = scale > 1e-9f ? 1.0f / scale : 1.0f;
    q = FromRows(r0 * inv, r1 * inv, r2 * inv);
    const V p = body.restPosition + body.centre;
    x = V(p.x * w.a0 + p.y * w.b0 + p.z * w.c0 + w.d0, p.x * w.a1 + p.y * w.b1 + p.z * w.c1 + w.d1,
          p.x * w.a2 + p.y * w.b2 + p.z * w.c2 + w.d2);
}

// Mass, centre of mass and inertia from the body's shapes (density x volume; a sphere's inertia per shape, moved to the
// centre of mass). Model units; the inertia is scaled once the model's scale is known.
void MassOf(const Data& d, const Body& body, float& mass, V& centre, float& inertiaUnits) {
    struct Part { float mass; V centre; float radius; };
    std::vector<Part> parts;
    for (uint32_t k = 0; k < body.shapeCount; ++k) {
        const Shape& s = d.shapes[body.firstShape + k];
        Part part{ 0.0f, V(), 0.0f };
        float volume = 0.0f;
        if (s.type == ShapeCapsule) {
            const Capsule& c = d.capsules[s.index];
            const float length = Length(Of(c.b) - Of(c.a));
            volume = kPi * c.radius * c.radius * length + 4.0f / 3.0f * kPi * c.radius * c.radius * c.radius;
            part.centre = (Of(c.a) + Of(c.b)) * 0.5f;
            part.radius = length * 0.5f + c.radius;
        } else if (s.type == ShapeSphere) {
            const Sphere& sp = d.spheres[s.index];
            volume = 4.0f / 3.0f * kPi * sp.radius * sp.radius * sp.radius;
            part.centre = Of(sp.center);
            part.radius = sp.radius;
        } else if (s.type == ShapeBox) {
            const Box& b = d.boxes[s.index];
            volume = 8.0f * b.halfExtents[0] * b.halfExtents[1] * b.halfExtents[2];
            part.centre = Of(b.frame.origin);
            part.radius = Length(Of(b.halfExtents));
        } else if (s.type == ShapeHull) {
            const Hull& h = d.hulls[s.index];
            V lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
            for (size_t i = 0; i + 2 < h.vertices.size(); i += 3) {
                lo = V(std::min(lo.x, h.vertices[i]), std::min(lo.y, h.vertices[i + 1]), std::min(lo.z, h.vertices[i + 2]));
                hi = V(std::max(hi.x, h.vertices[i]), std::max(hi.y, h.vertices[i + 1]), std::max(hi.z, h.vertices[i + 2]));
            }
            if (h.vertices.empty()) continue;
            const V size = hi - lo;
            volume = 0.6f * size.x * size.y * size.z;
            part.centre = (lo + hi) * 0.5f;
            part.radius = Length(size) * 0.5f;
        }
        part.mass = std::max(0.0f, s.density) * volume;
        if (part.mass > 0.0f) parts.push_back(part);
    }
    mass = 0.0f;
    centre = V();
    for (const Part& p : parts) { mass += p.mass; centre = centre + p.centre * p.mass; }
    if (mass <= 0.0f) {
        mass = 1.0f;
        centre = V();
        inertiaUnits = 0.4f * 0.05f * 0.05f;
        return;
    }
    centre = centre * (1.0f / mass);
    inertiaUnits = 0.0f;
    for (const Part& p : parts) {
        const V offset = p.centre - centre;
        inertiaUnits += p.mass * (0.4f * p.radius * p.radius + Dot(offset, offset));
    }
    inertiaUnits = std::max(inertiaUnits / mass, 1e-6f);   // per unit mass
}

LocalFrame MakeFrame(const Frame& f, const SimBody& body) {
    LocalFrame out;
    const V x = Normal(Of(f.axes)), y = Normal(Of(f.axes + 3)), z = Normal(Of(f.axes + 6));
    out.rotation = FromRows(x, y, z);
    out.axisX = x;
    out.axisZ = z;
    out.origin = (Of(f.origin) - body.centre) * body.scale;
    return out;
}

// A body's shapes as capsules from its centre of mass (body-local, world units).
void CollisionShapes(const Data& d, const Body& src, SimBody& b) {
    b.shapes.clear();
    b.reach = 0.0f;
    auto add = [&](V a, V c, float radius, float friction) {
        SimBody::Capsule k{ (a - b.restPosition - b.centre) * b.scale, (c - b.restPosition - b.centre) * b.scale, radius * b.scale, friction };
        b.shapes.push_back(k);
        b.reach = std::max(b.reach, std::max(Length(k.a), Length(k.b)) + k.radius);
    };
    // Shapes are given from the body's position (confirmed: the joints' two ends meet at rest), hence + restPosition.
    for (uint32_t k = 0; k < src.shapeCount; ++k) {
        const Shape& s = d.shapes[src.firstShape + k];
        const V p = b.restPosition;
        if (s.type == ShapeCapsule) {
            const Capsule& c = d.capsules[s.index];
            add(p + Of(c.a), p + Of(c.b), c.radius, s.friction);
        } else if (s.type == ShapeSphere) {
            const Sphere& sp = d.spheres[s.index];
            add(p + Of(sp.center), p + Of(sp.center), sp.radius, s.friction);
        } else if (s.type == ShapeHull || s.type == ShapeBox) {
            // Fitted along the longest side of its box: radius the mean of the other two half sides.
            V lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
            if (s.type == ShapeHull) {
                const Hull& h = d.hulls[s.index];
                for (size_t i = 0; i + 2 < h.vertices.size(); i += 3) {
                    lo = V(std::min(lo.x, h.vertices[i]), std::min(lo.y, h.vertices[i + 1]), std::min(lo.z, h.vertices[i + 2]));
                    hi = V(std::max(hi.x, h.vertices[i]), std::max(hi.y, h.vertices[i + 1]), std::max(hi.z, h.vertices[i + 2]));
                }
                if (h.vertices.empty()) continue;
            } else {
                const Box& box = d.boxes[s.index];
                const V o = Of(box.frame.origin), e = Of(box.halfExtents);
                lo = o - e; hi = o + e;   // the box's own rotation left out: no shipped file has one
            }
            const V half = (hi - lo) * 0.5f, mid = (hi + lo) * 0.5f;
            int axis = half.x >= half.y && half.x >= half.z ? 0 : half.y >= half.z ? 1 : 2;
            const float longest = axis == 0 ? half.x : axis == 1 ? half.y : half.z;
            const float radius = axis == 0 ? (half.y + half.z) * 0.5f : axis == 1 ? (half.x + half.z) * 0.5f : (half.x + half.y) * 0.5f;
            const float along = std::max(0.0f, longest - radius);
            const V dir = axis == 0 ? V(1, 0, 0) : axis == 1 ? V(0, 1, 0) : V(0, 0, 1);
            add(p + mid - dir * along, p + mid + dir * along, radius, s.friction);
        }
    }
}

void Build(M2PhysicsModel& s, const CM2Model* model) {
    const Data& d = *s.data;
    s.bodies.assign(d.bodies.size(), SimBody());
    for (size_t i = 0; i < d.bodies.size(); ++i) {
        const Body& src = d.bodies[i];
        SimBody& b = s.bodies[i];
        b.dynamic = src.type == BodyDynamic && src.shapeCount > 0;   // a body without shapes follows its bone (wowdev)
        b.bone = src.bone;
        b.restPosition = Of(src.position);
        float mass, inertia;
        MassOf(d, src, mass, b.centre, inertia);
        if (!b.dynamic) b.centre = V();
        V x; Q q; float scale;
        PoseFromBone(model, b, x, q, scale);
        b.scale = scale;
        b.invMass = b.dynamic ? 1.0f / mass : 0.0f;
        const float inertiaScale = src.inertiaScale > 0.0f ? src.inertiaScale : 1.0f;
        b.invInertia = b.dynamic ? 1.0f / (mass * inertia * scale * scale * inertiaScale) : 0.0f;
        b.gravityScale = src.gravityScale;
        b.linearDamping = src.linearDamping;
        b.angularDamping = src.angularDamping;
        CollisionShapes(d, src, b);
    }
    s.joints.clear();
    s.stats.unsupportedJoints = 0;
    for (const Joint& j : d.joints) {
        SimJoint sj;
        sj.a = j.bodyA; sj.b = j.bodyB; sj.type = j.type; sj.index = j.index;
        const Frame* fa = nullptr;
        const Frame* fb = nullptr;
        Frame pointA, pointB;
        switch (j.type) {
            case JointWeld: fa = &d.welds[j.index].a; fb = &d.welds[j.index].b; break;
            case JointShoulder: fa = &d.shoulders[j.index].a; fb = &d.shoulders[j.index].b; break;
            case JointRevolute: fa = &d.revolutes[j.index].a; fb = &d.revolutes[j.index].b; break;
            case JointSpherical:
                std::copy(d.sphericals[j.index].anchorA, d.sphericals[j.index].anchorA + 3, pointA.origin);
                std::copy(d.sphericals[j.index].anchorB, d.sphericals[j.index].anchorB + 3, pointB.origin);
                fa = &pointA; fb = &pointB;
                break;
            default:
                sj.supported = false;
                ++s.stats.unsupportedJoints;
        }
        if (fa) {
            sj.fa = MakeFrame(*fa, s.bodies[j.bodyA]);
            sj.fb = MakeFrame(*fb, s.bodies[j.bodyB]);
        }
        s.joints.push_back(sj);
    }
    // Every pair with a dynamic body and shapes on both sides, except a joint's two (retail: collideConnected off).
    s.pairs.clear();
    for (uint32_t i = 0; i < s.bodies.size(); ++i) {
        for (uint32_t k = i + 1; k < s.bodies.size(); ++k) {
            if (!(s.bodies[i].dynamic || s.bodies[k].dynamic) || s.bodies[i].shapes.empty() || s.bodies[k].shapes.empty()) continue;
            bool joined = false;
            for (const Joint& j : d.joints) {
                joined |= (j.bodyA == i && j.bodyB == k) || (j.bodyA == k && j.bodyB == i);
            }
            if (!joined) s.pairs.push_back(M2PhysicsModel::Pair{ i, k, false });
        }
    }
    s.probes.assign(s.bodies.size(), FloorProbe());
    s.old.resize(model->m_shared->m_data->m_bones.m_count);
    s.changed.assign(model->m_shared->m_data->m_bones.m_count, 0);
}

// The closest points of segments p1-q1 and p2-q2 (Ericson, Real-Time Collision Detection 5.1.9).
void ClosestPoints(V p1, V q1, V p2, V q2, V& c1, V& c2) {
    const V d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
    const float a = Dot(d1, d1), e = Dot(d2, d2), f = Dot(d2, r);
    float s = 0.0f, t = 0.0f;
    if (a <= 1e-9f && e <= 1e-9f) {
    } else if (a <= 1e-9f) {
        t = std::min(1.0f, std::max(0.0f, f / e));
    } else {
        const float c = Dot(d1, r);
        if (e <= 1e-9f) {
            s = std::min(1.0f, std::max(0.0f, -c / a));
        } else {
            const float b = Dot(d1, d2), denom = a * e - b * b;
            s = denom > 1e-9f ? std::min(1.0f, std::max(0.0f, (b * f - c * e) / denom)) : 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f) { t = 0.0f; s = std::min(1.0f, std::max(0.0f, -c / a)); }
            else if (t > 1.0f) { t = 1.0f; s = std::min(1.0f, std::max(0.0f, (b - c) / a)); }
        }
    }
    c1 = p1 + d1 * s;
    c2 = p2 + d2 * t;
}

// How deep two bodies' shapes overlap now (0: apart).
float Overlap(const SimBody& a, const SimBody& b) {
    if (Length(a.x - b.x) > a.reach + b.reach) return 0.0f;
    float deepest = 0.0f;
    for (const SimBody::Capsule& ka : a.shapes) {
        const V a1 = a.x + Rotate(a.q, ka.a), a2 = a.x + Rotate(a.q, ka.b);
        for (const SimBody::Capsule& kb : b.shapes) {
            V ca, cb;
            ClosestPoints(a1, a2, b.x + Rotate(b.q, kb.a), b.x + Rotate(b.q, kb.b), ca, cb);
            deepest = std::max(deepest, ka.radius + kb.radius - Length(ca - cb));
        }
    }
    return deepest;
}

// Every body to its bone's pose, at rest.
void Restart(M2PhysicsModel& s, const CM2Model* model) {
    for (SimBody& b : s.bodies) {
        float scale;
        PoseFromBone(model, b, b.x, b.q, scale);
        b.xPrev = b.fromX = b.toX = b.x;
        b.qPrev = b.fromQ = b.toQ = b.q;
        b.v = b.w = V();
    }
    // Pairs already touching in the pose (a chain's first links inside the collider they hang from) would fight it from the
    // first step: left out.
    for (M2PhysicsModel::Pair& p : s.pairs) {
        p.touching = Overlap(s.bodies[p.a], s.bodies[p.b]) > 0.0f;
    }
    for (FloorProbe& probe : s.probes) probe.hit = false;
    s.started = true;
    ++s.stats.resets;
}

// How much of a soft constraint's error one substep takes away: a spring of `hz` (XPBD compliance 1 / (m omega^2), with
// one pass per substep and lambda starting at 0 each). 0 Hz: rigid.
float Soft(float hz, float h) {
    if (hz <= 0.0f) return 1.0f;
    const float wh = 2.0f * kPi * hz * h;
    return wh * wh / (1.0f + wh * wh);
}

// Moves point `ra` of a (from its centre of mass, world) towards point `rb` of b by `d` (= pb - pa) x fraction.
void Positional(SimBody& a, SimBody& b, V ra, V rb, V d, float fraction) {
    const float c = Length(d);
    if (c < 1e-7f) return;
    const V n = d * (1.0f / c);
    const V an = Cross(ra, n), bn = Cross(rb, n);
    const float w = a.invMass + a.invInertia * Dot(an, an) + b.invMass + b.invInertia * Dot(bn, bn);
    if (w <= 0.0f) return;
    const V p = n * (c * fraction / w);
    if (a.invMass > 0.0f) { a.x = a.x + p * a.invMass; a.q = Turn(a.q, Cross(ra, p) * a.invInertia); }
    if (b.invMass > 0.0f) { b.x = b.x - p * b.invMass; b.q = Turn(b.q, Cross(rb, p) * -b.invInertia); }
}

// Turns a by `phi` relative to b (world rotation vector) x fraction, shared by their inertia.
void Angular(SimBody& a, SimBody& b, V phi, float fraction) {
    const float theta = Length(phi);
    if (theta < 1e-7f) return;
    const float w = a.invInertia + b.invInertia;
    if (w <= 0.0f) return;
    const V n = phi * (1.0f / theta);
    const float lambda = theta * fraction / w;
    if (a.invInertia > 0.0f) a.q = Turn(a.q, n * (lambda * a.invInertia));
    if (b.invInertia > 0.0f) b.q = Turn(b.q, n * (-lambda * b.invInertia));
}

void HoldAnchor(SimBody& a, SimBody& b, const SimJoint& j, float fraction) {
    const V ra = Rotate(a.q, j.fa.origin), rb = Rotate(b.q, j.fb.origin);
    Positional(a, b, ra, rb, (b.x + rb) - (a.x + ra), fraction);
}

// The angle of b's frame x axis about the shared main axis from a's, and that axis.
float TwistOf(const SimBody& a, const SimBody& b, const SimJoint& j, V& axis) {
    const V za = Rotate(a.q, j.fa.axisZ), zb = Rotate(b.q, j.fb.axisZ);
    axis = Normal(za + zb);
    if (Length(axis) < 0.5f) axis = za;
    V xa = Rotate(a.q, j.fa.axisX), xb = Rotate(b.q, j.fb.axisX);
    xa = Normal(xa - axis * Dot(xa, axis));
    xb = Normal(xb - axis * Dot(xb, axis));
    return std::atan2(Dot(Cross(xa, xb), axis), Dot(xa, xb));
}

// Retail turns a limit on only where upper > lower (wowdev: the file has no flag for it).
void LimitTwist(SimBody& a, SimBody& b, const SimJoint& j, float lowerDegrees, float upperDegrees) {
    if (!(upperDegrees > lowerDegrees)) return;
    V axis;
    const float twist = TwistOf(a, b, j, axis);
    const float lo = lowerDegrees * kDegrees, hi = upperDegrees * kDegrees;
    if (twist < lo) Angular(a, b, axis * (twist - lo), 1.0f);
    else if (twist > hi) Angular(a, b, axis * (twist - hi), 1.0f);
}

// The rotation that takes b's frame onto a's, as a rotation vector (world).
V FrameError(const SimBody& a, const SimBody& b, const SimJoint& j) {
    const Q qa = a.q * j.fa.rotation, qb = b.q * j.fb.rotation;
    return AxisAngle(qa * Conj(qb));
}

void Solve(M2PhysicsModel& s, float h) {
    const Data& d = *s.data;
    for (const SimJoint& j : s.joints) {
        if (!j.supported) continue;
        SimBody& a = s.bodies[j.a];
        SimBody& b = s.bodies[j.b];
        switch (j.type) {
            case JointShoulder: {
                const Shoulder& v = d.shoulders[j.index];
                HoldAnchor(a, b, j, 1.0f);
                const float cone = std::min(170.0f, std::max(10.0f, v.cone)) * kDegrees;   // retail's engine clamps it so
                {
                    const V za = Rotate(a.q, j.fa.axisZ), zb = Rotate(b.q, j.fb.axisZ);
                    const float angle = std::acos(std::min(1.0f, std::max(-1.0f, Dot(za, zb))));
                    const V n = Normal(Cross(za, zb));
                    if (angle > cone && Length(n) > 0.5f) Angular(a, b, n * (angle - cone), 1.0f);
                }
                LimitTwist(a, b, j, v.lowerTwist, v.upperTwist);
                if (v.motorMode && v.motorTorque > 0.0f) Angular(a, b, FrameError(a, b, j) * -1.0f, Soft(v.motorSpring ? v.motorHz : 1.0f, h));
                break;
            }
            case JointRevolute: {
                const Revolute& v = d.revolutes[j.index];
                HoldAnchor(a, b, j, 1.0f);
                const V za = Rotate(a.q, j.fa.axisZ), zb = Rotate(b.q, j.fb.axisZ);
                const V c = Cross(za, zb);
                const float sine = Length(c);
                if (sine > 1e-6f) Angular(a, b, c * (std::atan2(sine, Dot(za, zb)) / sine), 1.0f);
                LimitTwist(a, b, j, v.lower, v.upper);
                if (v.motorMode && v.motorTorque > 0.0f) Angular(a, b, FrameError(a, b, j) * -1.0f, Soft(v.motorSpring ? v.motorHz : 1.0f, h));
                break;
            }
            case JointWeld: {
                const Weld& v = d.welds[j.index];
                HoldAnchor(a, b, j, Soft(v.linearHz, h));
                Angular(a, b, FrameError(a, b, j) * -1.0f, Soft(v.angularHz, h));
                break;
            }
            case JointSpherical:
                HoldAnchor(a, b, j, 1.0f);
                break;
            default:
                break;
        }
    }
}

// A weld's spring damping: their relative spin taken down by 2 zeta omega h (the file's damping ratio at its Hz).
void DampWelds(M2PhysicsModel& s, float h) {
    const Data& d = *s.data;
    for (const SimJoint& j : s.joints) {
        if (j.type != JointWeld || !j.supported) continue;
        const Weld& v = d.welds[j.index];
        if (v.angularHz <= 0.0f || v.angularDamping <= 0.0f) continue;
        SimBody& a = s.bodies[j.a];
        SimBody& b = s.bodies[j.b];
        const float w = a.invInertia + b.invInertia;
        if (w <= 0.0f) continue;
        const float k = std::min(1.0f, 2.0f * v.angularDamping * 2.0f * kPi * v.angularHz * h);
        const V relative = (b.w - a.w) * k;
        a.w = a.w + relative * (a.invInertia / w);
        b.w = b.w - relative * (b.invInertia / w);
    }
}

// Contacts, one pass per substep after the joints: the bodies' capsules pushed apart (both sides by their mass, an anchor
// not at all), and each dynamic body's capsule ends kept above its floor, sliding held back by the shape's friction.
void Collide(M2PhysicsModel& s, const Controls& c) {
    if (c.selfCollision) {
        for (const M2PhysicsModel::Pair& p : s.pairs) {
            if (p.touching) continue;
            SimBody& a = s.bodies[p.a];
            SimBody& b = s.bodies[p.b];
            if (Length(a.x - b.x) > a.reach + b.reach) continue;
            for (const SimBody::Capsule& ka : a.shapes) {
                for (const SimBody::Capsule& kb : b.shapes) {
                    V ca, cb;
                    ClosestPoints(a.x + Rotate(a.q, ka.a), a.x + Rotate(a.q, ka.b), b.x + Rotate(b.q, kb.a), b.x + Rotate(b.q, kb.b), ca, cb);
                    const V between = ca - cb;
                    const float distance = Length(between);
                    const float depth = ka.radius + kb.radius - distance;
                    if (depth <= 0.0f) continue;
                    const V n = distance > 1e-6f ? between * (1.0f / distance) : V(0, 0, 1);
                    const V pa = ca - n * ka.radius, pb = cb + n * kb.radius;   // the touching surface points
                    Positional(a, b, pa - a.x, pb - b.x, n * depth, 1.0f);
                }
            }
        }
    }
    if (!c.floors) return;
    for (size_t i = 0; i < s.bodies.size(); ++i) {
        SimBody& b = s.bodies[i];
        const FloorProbe& probe = s.probes[i];
        if (!b.dynamic || !probe.hit) continue;
        for (const SimBody::Capsule& k : b.shapes) {
            for (const V& end : { k.a, k.b }) {
                const V r = Rotate(b.q, end) - V(0, 0, k.radius);   // the end's lowest point, from the centre of mass
                const float depth = probe.floor - (b.x.z + r.z);
                if (depth <= 0.0f) continue;
                Positional(b, s.world, r, V(), V(0, 0, depth), 1.0f);
                // Friction: the point's sliding this substep taken back by the shape's friction (static friction's cheap form).
                const V now = b.x + Rotate(b.q, end), before = b.xPrev + Rotate(b.qPrev, end);
                const V slide = V(now.x - before.x, now.y - before.y, 0.0f);
                const float hold = std::min(1.0f, std::max(0.0f, k.friction));
                if (hold > 0.0f) Positional(b, s.world, Rotate(b.q, end) - V(0, 0, k.radius), V(), slide * -hold, 1.0f);
            }
        }
    }
}

void Substep(M2PhysicsModel& s, float h, float t, V gravity, V wind, const Controls& c) {
    for (SimBody& b : s.bodies) {
        if (!b.dynamic) {
            b.xPrev = b.x;
            b.qPrev = b.q;
            b.x = b.fromX + (b.toX - b.fromX) * t;
            b.q = Nlerp(b.fromQ, b.toQ, t);
            continue;
        }
        b.xPrev = b.x;
        b.qPrev = b.q;
        b.v = b.v + gravity * (b.gravityScale * h);
        // Box2D's damping (retail's engine takes the file's values as such), against the air: in still air it slows the
        // body as retail does; our wind (retail has none) moves the air it is damped against.
        const float linear = b.linearDamping * c.drag;
        if (linear > 0.0f) b.v = wind + (b.v - wind) * (1.0f / (1.0f + h * linear));
        b.x = b.x + b.v * h;
        const float spin = b.angularDamping * c.angularDamping;
        if (spin > 0.0f) b.w = b.w * (1.0f / (1.0f + h * spin));
        b.q = Turn(b.q, b.w * h);
    }
    Solve(s, h);
    Collide(s, c);
    for (SimBody& b : s.bodies) {
        if (!b.dynamic) continue;
        b.v = (b.x - b.xPrev) * (1.0f / h);
        b.w = AxisAngle(b.q * Conj(b.qPrev)) * (1.0f / h);
    }
    DampWelds(s, h);
}

// Where to look for each dynamic body's floor next frame: straight down from above both the body and the model's anchors
// (a strand that sank below the floor still finds it), to a little under the body's reach.
void FillProbes(M2PhysicsModel& s) {
    float top = -1e9f;
    for (const SimBody& b : s.bodies) {
        if (!b.dynamic) top = std::max(top, b.x.z);
    }
    for (size_t i = 0; i < s.bodies.size(); ++i) {
        const SimBody& b = s.bodies[i];
        FloorProbe& p = s.probes[i];
        p.active = b.dynamic && !b.shapes.empty();
        if (!p.active) continue;
        p.x = b.x.x;
        p.y = b.x.y;
        p.top = std::max(top, b.x.z) + 0.5f;
        p.bottom = b.x.z - b.reach - 2.0f;
    }
}

// The dynamic bodies' poses into their bones (view space), the bones below them carried along.
void WriteBones(M2PhysicsModel& s, CM2Model* model) {
    FillProbes(s);
    const M2Data* data = model->m_shared->m_data;
    const uint32_t count = data->m_bones.m_count;
    std::fill(s.changed.begin(), s.changed.end(), 0);
    const C44Matrix& view = model->m_scene->m_view;
    for (const SimBody& b : s.bodies) {
        if (!b.dynamic || b.bone >= count) continue;
        const V r0 = Rotate(b.q, V(1, 0, 0)) * b.scale, r1 = Rotate(b.q, V(0, 1, 0)) * b.scale, r2 = Rotate(b.q, V(0, 0, 1)) * b.scale;
        const V p = b.restPosition + b.centre;
        const V t = b.x - (r0 * p.x + r1 * p.y + r2 * p.z);
        const C44Matrix world(r0.x, r0.y, r0.z, 0.0f, r1.x, r1.y, r1.z, 0.0f, r2.x, r2.y, r2.z, 0.0f, t.x, t.y, t.z, 1.0f);
        s.old[b.bone] = model->m_boneMatrices[b.bone];
        model->m_boneMatrices[b.bone] = world * view;
        s.changed[b.bone] = 1;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const uint16_t parent = data->m_bones[i].m_parentIndex;
        if (s.changed[i] || parent >= count || !s.changed[parent]) continue;
        s.old[i] = model->m_boneMatrices[i];
        model->m_boneMatrices[i] = model->m_boneMatrices[i] * s.old[parent].AffineInverse() * model->m_boneMatrices[parent];
        s.changed[i] = 1;
    }
}

}

namespace M2Physics {

Controls& Control() {
    static Controls controls;
    return controls;
}

bool StatsOf(const CM2Model* model, Stats& out) {
    if (!model || !model->m_sxcPhysics) return false;
    out = model->m_sxcPhysics->stats;
    return true;
}

std::vector<FloorProbe>* FloorProbes(CM2Model* model) {
    return model && model->m_sxcPhysics && model->m_sxcPhysics->started ? &model->m_sxcPhysics->probes : nullptr;
}

void Release(CM2Model* model) {
    delete model->m_sxcPhysics;
    model->m_sxcPhysics = nullptr;
}

void Simulate(CM2Model* model) {
    const std::shared_ptr<const Data>& data = model->m_shared->m_sxcPhysics;
    const Controls& c = Control();
    M2PhysicsModel* s = model->m_sxcPhysics;
    if (!c.enabled || !data || !model->m_boneMatrices || !model->m_scene) {
        if (s) s->started = false;   // the bones keep the animation's pose; starts again from it when switched on
        return;
    }
    if (!s || s->data != data) {
        delete s;
        s = model->m_sxcPhysics = new M2PhysicsModel();
        s->data = data;
        Build(*s, model);
    }

    const uint32_t now = model->m_scene->m_time;
    for (SimBody& b : s->bodies) {
        if (b.dynamic) continue;
        b.fromX = b.toX;
        b.fromQ = b.toQ;
        float scale;
        PoseFromBone(model, b, b.toX, b.toQ, scale);
    }

    float dt = s->started ? static_cast<int32_t>(now - s->lastTime) / 1000.0f : -1.0f;
    bool jumped = false;
    for (const SimBody& b : s->bodies) {
        if (!b.dynamic && Length(b.toX - b.fromX) > kTeleport) jumped = true;
    }
    s->lastTime = now;
    if (dt < 0.0f || dt > kMaxGap || jumped) {
        Restart(*s, model);
        s->stats.substeps = 0;
        WriteBones(*s, model);
        return;
    }
    if (c.paused) {
        dt = 0.0f;
        if (c.stepRequests != s->stepSeen) dt = 1.0f / 60.0f;
    }
    s->stepSeen = c.stepRequests;

    if (c.kickModel == model && c.kickCount != s->kickSeen) {
        const float angle = static_cast<float>(c.kickCount) * 2.39996f;   // a new direction each kick
        for (SimBody& b : s->bodies) {
            if (b.dynamic) b.v = b.v + V(std::cos(angle), std::sin(angle), 0.0f) * c.kickSpeed;
        }
    }
    s->kickSeen = c.kickCount;

    if (dt > 0.0f) {
        V wind;
        if (c.testWind) {
            wind = V(std::cos(c.testWindDirection * kDegrees), std::sin(c.testWindDirection * kDegrees), 0.0f) * c.testWindSpeed;
        } else {
            const SimBody& first = s->bodies.front();
            float x, y, gust;
            if (SXC::Grass::WindAt(first.toX.x, first.toX.y, x, y, gust)) wind = V(x, y, 0.0f) * (c.windSpeed * c.wind * (1.0f + gust));
        }
        const V gravity(0.0f, 0.0f, -kGravity * c.gravity);
        const uint32_t steps = std::min(kMaxSubsteps, std::max(1u, static_cast<uint32_t>(std::ceil(dt / std::max(c.substep, 1e-4f)))));
        const float h = dt / steps;
        for (uint32_t k = 0; k < steps; ++k) Substep(*s, h, (k + 1) / static_cast<float>(steps), gravity, wind, c);
        s->stats.substeps = steps;
    } else {
        // Paused: the anchors still follow their bones; the dynamic bodies hold their place in the world.
        for (SimBody& b : s->bodies) {
            if (!b.dynamic) { b.x = b.toX; b.q = b.toQ; }
        }
        s->stats.substeps = 0;
    }

    float fastest = 0.0f;
    for (const SimBody& b : s->bodies) {
        if (b.dynamic) fastest = std::max(fastest, Length(b.v));
    }
    s->stats.maxSpeed = fastest;
    WriteBones(*s, model);
}

}
