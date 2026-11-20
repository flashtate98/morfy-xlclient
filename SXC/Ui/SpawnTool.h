#pragma once

// The Spawn panel (Client module, kb: tools-overlay): a WMO by path or FileDataID put into the world at the
// character's position and facing, as a game object's WMO is (CWorld::ObjectCreate, snapped into the terrain's
// chunks), and taken out again. For looking at a WMO without finding a placement of it (the retail shaders,
// placements that don't show). Nothing is saved: spawned WMOs live until removed, or are let go of when the map
// changes.
namespace SXC::SpawnTool {
    void DrawPanel(void* user);
}
