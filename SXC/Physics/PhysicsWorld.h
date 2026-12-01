#pragma once

class CM2Scene;

// The world side of model physics (kb: item-physics): the floor under each simulated body, cast through the client's
// collision (terrain, WMOs, M2 collision meshes: the camera's mask) on the main thread, since the bone update that runs the
// simulation is split over two threads and the world's hit test isn't for them.
namespace SXC::PhysicsWorld {
    // CM2Scene's animate, before the bone update: every model's floor probes (M2Physics::FloorProbes) cast.
    void ProbeFloors(CM2Scene* scene);
}
