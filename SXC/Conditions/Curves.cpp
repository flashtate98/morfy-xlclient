#include "SXC/Conditions/Curves.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "SXC/Data/Data.h"
#include "SXC/Grass/Grass.h"
#include "WoW/Source/WorldClient/DayNight__DNInfo.h"
#include "WoW/Source/WorldClient/MapWeather.h"
#include "WoW/Source/WorldClient/World.h"

namespace {
    using namespace SXC::Curves;

    constexpr float kWeatherKnee = 0.25f;   // the engine's dead zone (SXC/World)

    constexpr InputInfo kInputs[] = {
        { InputWind, "Wind", 0.0f, 2.0f, false, true, "The wind's strength where the thing is: 0 calm, 1 a strong wind, more in "
                                                      "storms (our wind, sheltered under roofs and in lees). 0 where the mod sends "
                                                      "no wind." },
        { InputGust, "Gust", 0.0f, 1.0f, false, true, "The gust passing where the thing is, 0..1." },
        { InputTimeOfDay, "Time of day", 0.0f, 24.0f, true, false, "Hours, 0..24, on the sky's clock - the time the sky shows here "
                                                                   "(pinned or shifted per place). Wraps: after the last key the "
                                                                   "curve runs on to the first." },
        { InputSkyLight, "Sky light", 0.0f, 1.0f, false, false, "How bright the world light is, 0..1 (the light bands' diffuse and "
                                                                "ambient): follows the zone's light, so a dark zone counts as night "
                                                                "by day too." },
        { InputWeather, "Weather", 0.0f, 1.0f, false, false, "Any weather's intensity, 0..1 (0 below the engine's dead zone)." },
        { InputRain, "Rain", 0.0f, 1.0f, false, false, "The weather's intensity while it rains, 0 otherwise." },
        { InputSnow, "Snow", 0.0f, 1.0f, false, false, "The weather's intensity while it snows, 0 otherwise." },
        { InputSand, "Sand", 0.0f, 1.0f, false, false, "The weather's intensity in a sandstorm, 0 otherwise." },
    };

    struct Key {
        float at, factor;
        uint32_t ease;
    };

    struct Curve {
        uint32_t input = 0;
        std::vector<Key> keys;   // sorted by `at`
    };

    SXC::Data::Table* s_curves;
    SXC::Data::Table* s_keys;
    int s_name, s_input, s_keyCurve, s_keyAt, s_keyFactor, s_keyEase;

    std::mutex s_mutex;
    uint32_t s_curveGeneration = ~0u, s_keyGeneration = ~0u;
    std::unordered_map<uint32_t, Curve> s_cache;

    SXC::Data::Schema CurveSchema() {
        SXC::Data::Schema s("Curves", "DBFilesClient\\Curves.cdbc");
        s.Description("Values from the world: a curve reads one input (wind, time of day, sky light, weather) and turns it into a "
                      "factor by its keys (CurveKeys). Particle lines multiply a property by a curve; lights and sounds later.");
        s.Id();
        s.String("Name").Tooltip("For the editors (\"fade in rain\", \"at night\").");
        SXC::Data::Field& input = s.Enum("Input").Default(InputRain).Tooltip("What the curve reads.");

        for (const InputInfo& i : kInputs) {
            input.Value(i.id, i.name);
        }

        s.Text("Comment").Tooltip("Free text for the editor; never read.");
        return s;
    }

    SXC::Data::Schema KeySchema() {
        SXC::Data::Schema s("CurveKeys", "DBFilesClient\\CurveKeys.cdbc");
        s.Description("A curve's keys, one row each: at this input the curve gives this factor; Ease says how it gets to the next "
                      "key. Before the first key and after the last the curve holds the end factor; the time of day wraps.");
        s.Id();
        s.ForeignKey("Curve", "Curves").Tooltip("The curve the key belongs to.");
        s.Float("At").Tooltip("The input (hours for the time of day).");
        s.Float("Factor").Default(1).Tooltip("The curve's factor there (1 = unchanged).");
        s.Enum("Ease").Value(EaseLinear, "linear").Value(EaseSmooth, "ease").Value(EaseStep, "step")
            .Tooltip("To the next key: straight, eased at both ends, or holding this factor until the next key.");
        return s;
    }

    // Under s_mutex.
    void Rebuild() {
        if (!s_curves || !s_keys || (s_curves->Generation() == s_curveGeneration && s_keys->Generation() == s_keyGeneration)) {
            return;
        }

        s_curveGeneration = s_curves->Generation();
        s_keyGeneration = s_keys->Generation();
        s_cache.clear();

        for (uint32_t i = 0; i < s_curves->RowCount(); i++) {
            const SXC::Data::Row row = s_curves->At(i);
            s_cache[row.Id()].input = row.Uint(s_input);
        }

        for (uint32_t i = 0; i < s_keys->RowCount(); i++) {
            const SXC::Data::Row row = s_keys->At(i);
            const auto found = s_cache.find(row.Uint(s_keyCurve));

            if (found != s_cache.end() && std::isfinite(row.Float(s_keyAt)) && std::isfinite(row.Float(s_keyFactor))) {
                found->second.keys.push_back(Key{ row.Float(s_keyAt), row.Float(s_keyFactor), row.Uint(s_keyEase) });
            }
        }

        for (auto& [id, curve] : s_cache) {
            std::stable_sort(curve.keys.begin(), curve.keys.end(), [](const Key& a, const Key& b) { return a.at < b.at; });
        }
    }

    float Luminance(const CImVector& c) {
        return (0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b) / 255.0f;
    }

    float Segment(const Key& a, float bAt, float bFactor, float x) {
        const float span = bAt - a.at;
        float t = span > 0.0f ? (x - a.at) / span : 1.0f;
        t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);

        if (a.ease == EaseStep) {
            t = t < 1.0f ? 0.0f : 1.0f;
        } else if (a.ease == EaseSmooth) {
            t = t * t * (3.0f - 2.0f * t);
        }

        return a.factor + (bFactor - a.factor) * t;
    }

    float Evaluate(const Curve& c, float x) {
        const std::vector<Key>& k = c.keys;

        if (k.empty()) {
            return 1.0f;
        }

        if (k.size() == 1) {
            return k[0].factor;
        }

        const InputInfo* info = InputOf(c.input);

        if (info && info->wraps) {
            const float period = info->maximum - info->minimum;

            for (size_t i = 0; i + 1 < k.size(); i++) {
                if (x >= k[i].at && x <= k[i + 1].at) {
                    return Segment(k[i], k[i + 1].at, k[i + 1].factor, x);
                }
            }

            // Between the last key and the first, across the wrap.
            return Segment(k.back(), k.front().at + period, k.front().factor, x < k.front().at ? x + period : x);
        }

        if (x <= k.front().at) {
            return k.front().factor;
        }

        if (x >= k.back().at) {
            return k.back().factor;
        }

        for (size_t i = 0; i + 1 < k.size(); i++) {
            if (x <= k[i + 1].at) {
                return Segment(k[i], k[i + 1].at, k[i + 1].factor, x);
            }
        }

        return 1.0f;
    }
}

namespace SXC::Curves {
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

    void Register() {
        if (s_curves) {
            return;
        }

        s_curves = Data::Register(CurveSchema());
        s_keys = Data::Register(KeySchema());
        s_name = s_curves->GetSchema().IndexOf("Name");
        s_input = s_curves->GetSchema().IndexOf("Input");
        s_keyCurve = s_keys->GetSchema().IndexOf("Curve");
        s_keyAt = s_keys->GetSchema().IndexOf("At");
        s_keyFactor = s_keys->GetSchema().IndexOf("Factor");
        s_keyEase = s_keys->GetSchema().IndexOf("Ease");
    }

    Data::Table* CurveTable() {
        return s_curves;
    }

    Data::Table* KeyTable() {
        return s_keys;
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

                if (type == 0 || (input == InputRain && type != 1) || (input == InputSnow && type != 2) || (input == InputSand && type != 3)) {
                    return 0.0f;
                }

                return std::min((weather->m_intensity - kWeatherKnee) / (1.0f - kWeatherKnee), 1.0f);
            }
            default:
                return 0.0f;
        }
    }

    float Factor(uint32_t id, float x, float y, float z, float* input) {
        if (!s_curves || !id) {
            return 1.0f;
        }

        std::lock_guard<std::mutex> lock(s_mutex);
        Rebuild();
        const auto found = s_cache.find(id);

        if (found == s_cache.end()) {
            return 1.0f;
        }

        const float in = Read(found->second.input, x, y, z);

        if (input) {
            *input = in;
        }

        return Evaluate(found->second, in);
    }

    std::string NameOf(uint32_t id) {
        if (!s_curves || !id) {
            return std::string();
        }

        const Data::Row row = s_curves->Find(id);

        if (!row) {
            return std::string();
        }

        const std::string& name = row.String(s_name);
        return name.empty() ? "#" + std::to_string(id) : name;
    }
}
