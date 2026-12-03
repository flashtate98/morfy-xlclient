#include "SXC/Sxc.h"

#include "Engine/Source/Event/Event.h"
#include "SXC/Conditions/Bindings.h"
#include "SXC/Data/Data.h"
#include "SXC/Particles/ParticleOverrides.h"
#include "SXC/Settings/Settings.h"
#include "SXC/Terrain/TextureParams.h"
#include "SXC/Water/Medium.h"
#include "SXC/Water/Surface.h"
#include "SXC/Web/Web.h"

namespace SXC::Api {
    void Keep();
}

namespace {
    // Every frame, in the glue screens as in the world, whatever the renderer.
    int32_t Idle(const void* data, void* param) {
        SXC::Settings::Tick();
        SXC::Data::Tick();
        SXC::Web::Tick();   // the web tools' server: requests answered here, on the main thread
        return 1;
    }
}

namespace SXC {
    void Startup() {
        static bool s_started;

        if (s_started) {
            return;
        }

        s_started = true;
        // The services mods reach through the sxc.bridge mod (SXC/Api): keep their object linked.
        Api::Keep();
        Terrain::Register();
        Water::RegisterSurface();  // the LiquidSurface table
        Water::RegisterMedium();   // the UnderwaterMedium table
        Bindings::Register();            // the Bindings table (values from the world; world-conditions)
        ParticleOverrides::Register();   // the ParticleOverrides table (the particle editor)
        Data::Start();
        EventRegister(EVENT_ID_IDLE, Idle);
    }
}
