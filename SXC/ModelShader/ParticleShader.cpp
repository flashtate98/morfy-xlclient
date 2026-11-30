#include "SXC/ModelShader/ParticleShader.h"

#include "SXC/Settings/Settings.h"

namespace {
    bool s_drawing = false;
    SXC::ParticleShader::Batch s_batch;

    SXC::Settings::Bool& Setting() {
        static SXC::Settings::Bool s_setting("Model", "OurParticleShader", true, "Our particle shader (Vulkan)",
            "Draw retail (MD21) models' particle emitters with our own shader (kb: modern-model-shaders, Particles): retail's "
            "particle programs with all three textures and their scrolling, colorMult past 1 and the alpha cutoff per particle. "
            "Off: the stock path (the first two textures, the fixed-function stages). 3.3.5 models always take the stock path.");
        return s_setting;
    }
}

namespace SXC::ParticleShader {
    bool OurShader() {
        return Setting().Get();
    }

    void BeginDraw(const Batch& batch) {
        s_drawing = true;
        s_batch = batch;
    }

    void EndDraw() {
        s_drawing = false;
    }

    bool Drawing(Batch& batch) {
        batch = s_batch;
        return s_drawing;
    }
}
