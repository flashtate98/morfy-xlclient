#ifndef ENGINE_SOURCE_MODEL2_M2PHYSICSSIM_H
#define ENGINE_SOURCE_MODEL2_M2PHYSICSSIM_H

// Not in the original: SXC. The simulation of retail's model physics (M2Physics::Data; kb: item-physics): rigid bodies on
// bones, solved by XPBD (position based, substeps of about 1/120 s, one pass each), run once a frame per model at the end
// of CM2Model::AnimateMT's bone walk.
//
// Bodies of type 0 follow their bone (its matrix this frame, animated or not) and hold the others; dynamic bodies fall,
// swing (gravity x their gravityScale; Box2D's linear and angular damping, the linear against the air, which our wind
// moves - retail applies no wind) and write their bones' matrices; the bones below a written bone are carried along.
// Joints: shoulder (anchor, cone clamped to 10..170 degrees, twist, the motor's pull back to the pose where the file turns
// it on), revolute (anchor, axis, angle limits, motor), weld (anchor and orientation, springs at the file's Hz), spherical
// (anchor); a limit only where upper > lower, as retail. Prismatic and distance joints aren't simulated yet.
// Collisions: a model's own bodies with each other except a joint's two (hulls fitted as capsules; pairs already touching
// at rest left out), and the floor under each dynamic body (terrain, WMOs, M2 collision meshes).
//
// The simulation starts from the bones' pose, and starts again from it after a teleport or a gap of more than half a
// second (out of view: models aren't animated there).

#include <cstdint>
#include <vector>

class CM2Model;

namespace M2Physics {

// The panel's controls (SXC/Physics/PhysicsView), read by every model's simulation. Session only.
struct Controls {
    bool enabled = true;
    bool paused = false;
    uint32_t stepRequests = 0;      // while paused: each increment runs one frame of 1/60 s
    float gravity = 1.0f;           // x 9.81 m/s
    float wind = 1.0f;              // x our wind (the grid's 0..1 strength, x 1 + gust) in yd/s per unit (windSpeed)
    float windSpeed = 3.0f;         // yd/s at the grid's strength 1 (retail applies no wind at all: ours stays subtle)
    bool testWind = false;          // a fixed wind instead of the grid's (where the mod sends none)
    float testWindDirection = 0.0f; // degrees, 0 = +x
    float testWindSpeed = 4.0f;     // yd/s
    float drag = 1.0f;              // x the bodies' linearDamping (against the air, which our wind moves)
    float angularDamping = 1.0f;    // x the bodies' angularDamping
    float substep = 1.0f / 120.0f;
    bool selfCollision = true;      // a model's bodies against each other, except a joint's two (as retail)
    bool floors = true;             // dynamic bodies kept above the floor under them (terrain, WMOs, M2 collision meshes)
    // A kick: the dynamic bodies of `kickModel` get `kickSpeed` yd/s sideways once (kickCount changes).
    const CM2Model* kickModel = nullptr;
    uint32_t kickCount = 0;
    float kickSpeed = 2.0f;
};
Controls& Control();

// What one model's simulation did in its last frame (for the panel).
struct Stats {
    uint32_t substeps = 0;
    uint32_t resets = 0;
    uint32_t unsupportedJoints = 0;
    float maxSpeed = 0.0f;          // yd/s, the fastest dynamic body
};
bool StatsOf(const CM2Model* model, Stats& out);

// The floor under each dynamic body. The world's hit test isn't for the animate threads, so the simulation leaves a probe
// per body at the end of its frame (a vertical span over it), the main thread casts them before the next bone update
// (SXC::PhysicsWorld::ProbeFloors, from CM2Scene's animate) and the simulation keeps the body's shapes above the floor.
struct FloorProbe {
    bool active = false;            // a dynamic body's
    float x = 0, y = 0, top = 0, bottom = 0;
    bool hit = false;
    float floor = 0;                // the highest collision surface between top and bottom, where hit
};
// Null without a simulation (one per body; only dynamic bodies' are active).
std::vector<FloorProbe>* FloorProbes(CM2Model* model);

// The end of AnimateMT's bone walk (the model's CM2Shared has physics).
void Simulate(CM2Model* model);
// ~CM2Model.
void Release(CM2Model* model);

}

#endif
