#pragma once

#include <cstdint>

// Our model shader for retail (MD21) models (kb: model-uber-shader): the seam between the model renderer and the Vulkan
// device, as SXC::Wmo is for WMOs. CM2SceneRender announces a retail batch it draws (retail's shader names for it, its
// material's edge fade); the device draws it with our program pair (Shaders/Model.vert, Model.frag) instead of the
// translated records when the setting is on and the program covers the combination. 3.3.5 models keep the stock shaders.
// Main thread.
namespace SXC::ModelShader {
    // The setting Model/OurShader (off until our shader matches the look of the translated ones).
    bool OurShader();

    // A batch as our shader takes it: retail's pixel combiner (wowdev's list: 0 Opaque, 1 Mod, ... 29 Opaque_Alpha), each
    // texture stage's coordinates (kSource*), whether the vertex shader fades by the view's angle (Diffuse_EdgeFade_*) and
    // the material's fade (EDGF; x, y, z).
    enum Source : uint32_t { kSourceT1 = 0, kSourceT2 = 1, kSourceEnv = 2, kSourceNone = 3 };
    struct Batch {
        uint32_t combiner = 0;
        uint32_t sources[3] = { kSourceNone, kSourceNone, kSourceNone };
        bool edgeFade = false;
        float edge[3] = { 0.72f, 0.385f, 1.22f };
    };

    // Retail's shader names (Retail::RetailPackedShader, RetailUnpackedShaders) as our shader's batch; false where our shader
    // doesn't draw that combination yet (it stays with the translated records): crossfades, guild, Illum, the depth fade,
    // the combiners with a constant from the draw (15, 25, 35), Color_ vertex shaders.
    bool Decode(const char* vertex, const char* pixel, Batch& out);

    // Around one draw of a retail batch our shader covers.
    void BeginDraw(const Batch& batch);
    void EndDraw();
    // The batch being drawn now, if any.
    bool Drawing(Batch& batch);
}
