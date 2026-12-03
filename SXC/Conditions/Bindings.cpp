#include "SXC/Conditions/Bindings.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include "SXC/Data/Data.h"
#include "SXC/Grass/Grass.h"
#include "WoW/Source/WorldClient/DayNight__DNInfo.h"
#include "WoW/Source/WorldClient/MapWeather.h"
#include "WoW/Source/WorldClient/World.h"

namespace {
    using namespace SXC::Bindings;

    constexpr float kWeatherKnee = 0.25f;   // the engine's dead zone (SXC/World)

    constexpr InputInfo kInputs[] = {
        { InputWind, "Wind", 0.0f, 2.0f, "The wind's strength where the thing is: 0 calm, 1 a strong wind, more in storms (our "
                                         "wind, sheltered under roofs and in lees). 0 where the mod sends no wind." },
        { InputGust, "Gust", 0.0f, 1.0f, "The gust passing where the thing is, 0..1." },
        { InputTimeOfDay, "Time of day", 0.0f, 24.0f, "Hours, 0..24, on the sky's clock - the time the sky shows here (pinned or "
                                                      "shifted per place). A window may wrap past midnight (From 20, To 6)." },
        { InputSkyLight, "Sky light", 0.0f, 1.0f, "How bright the world light is, 0..1 (the light bands' diffuse and ambient): "
                                                  "follows the zone's light, so a dark zone counts as night by day too. About "
                                                  "0.6-0.7 by day, 0.2 at night in most zones." },
        { InputWeather, "Weather", 0.0f, 1.0f, "Any weather's intensity, 0..1 (0 below the engine's dead zone)." },
        { InputRain, "Rain", 0.0f, 1.0f, "The weather's intensity while it rains, 0 otherwise." },
        { InputSnow, "Snow", 0.0f, 1.0f, "The weather's intensity while it snows, 0 otherwise." },
        { InputSand, "Sand", 0.0f, 1.0f, "The weather's intensity in a sandstorm, 0 otherwise." },
    };

    struct Binding {
        uint32_t input;
        float from, to;
        uint32_t curve;
        float fade;
        float low, high;
    };

    SXC::Data::Table* s_table;
    int s_name, s_input, s_from, s_to, s_curve, s_fade, s_low, s_high;

    std::mutex s_mutex;
    uint32_t s_generation = ~0u;
    std::unordered_map<uint32_t, Binding> s_rows;

    SXC::Data::Schema MakeSchema() {
        SXC::Data::Schema s("Bindings", "DBFilesClient\\Bindings.cdbc");
        s.Description("Values from the world: a binding reads an input (wind, time of day, sky light, weather), maps From..To "
                      "through a curve onto 0..1 and that onto Low..High. Other tables' rows reference it by id (the particle "
                      "editor's overrides first; lights and sounds later).");
        s.Id();
        s.String("Name").Tooltip("For the editors' pickers (\"night\", \"strong wind\").");
        SXC::Data::Field& input = s.Enum("Input").Group("Input").Default(InputSkyLight).Tooltip("What the binding reads.");

        for (const InputInfo& i : kInputs) {
            input.Value(i.id, i.name);
        }

        s.Float("From").Group("Input").Tooltip("The input where the curve starts (0). Above To: the curve runs backwards (bright "
                                               "-> 0, dark -> 1).");
        s.Float("To").Group("Input").Default(1).Tooltip("The input where the curve ends (1).");
        s.Enum("Curve").Group("Input").Default(CurveLinear)
            .Value(CurveLinear, "linear")
            .Value(CurveSmooth, "smooth")
            .Value(CurveStep, "step")
            .Value(CurveWindow, "window")
            .Tooltip("linear / smooth: From -> 0, To -> 1. step: 0 or 1, switching halfway. window: 1 inside From..To, 0 outside, "
                     "the edges eased over Fade (the time of day wraps past midnight: From 20, To 6).");
        s.Float("Fade").Group("Input").Tooltip("window: how far inside the window (in the input's units) it takes to reach 1.");
        s.Float("Low").Group("Value").Tooltip("The binding's value at 0. For the particle editor: 0 = the model's own, 1 = the "
                                              "row's setting.");
        s.Float("High").Group("Value").Default(1).Tooltip("The binding's value at 1.");
        s.Text("Comment").Tooltip("Free text for the editor; never read.");
        return s;
    }

    // Under s_mutex.
    void Rebuild() {
        if (!s_table || s_table->Generation() == s_generation) {
            return;
        }

        s_generation = s_table->Generation();
        s_rows.clear();

        for (uint32_t i = 0; i < s_table->RowCount(); i++) {
            const SXC::Data::Row row = s_table->At(i);
            s_rows[row.Id()] = Binding{ row.Uint(s_input), row.Float(s_from), row.Float(s_to), row.Uint(s_curve),
                                        row.Float(s_fade), row.Float(s_low), row.Float(s_high) };
        }
    }

    float Luminance(const CImVector& c) {
        return (0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b) / 255.0f;
    }

    float Smooth(float t) {
        return t * t * (3.0f - 2.0f * t);
    }

    float Clamp01(float t) {
        return t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    }

    // The curve's 0..1 for an input.
    float Shape(const Binding& b, float x) {
        if (b.curve == CurveWindow) {
            float from = b.from, to = b.to;

            if (b.input == InputTimeOfDay && from > to) {   // wraps past midnight
                to += 24.0f;

                if (x < from) {
                    x += 24.0f;
                }
            }

            const float inside = std::min(x - from, to - x);   // negative outside

            if (b.fade <= 0.0f) {
                return inside >= 0.0f ? 1.0f : 0.0f;
            }

            return Smooth(Clamp01(inside / b.fade));
        }

        if (b.from == b.to) {
            return x >= b.from ? 1.0f : 0.0f;
        }

        const float t = Clamp01((x - b.from) / (b.to - b.from));

        switch (b.curve) {
            case CurveSmooth: return Smooth(t);
            case CurveStep: return t >= 0.5f ? 1.0f : 0.0f;
            default: return t;
        }
    }
}

namespace SXC::Bindings {
    const InputInfo* InputOf(uint32_t id) {
        for (const InputInfo& i : kInputs) {
            if (i.id == id) {
                return &i;
            }
        }

        return nullptr;
    }

    const InputInfo* InputList(uint32_t& count) {
        count = static_cast<uint32_t>(sizeof(kInputs) / sizeof(kInputs[0]));
        return kInputs;
    }

    const char* CurveName(uint32_t curve) {
        switch (curve) {
            case CurveLinear: return "linear";
            case CurveSmooth: return "smooth";
            case CurveStep: return "step";
            case CurveWindow: return "window";
            default: return "?";
        }
    }

    void Register() {
        if (s_table) {
            return;
        }

        s_table = Data::Register(MakeSchema());
        const Data::Schema& schema = s_table->GetSchema();
        s_name = schema.IndexOf("Name");
        s_input = schema.IndexOf("Input");
        s_from = schema.IndexOf("From");
        s_to = schema.IndexOf("To");
        s_curve = schema.IndexOf("Curve");
        s_fade = schema.IndexOf("Fade");
        s_low = schema.IndexOf("Low");
        s_high = schema.IndexOf("High");
    }

    Data::Table* Table() {
        return s_table;
    }

    float Read(uint32_t input, float x, float y, float z) {
        (void)z;

        switch (input) {
            case InputWind:
            case InputGust: {
                float wx = 0.0f, wy = 0.0f, gust = 0.0f;

                if (!SXC::Grass::WindAt(x, y, wx, wy, gust)) {
                    return 0.0f;
                }

                return input == InputWind ? std::sqrt(wx * wx + wy * wy) : gust;
            }
            case InputTimeOfDay:
                return DayNight::g_dnInfo.m_dayProgression * 24.0f;
            case InputSkyLight:
                return 0.5f * (Luminance(DayNight::g_dnInfo.m_bands.m_diffuse) + Luminance(DayNight::g_dnInfo.m_bands.m_ambient));
            case InputWeather:
            case InputRain:
            case InputSnow:
            case InputSand: {
                const Weather* weather = ::World::s_weather;

                if (!weather || weather->m_intensity <= kWeatherKnee) {
                    return 0.0f;
                }

                const uint32_t type = weather->GetType();

                if ((input == InputRain && type != 1) || (input == InputSnow && type != 2) || (input == InputSand && type != 3) ||
                    type == 0) {
                    return 0.0f;
                }

                return std::min((weather->m_intensity - kWeatherKnee) / (1.0f - kWeatherKnee), 1.0f);
            }
            default:
                return 0.0f;
        }
    }

    bool Value(uint32_t id, float x, float y, float z, float& value, float* input) {
        if (!s_table || !id) {
            return false;
        }

        Binding b;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            Rebuild();
            const auto found = s_rows.find(id);

            if (found == s_rows.end()) {
                return false;
            }

            b = found->second;
        }

        const float in = Read(b.input, x, y, z);

        if (input) {
            *input = in;
        }

        value = b.low + (b.high - b.low) * Shape(b, in);
        return true;
    }

    std::string NameOf(uint32_t id) {
        if (!s_table || !id) {
            return std::string();
        }

        const Data::Row row = s_table->Find(id);

        if (!row) {
            return std::string();
        }

        const std::string& name = row.String(s_name);
        return name.empty() ? "#" + std::to_string(id) : name;
    }
}
