#pragma once

#include <cstdint>
#include <string>

namespace SXC::Data {
    class Table;
}

// Values from the world (kb: world-conditions, particle-editor): curves. A curve reads one input (the wind at a spot,
// the time of day, the sky's light, the weather) and turns it into a factor by its keys - input -> factor, and how to
// get to the next key (linear, ease, step). Before the first key and after the last it holds the end value; the time
// of day wraps (after the last key it runs on to the first). Two cdbc tables: Curves (name, input) and CurveKeys (one
// row per key). Rows of other tables reference a curve by id; shared on purpose (particles first, lights and sounds
// later).
namespace SXC::Curves {
    // What a curve reads. The ids are stored in the table: never renumber, only append.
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

    enum Ease : uint32_t {
        EaseLinear = 0,
        EaseSmooth = 1,
        EaseStep = 2,           // holds this key's factor until the next key
    };

    struct InputInfo {
        uint32_t id;
        const char* name;
        float minimum, maximum;     // the input's usual range (the editors' graph)
        bool wraps;                 // the time of day
        bool local;                 // differs by spot (the wind): read where the thing is
        const char* tooltip;
    };
    const InputInfo* InputOf(uint32_t id);
    const InputInfo* InputList(uint32_t& count);

    // SXC::Startup: registers the tables.
    void Register();
    Data::Table* CurveTable();
    Data::Table* KeyTable();

    // The input now at a world spot (the spot matters for the local inputs only).
    float Read(uint32_t input, float x, float y, float z);

    // Curve `id`'s factor at a world spot; 1 for a missing curve or one without keys. `input` (may be null) receives what
    // it read.
    float Factor(uint32_t id, float x, float y, float z, float* input = nullptr);

    // The curve's name ("#id" when it has none, "" for a missing row).
    std::string NameOf(uint32_t id);
}
