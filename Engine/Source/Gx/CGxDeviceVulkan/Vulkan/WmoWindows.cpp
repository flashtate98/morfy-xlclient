// SXC: the liquid windows (Vulkan/WmoWindows.hpp).
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/WmoWindows.hpp"

#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Frame.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Water.hpp"
#include "Engine/Source/Gx/Types.h"
#include "SXC/Wmo/Wmo.h"

#include <cstring>
#include <memory>
#include <vector>

namespace
{
    namespace pipelines = gxvk::vk::pipelines;

    // A recorded draw, with the register files it pointed at (the device's, rewritten by the next draw).
    struct Window
    {
        pipelines::Draw    draw;
        pipelines::Draw    own;   // as our WMO shader would have drawn it: drawn so when there's no scene copy
        std::vector<float> vertexRegs;
        float              pixelRegs[pipelines::kPixelRows * 4] = {};
    };

    struct State
    {
        std::vector<std::unique_ptr<Window>> windows;
        uint64_t serial = 0;
        gxvk::vk::wmowindows::Stats stats;
    };
    State s;
}

namespace gxvk::vk::wmowindows
{
    void Record(const pipelines::Draw& draw, uint64_t serial)
    {
        if (s.serial != serial)
        {
            s.windows.clear();
            s.serial = serial;
            s.stats.recorded = 0;
        }

        auto w = std::make_unique<Window>();
        w->draw = draw;
        const uint32_t rows = draw.vertexRowsUsed ? draw.vertexRowsUsed : draw.vertexRows;

        if (draw.vertexRegs)
        {
            // The module reads the whole register file it declares: the rows past the used ones as zeros.
            w->vertexRegs.assign(static_cast<size_t>(draw.vertexRows) * 4, 0.0f);
            std::memcpy(w->vertexRegs.data(), draw.vertexRegs, static_cast<size_t>(rows) * 4 * sizeof(float));
            w->draw.vertexRegs = w->vertexRegs.data();
        }

        if (draw.pixelRegs)
        {
            std::memcpy(w->pixelRegs, draw.pixelRegs, sizeof w->pixelRegs);
            w->draw.pixelRegs = w->pixelRegs;
        }

        w->own = w->draw;
        // As Cataclysm's pass: the window's own shader over the scene, alpha-blended, the depth tested, not written, both sides.
        w->draw.vertex     = pipelines::VertexProgram::WmoWindow;
        w->draw.fragment   = pipelines::FragmentProgram::WmoWindow;
        w->draw.blend      = GxBlend_Alpha;
        w->draw.depthWrite = false;
        // Two-sided as FFX::SetupGx turns the culling off (Wmo/WindowCull 0); 1 the WMO's own; 2 the other side.
        const int cull = SXC::Wmo::WindowCull();
        w->draw.cull       = cull == 0 ? 0u : cull == 1 ? draw.cull : (draw.cull == 1u ? 2u : draw.cull == 2u ? 1u : 0u);
        s.windows.push_back(std::move(w));
        ++s.stats.recorded;
    }

    bool Flush(VkCommandBuffer cmd, uint64_t serial, uint32_t slot)
    {
        if (s.serial != serial || s.windows.empty())
        {
            s.windows.clear();
            return true;
        }

        s.stats.drawn = 0;
        s.stats.leftOut = 0;
        const bool copy = gxvk::vk::water::FrameSet(slot, serial) != VK_NULL_HANDLE;

        for (const auto& w : s.windows)
        {
            // Without this frame's copy (our water off, or refused): the material as our WMO shader draws it.
            if (pipelines::Record(cmd, frame::RenderPass(), frame::PassGeneration(), serial, slot, copy ? w->draw : w->own))
                ++(copy ? s.stats.drawn : s.stats.leftOut);
        }

        s.windows.clear();
        return copy;
    }

    bool Pending(uint64_t serial) { return s.serial == serial && !s.windows.empty(); }

    Stats GetStats() { return s.stats; }
}
