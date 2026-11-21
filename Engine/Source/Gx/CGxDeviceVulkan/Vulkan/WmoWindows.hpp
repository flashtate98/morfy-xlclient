// SXC: the liquid windows, WMO shaders 10 and 14 (kb: our-shaders), drawn as Cataclysm draws them: not with the
// WMO's other batches but after the scene, reading what lies behind them (Cataclysm: FFX::AddPortalEffect, the
// FFXSubmarineWindow / FFXWaterWindow post effects). Their draws are recorded as our WMO shader would draw them
// (Record: the draw and the register files it points at, copied), and replayed after the water's scene copy
// (Flush: Wmo.vert's WINDOW build and WmoWindow.frag, the water's set 2), alpha-blended without depth writes.
#pragma once

#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Pipelines.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Vk.hpp"

#include <cstdint>

namespace gxvk::vk::wmowindows
{
    /// Keeps a draw of our WMO shader for this frame's window pass (the frame's serial: an older frame's are dropped).
    void Record(const pipelines::Draw& draw, uint64_t serial);

    /// Draws this frame's windows into `cmd` (the scene's pass, after the water's scene copy); without a copy this
    /// frame, as our WMO shader draws their material (false). Clears the list either way.
    bool Flush(VkCommandBuffer cmd, uint64_t serial, uint32_t slot);

    /// Whether this frame recorded any.
    bool Pending(uint64_t serial);

    /// This frame's recorded windows, and the last flush's drawn as windows and drawn as their material instead.
    struct Stats
    {
        uint32_t recorded = 0, drawn = 0, leftOut = 0;
    };
    Stats GetStats();
}
