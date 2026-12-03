#include "SXC/Particles/ParticleOverrides.h"

#include <cctype>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Services/ParticleSystem2.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "SXC/Conditions/Bindings.h"
#include "SXC/Data/Data.h"
#include "SXC/Settings/Settings.h"

namespace {
    using namespace SXC::ParticleOverrides;

    constexpr FieldInfo kFields[] = {
        { FieldOff, "Off", 0, 0.0f, 0.0f, "The emitter emits nothing; its live particles finish. For work in progress, or a stock emitter you "
                                           "want gone." },
        { FieldGravity, "Gravity", 1, -20.0f, 20.0f, "yd/s2 straight down in the world (negative: up), whatever the emitter's bone "
                                                     "does. Replaces the model's gravity, a retail sideways one too - the falling "
                                                     "leaves' fix." },
        { FieldGravityVector, "Gravity vector", 3, -20.0f, 20.0f, "Gravity as a vector in the world's axes (x, y, z; z up), its length "
                                                                   "the strength." },
        { FieldDynamicWind, "Dynamic wind (as retail)", 1, 0.0f, 20.0f, "Our wind pushes the particles as an acceleration - our stand-in "
                                                                         "for retail's dynamic-wind flag, as retail models with the flag "
                                                                         "get it - x this. The model's drag holds them back, so most "
                                                                         "drift only a little. Any emitter, retail or old." },
        { FieldEmissionRate, "Emission rate", 1, 0.0f, 200.0f, "Particles per second, in place of the model's (animated) rate." },
        { FieldEmissionRateVariation, "Emission rate variation", 1, 0.0f, 100.0f, "Per second, either way." },
        { FieldLife, "Life", 1, 0.0f, 30.0f, "Seconds a particle lives." },
        { FieldLifeVariation, "Life variation", 1, 0.0f, 15.0f, "Seconds, either way." },
        { FieldSpeed, "Speed", 1, -20.0f, 20.0f, "yd/s at birth." },
        { FieldSpeedVariation, "Speed variation", 1, 0.0f, 2.0f, "x the speed, either way." },
        { FieldDrag, "Drag", 1, 0.0f, 10.0f, "Per second: how fast a particle loses its speed." },
        { FieldAirWind, "Dynamic wind (air)", 2, 0.0f, 10.0f, "Ours: the particles are carried by the air - their drag pulls them towards "
                                                               "the wind's speed instead of towards rest, so they end up drifting with the "
                                                               "wind, the drag deciding how soon (smoke at once, leaves after a moment). "
                                                               "First: x the wind's speed (1 = as it blows). Second: the air drag per "
                                                               "second, 0 = the emitter's own drag (1 if it has none); higher = lighter. "
                                                               "Wins over Dynamic wind (as retail)." },
    };

    SXC::Data::Table* s_table;
    int s_columns[7];

    SXC::Data::Schema MakeSchema() {
        SXC::Data::Schema s("ParticleOverrides", "DBFilesClient\\ParticleOverrides.cdbc");
        s.Description("The particle editor's changes (Models -> Particles): one row per changed setting of one emitter of one model. "
                      "Deleting a setting's row restores the model's own value.");
        s.Id();
        s.Path("Model").Group("Emitter").Tooltip("The model's path (any case, / or \\; .mdx and .m2 alike).");
        s.Uint("Emitter").Group("Emitter").Tooltip("The emitter's index in the model (the editor's #).");
        SXC::Data::Field& field = s.Enum("Field").Group("Setting").Tooltip("Which setting the row changes.");

        for (const FieldInfo& f : kFields) {
            field.Value(f.id, f.name);
        }

        s.Uint("Key").Group("Setting").Tooltip("For settings with lifetime keys (start, middle, end): which; 0 otherwise.");
        s.Vector("Value", 4).Group("Setting").Tooltip("The setting's value: a number in the first, a vector in the first three, a colour "
                                                      "with alpha in all four.");
        s.ForeignKey("Binding", "Bindings").Group("Setting").Value(0, "none")
            .Tooltip("A binding (the Bindings table) deciding how much the row applies, by the world: 0 = the model's own value, "
                     "1 = the row's, between blended. Gravity and the winds: the row's x the binding. Off: the emitter thinned "
                     "out by it (1 = off). 0: always fully.");
        s.Flags("Flags").Group("Setting").Bit(kFlagDisabled, "disabled (kept, not applied)");
        s.Text("Comment").Tooltip("Free text for the editor; never read.");
        return s;
    }

    struct Override {
        uint32_t field;
        float value[4];
        uint32_t binding;
    };

    // Per model, the overrides of each emitter (by index), not disabled.
    struct Resolved {
        const char* fileName = nullptr;   // CM2Shared::m_fileName when resolved (a freed and reused CM2Shared resolves again)
        uint32_t generation = ~0u;
        std::vector<std::vector<Override>> emitters;
    };

    std::mutex s_mutex;
    uint32_t s_generation = ~0u;
    std::unordered_map<std::string, std::vector<std::pair<uint32_t, Override>>> s_byModel;   // key -> (emitter, override)
    std::unordered_map<const CM2Shared*, Resolved> s_resolved;

    // Under s_mutex.
    void Rebuild() {
        if (!s_table || s_table->Generation() == s_generation) {
            return;
        }

        s_generation = s_table->Generation();
        s_byModel.clear();

        for (uint32_t i = 0; i < s_table->RowCount(); i++) {
            const SXC::Data::Row row = s_table->At(i);

            if (row.Uint(s_columns[ColumnFlags]) & kFlagDisabled) {
                continue;
            }

            const std::string key = ModelKey(row.String(s_columns[ColumnModel]).c_str());

            if (key.empty() || !InfoOf(row.Uint(s_columns[ColumnField]))) {
                continue;
            }

            Override o{ row.Uint(s_columns[ColumnField]), {}, row.Uint(s_columns[ColumnBinding]) };

            for (uint32_t k = 0; k < 4; k++) {
                o.value[k] = row.Float(s_columns[ColumnValue], k);
            }

            s_byModel[key].emplace_back(row.Uint(s_columns[ColumnEmitter]), o);
        }
    }

    // Under s_mutex: the model's overrides by emitter, cached per CM2Shared.
    const Resolved& ResolvedOf(const CM2Shared* shared) {
        Resolved& r = s_resolved[shared];

        if (r.generation != s_generation || r.fileName != shared->m_fileName) {
            r.generation = s_generation;
            r.fileName = shared->m_fileName;
            r.emitters.clear();
            const auto found = s_byModel.find(ModelKey(shared->m_fileName));

            if (found != s_byModel.end()) {
                for (const auto& [emitter, o] : found->second) {
                    if (emitter >= r.emitters.size()) {
                        r.emitters.resize(emitter + 1);
                    }

                    r.emitters[emitter].push_back(o);
                }
            }
        }

        return r;
    }

    void Save(CParticleEmitter2* e) {
        CParticleEmitter2::SxcOverride& o = e->m_sxcOverride;
        o.gravity = e->m_params.m_gravity;
        o.life = e->m_params.m_life;
        o.lifeVariation = e->m_params.m_lifeVariation;
        o.speed = e->m_params.m_speed;
        o.variation = e->m_params.m_variation;
        o.rateVariation = e->m_params.m_emissionRateVariation;
        o.drag = e->m_drag;
        o.gravityVector = e->m_sxcRetail.gravityVector;

        for (int k = 0; k < 3; k++) {
            o.gravityDir[k] = e->m_sxcRetail.gravityDir[k];
        }

        o.saved = true;
    }

    // The model's own value back for a setting that lost its override (the emission rate needs nothing: the model sets it
    // every frame).
    void Restore(CParticleEmitter2* e, const M2Particle& data, uint32_t field) {
        CParticleEmitter2::SxcOverride& o = e->m_sxcOverride;

        switch (field) {
            case FieldGravity:
            case FieldGravityVector:
                o.worldGravity = false;
                e->m_params.m_gravity = o.gravity;
                e->m_sxcRetail.gravityVector = o.gravityVector;

                for (int k = 0; k < 3; k++) {
                    e->m_sxcRetail.gravityDir[k] = o.gravityDir[k];
                }

                break;
            case FieldDynamicWind:
            case FieldAirWind:
                if (field == FieldDynamicWind) {
                    o.wind = false;
                    o.windScale = 1.0f;
                } else {
                    o.airWind = false;
                    o.airScale = 1.0f;
                    o.airDrag = 0.0f;
                }

                e->m_windVectorX = data.m_windVector.x;
                e->m_windVectorY = data.m_windVector.y;
                e->m_windVectorZ = data.m_windVector.z;
                e->m_windTime = data.m_windTime;
                break;
            case FieldEmissionRateVariation: e->m_params.m_emissionRateVariation = o.rateVariation; break;
            case FieldLife: e->m_params.m_life = o.life; break;
            case FieldLifeVariation: e->m_params.m_lifeVariation = o.lifeVariation; break;
            case FieldSpeed: e->m_params.m_speed = o.speed; break;
            case FieldSpeedVariation: e->m_params.m_variation = o.variation; break;
            case FieldDrag: e->m_drag = o.drag; break;
            default: break;
        }
    }

    // The model's own a, the row's b, the binding's weight t (1 exactly: b).
    float Mix(float a, float b, float t) {
        return t == 1.0f ? b : a + (b - a) * t;
    }

    // `t`: how much the row applies (its binding's value; 1 without one). Blended from the model's own value (the saved one;
    // the emission rate's is this frame's, the model sets it every frame); gravity and the winds have no own value to
    // blend from, they're scaled.
    void Set(CParticleEmitter2* e, const Override& v, float t) {
        const CParticleEmitter2::SxcOverride& o = e->m_sxcOverride;

        switch (v.field) {
            case FieldOff: e->SetEmissionRate(Mix(e->m_params.m_emissionRate, 0.0f, t)); break;
            // Gravity in the world's axes: CParticleEmitter2::Update turns the direction into the particles' space.
            case FieldGravity:
                e->m_params.m_gravity = v.value[0] * t;
                e->m_sxcOverride.worldGravity = true;
                e->m_sxcOverride.worldGravityDir[0] = 0.0f;
                e->m_sxcOverride.worldGravityDir[1] = 0.0f;
                e->m_sxcOverride.worldGravityDir[2] = -1.0f;
                break;
            case FieldGravityVector: {
                const float length = std::sqrt(v.value[0] * v.value[0] + v.value[1] * v.value[1] + v.value[2] * v.value[2]);
                e->m_params.m_gravity = length * t;
                e->m_sxcOverride.worldGravity = true;

                for (int k = 0; k < 3; k++) {
                    e->m_sxcOverride.worldGravityDir[k] = length > 1e-6f ? v.value[k] / length : (k == 2 ? -1.0f : 0.0f);
                }

                break;
            }
            case FieldDynamicWind:
                e->m_sxcOverride.wind = true;
                e->m_sxcOverride.windScale = v.value[0] * t;
                break;
            case FieldEmissionRate: e->SetEmissionRate(Mix(e->m_params.m_emissionRate, v.value[0], t)); break;
            case FieldEmissionRateVariation: e->m_params.m_emissionRateVariation = Mix(o.rateVariation, v.value[0], t); break;
            case FieldLife: e->m_params.m_life = Mix(o.life, v.value[0], t); break;
            case FieldLifeVariation: e->m_params.m_lifeVariation = Mix(o.lifeVariation, v.value[0], t); break;
            case FieldSpeed: e->m_params.m_speed = Mix(o.speed, v.value[0], t); break;
            case FieldSpeedVariation: e->m_params.m_variation = Mix(o.variation, v.value[0], t); break;
            case FieldDrag: e->m_drag = Mix(o.drag, v.value[0], t); break;
            case FieldAirWind:
                e->m_sxcOverride.airWind = true;
                e->m_sxcOverride.airScale = v.value[0] * t;
                e->m_sxcOverride.airDrag = v.value[1];
                break;
            default: break;
        }
    }
}

namespace SXC::ParticleOverrides {
    const FieldInfo* InfoOf(uint32_t id) {
        for (const FieldInfo& f : kFields) {
            if (f.id == id) {
                return &f;
            }
        }

        return nullptr;
    }

    const FieldInfo* FieldList(uint32_t& count) {
        count = static_cast<uint32_t>(sizeof(kFields) / sizeof(kFields[0]));
        return kFields;
    }

    int IndexOf(Column column) {
        return s_columns[column];
    }

    Data::Table* Table() {
        return s_table;
    }

    bool Enabled() {
        static Settings::Bool s_setting("Particles", "Overrides", true, "Apply ParticleOverrides",
                                        "The particle editor's changes over the models' own; off: every emitter as its model has it.");
        return s_setting.Get();
    }

    void Register() {
        Enabled();

        if (!s_table) {
            s_table = Data::Register(MakeSchema());
            const Data::Schema& schema = s_table->GetSchema();
            const char* names[] = { "Model", "Emitter", "Field", "Key", "Value", "Binding", "Flags" };

            for (int i = 0; i < 7; i++) {
                s_columns[i] = schema.IndexOf(names[i]);
            }
        }
    }

    std::string ModelKey(const char* fileName) {
        std::string key = fileName ? fileName : "";

        for (char& c : key) {
            c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }

        if (key.size() > 4 && key.compare(key.size() - 4, 4, ".mdx") == 0) {
            key.replace(key.size() - 4, 4, ".m2");
        }

        return key;
    }

    float Weight(uint32_t binding, float x, float y, float z) {
        float value = 1.0f;

        if (binding && !Bindings::Value(binding, x, y, z, value)) {
            value = 1.0f;   // a missing row: as if unbound (the editor shows it missing)
        }

        return value;
    }

    void Apply(const CM2Model* model, uint32_t index, const M2Particle& data, CParticleEmitter2* emitter, const C44Matrix& transform) {
        if (!emitter || !model->m_shared) {
            return;
        }

        CParticleEmitter2::SxcOverride& o = emitter->m_sxcOverride;
        const std::vector<Override>* list = nullptr;

        if (s_table && Enabled()) {
            std::lock_guard<std::mutex> lock(s_mutex);
            Rebuild();
            const Resolved& r = ResolvedOf(model->m_shared);
            list = index < r.emitters.size() && !r.emitters[index].empty() ? &r.emitters[index] : nullptr;

            if (list) {
                if (!o.saved) {
                    Save(emitter);
                }

                uint32_t mask = 0;

                // "Off" last: it thins out whatever rate the other rows left. A row whose binding says 0 isn't applied
                // at all (the model's own, as without the row).
                for (int pass = 0; pass < 2; pass++) {
                    for (const Override& v : *list) {
                        if ((v.field == FieldOff) != (pass == 1)) {
                            continue;
                        }

                        const float t = v.binding ? Weight(v.binding, transform.d0, transform.d1, transform.d2) : 1.0f;

                        if (t == 0.0f) {
                            continue;
                        }

                        Set(emitter, v, t);
                        mask |= 1u << v.field;
                    }
                }

                for (uint32_t f = 1; f < FieldCount; f++) {
                    if ((o.applied & ~mask) & (1u << f)) {
                        Restore(emitter, data, f);
                    }
                }

                o.applied = mask;
                return;
            }
        }

        if (o.applied) {
            for (uint32_t f = 1; f < FieldCount; f++) {
                if (o.applied & (1u << f)) {
                    Restore(emitter, data, f);
                }
            }

            o.applied = 0;
        }
    }
}
