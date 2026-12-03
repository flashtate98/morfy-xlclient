#pragma once

#include <cstdint>
#include <string>

namespace SXC::Data {
    class Table;
}

// Values from the world (kb: world-conditions, particle-editor): the Bindings cdbc table. A binding reads one input
// (the wind at a spot, the time of day, the sky's light, the weather), maps the input's From..To through a curve onto
// 0..1, and that onto Low..High. Rows of other tables reference a binding by id - one "night" binding drives every
// torch. Shared on purpose: the particle editor reads it first, lights and sounds later.
namespace SXC::Bindings {
    // What a binding reads. The ids are stored in the table: never renumber, only append.
    enum Input : uint32_t {
        InputWind = 1,          // the wind's strength at the spot (0..1, more in storms)
        InputGust = 2,          // the gust at the spot (0..1)
        InputTimeOfDay = 3,     // hours, 0..24, on the sky's clock (as the sky shows it here)
        InputSkyLight = 4,      // the world light's brightness, 0..1 (the light bands' diffuse plus ambient)
        InputWeather = 5,       // any weather's intensity, 0..1 (after the engine's dead zone)
        InputRain = 6,          // the same, only while it rains
        InputSnow = 7,
        InputSand = 8,
        InputCount
    };

    enum Curve : uint32_t {
        CurveLinear = 1,        // From -> 0, To -> 1, straight between
        CurveSmooth = 2,        // the same, eased at both ends
        CurveStep = 3,          // 0 or 1, switching halfway between From and To
        CurveWindow = 4,        // 1 inside From..To, 0 outside, edges eased over Fade (time of day wraps past midnight)
    };

    struct InputInfo {
        uint32_t id;
        const char* name;
        float minimum, maximum;     // the editor's range for From and To
        const char* tooltip;
    };
    const InputInfo* InputOf(uint32_t id);
    const InputInfo* InputList(uint32_t& count);
    const char* CurveName(uint32_t curve);

    // SXC::Startup: registers the table.
    void Register();
    Data::Table* Table();

    // The input now at a world spot (the spot matters for the wind only).
    float Read(uint32_t input, float x, float y, float z);

    // Binding `id`'s value at a world spot; false (and `value` untouched) when there's no such row. `input` (may be
    // null) receives what it read.
    bool Value(uint32_t id, float x, float y, float z, float& value, float* input = nullptr);

    // A binding's name for the editors ("#id" when it has none, "" for a missing row).
    std::string NameOf(uint32_t id);
}
