#pragma once

#include <cstdint>
#include <string>

class C44Matrix;
class CM2Model;
class CParticleEmitter2;
class M2Particle;

namespace SXC::Data {
    class Table;
}

// The particle editor's overrides (kb: particle-editor): the ParticleOverrides cdbc table, one row per changed setting of
// one emitter of one model - model path, emitter index, field, key, four values, a binding, flags - and their
// application each frame. A model without rows is untouched; deleting a setting's rows restores the model's own value.
// A row with a binding (SXC/Conditions/Bindings) applies by the binding's value: 0 the model's own, 1 the row's setting
// (gravity and the winds: the row's x the value; "Off": the rate thinned by it).
namespace SXC::ParticleOverrides {
    // The settings an override can change. The ids are stored in the table: never renumber, only append.
    enum Field : uint32_t {
        FieldOff = 1,               // the emitter emits nothing (its live particles finish)
        FieldGravity = 2,           // yd/s2 straight down (3.3.5's gravity; a retail sideways gravity turned off)
        FieldGravityVector = 3,     // a gravity vector in the emitter's own axes (retail's sideways gravity)
        FieldDynamicWind = 4,       // "as retail": our wind as an acceleration (retail's dynamic-wind flag's stand-in), x value 0
        FieldEmissionRate = 5,      // particles per second
        FieldEmissionRateVariation = 6,
        FieldLife = 7,              // seconds
        FieldLifeVariation = 8,
        FieldSpeed = 9,             // yd/s at birth
        FieldSpeedVariation = 10,   // x speed, either way
        FieldDrag = 11,             // per second
        FieldAirWind = 12,          // drag towards the wind's velocity: value 0 x the wind, value 1 the air drag (0: the drag's)
        FieldCount
    };

    struct FieldInfo {
        uint32_t id;
        const char* name;
        uint32_t values;            // how many of the four values it reads (0: none)
        float minimum, maximum;     // the editor's slider range
        const char* tooltip;
    };
    // Null for an unknown id.
    const FieldInfo* InfoOf(uint32_t id);
    const FieldInfo* FieldList(uint32_t& count);

    // The table's columns.
    enum Column { ColumnModel, ColumnEmitter, ColumnField, ColumnKey, ColumnValue, ColumnBinding, ColumnFlags };
    int IndexOf(Column column);
    constexpr uint32_t kFlagDisabled = 0x1;

    // SXC::Startup: registers the table and the setting.
    void Register();
    Data::Table* Table();
    // Whether overrides are applied at all (the setting; off: every emitter as its model has it).
    bool Enabled();

    // The key a model's rows carry: its path in lower case with '\', .mdx as .m2.
    std::string ModelKey(const char* fileName);

    // CM2Model::AnimateParticleST, after the tracks set the emitter's values and before Update: this frame's overrides
    // on emitter `index`, and the model's own values back for the settings that lost theirs. `transform`: the emitter's
    // in the world (where its bindings read the wind).
    void Apply(const CM2Model* model, uint32_t index, const M2Particle& data, CParticleEmitter2* emitter, const C44Matrix& transform);

    // How much a row with this binding applies at a spot (1 without one or when its row is missing).
    float Weight(uint32_t binding, float x, float y, float z);
}
