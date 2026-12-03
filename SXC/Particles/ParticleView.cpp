#include "SXC/Particles/ParticleView.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#if defined(WOWDECOMP_RETAIL_MODELS)
#include "Engine/Source/Retail/LocalSource.h"
#include "Engine/Source/Retail/SourceContext.h"
#endif
#include "SXC/Api/sxc_world.h"
#include "SXC/Conditions/Bindings.h"
#include "SXC/Data/Data.h"
#include "SXC/Particles/ParticleOverrides.h"
#include "SXC/ThirdParty/imgui/imgui.h"
#include "SXC/Ui/Ui.h"
#include "SXC/World/World.h"
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Services/ParticleSystem2.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "WoW/Source/WorldClient/World.h"

namespace SXC::WorldApi {
    const sxc_world_api* Api();
}

namespace {
    using namespace SXC::ParticleOverrides;

    constexpr int kMaxAttachDepth = 4;

    bool g_draw = true;
    bool g_onlySelected = false;
    float g_range = 40.0f;
    const CM2Model* g_selected = nullptr;
    int g_emitter = -1;
    std::string g_status;
    std::string g_bindingStatus;
    C3Vector g_at;          // where the bindings' live values are read: the selected emitter, else the player
    bool g_atValid = false;

    struct Found {
        CM2Model* model;
        float distance;
    };

    bool Player(C3Vector& out) {
        const sxc_world_api* api = SXC::WorldApi::Api();
        sxc_world_snapshot s{};
        s.struct_size = sizeof(s);
        api->snapshot(&s);

        if (!s.in_world) {
            return false;
        }

        out = C3Vector(s.player_position.x, s.player_position.y, s.player_position.z);
        return true;
    }

    // Posed this scene frame, with emitters.
    bool Current(const CM2Model* model) {
        return model && model->m_boneMatrices && model->m_scene && model->m_shared && model->m_shared->m_data &&
            model->m_particleEmitters && model->m_shared->m_data->m_particles.m_count > 0 &&
            model->m_frameStamp == model->m_scene->m_frameStamp;
    }

    uint32_t EmitterCount(const CM2Model* model) {
        return model->m_shared->m_data->m_particles.m_count;
    }

    C3Vector EmitterAt(const CM2Model* model, uint32_t i) {
        const M2Particle& p = model->m_shared->m_data->m_particles[i];
        return p.m_position * model->m_boneMatrices[p.m_boneIndex] * model->m_scene->m_viewInv;
    }

    float Distance(const C3Vector& a, const C3Vector& b) {
        const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
        return std::sqrt(x * x + y * y + z * z);
    }

    void Collect(CM2Model* model, int depth, const C3Vector& player, std::vector<Found>& out) {
        if (!model || depth > kMaxAttachDepth) {
            return;
        }

        // Once each: the scene's list holds attached models too, and they're reached again through their parent.
        const bool listed = std::any_of(out.begin(), out.end(), [model](const Found& f) { return f.model == model; });

        if (!listed && Current(model)) {
            const float distance = Distance(EmitterAt(model, 0), player);

            if (distance <= g_range) {
                out.push_back(Found{ model, distance });
            }
        }

        for (CM2Model* child = model->m_attachList; child; child = child->m_attachNext) {
            Collect(child, depth + 1, player, out);
        }
    }

    const char* NameOf(const CM2Model* model) {
        return model->m_shared->m_fileNameWithoutPath ? model->m_shared->m_fileNameWithoutPath : model->m_shared->m_fileName;
    }

    // The emitter's texture name (empty: given by FileDataID only, or none).
    std::string TextureOf(const CM2Model* model, uint32_t i) {
        const M2Data* data = model->m_shared->m_data;
        uint32_t index = data->m_particles[i].m_textureIndex;

        if (index >= data->m_textures.m_count) {
            index &= 0x1F;   // a retail emitter packs three 5-bit indices
        }

        if (index >= data->m_textures.m_count || !data->m_textures[index].m_filename.m_count) {
            return std::string();
        }

        const M2Array<char>& name = data->m_textures[index].m_filename;
        std::string out(&name[0], name.m_count);

        while (!out.empty() && out.back() == '\0') {
            out.pop_back();
        }

#if defined(WOWDECOMP_RETAIL_MODELS)
        // A retail texture by FileDataID has a virtual name, "retail/<id>.blp": its path from the listfile (cached).
        const std::string prefix = Retail::SourcePrefix();

        if (out.size() > prefix.size() + 4 && _strnicmp(out.c_str(), prefix.c_str(), prefix.size()) == 0) {
            const std::string digits = out.substr(prefix.size(), out.size() - prefix.size() - 4);

            if (!digits.empty() && digits.find_first_not_of("0123456789") == std::string::npos) {
                static std::unordered_map<uint32_t, std::string> s_paths;
                const uint32_t id = static_cast<uint32_t>(std::strtoul(digits.c_str(), nullptr, 10));
                auto found = s_paths.find(id);

                if (found == s_paths.end()) {
                    std::string path;
                    found = s_paths.emplace(id, Retail::Source().PathOf(id, path) ? path : digits + " (not in the listfile)").first;
                }

                out = found->second;
            }
        }
#endif

        const size_t slash = out.find_last_of("\\/");
        return slash == std::string::npos ? out : out.substr(slash + 1);
    }

    // --- the table ------------------------------------------------------------------------------------------------------

    // The rows of one emitter of one model (indices into the table), or of every emitter (emitter < 0).
    void RowsOf(SXC::Data::Table& table, const std::string& key, int emitter, std::vector<uint32_t>& out) {
        out.clear();
        const int model = IndexOf(ColumnModel), index = IndexOf(ColumnEmitter);

        for (uint32_t i = 0; i < table.RowCount(); i++) {
            const SXC::Data::Row row = table.At(i);

            if ((emitter < 0 || row.Uint(index) == static_cast<uint32_t>(emitter)) && ModelKey(row.String(model).c_str()) == key) {
                out.push_back(i);
            }
        }
    }

    void RemoveRows(SXC::Data::Table& table, std::vector<uint32_t> rows) {
        std::sort(rows.begin(), rows.end());

        for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
            table.Remove(*it);
        }
    }

    // A new row for a setting, starting from what the emitter does now.
    void AddSetting(SXC::Data::Table& table, const std::string& key, uint32_t emitterIndex, const CParticleEmitter2* e, uint32_t field) {
        SXC::Data::Row row = table.Add();
        row.SetString(IndexOf(ColumnModel), 0, key.c_str());
        row.SetUint(IndexOf(ColumnEmitter), 0, emitterIndex);
        row.SetUint(IndexOf(ColumnField), 0, field);
        float v[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

        switch (field) {
            case FieldGravity: v[0] = e->m_params.m_gravity; break;
            case FieldGravityVector:   // world axes: the editor's own if it has one, else straight down at the model's strength
                for (int k = 0; k < 3; k++) {
                    v[k] = e->m_sxcOverride.worldGravity ? e->m_sxcOverride.worldGravityDir[k] * e->m_params.m_gravity
                                                         : (k == 2 ? -std::fabs(e->m_params.m_gravity) : 0.0f);
                }
                break;
            case FieldDynamicWind: v[0] = 1.0f; break;
            case FieldEmissionRate: v[0] = e->m_params.m_emissionRate; break;
            case FieldEmissionRateVariation: v[0] = e->m_params.m_emissionRateVariation; break;
            case FieldLife: v[0] = e->m_params.m_life; break;
            case FieldLifeVariation: v[0] = e->m_params.m_lifeVariation; break;
            case FieldSpeed: v[0] = e->m_params.m_speed; break;
            case FieldSpeedVariation: v[0] = e->m_params.m_variation; break;
            case FieldDrag: v[0] = e->m_drag; break;
            case FieldAirWind: v[0] = 1.0f; v[1] = 0.0f; break;   // the wind as it blows, the emitter's own drag
            default: break;
        }

        for (uint32_t k = 0; k < 4; k++) {
            row.SetFloat(IndexOf(ColumnValue), k, v[k]);
        }
    }

    // --- drawing over the world -----------------------------------------------------------------------------------------

    bool ToScreen(const C3Vector& p, ImVec2& out) {
        float x, y;

        if (!SXC::WorldApi::ToWindow(p.x, p.y, p.z, x, y)) {
            return false;
        }

        const ImVec2 size = ImGui::GetMainViewport()->Size;
        out = ImVec2(x * size.x, y * size.y);
        return true;
    }

    void DrawEmitters(const CM2Model* model, bool selected) {
        ImDrawList* draw = ImGui::GetBackgroundDrawList(ImGui::GetMainViewport());

        for (uint32_t i = 0; i < EmitterCount(model); i++) {
            ImVec2 p;

            if (!ToScreen(EmitterAt(model, i), p)) {
                continue;
            }

            const bool chosen = selected && static_cast<int>(i) == g_emitter;
            const ImU32 colour = chosen ? IM_COL32(255, 230, 60, 255) : selected ? IM_COL32(120, 220, 255, 220) : IM_COL32(120, 220, 255, 110);
            draw->AddCircle(p, chosen ? 9.0f : 6.0f, colour, 0, chosen ? 2.5f : 1.5f);

            if (selected) {
                char text[8];
                std::snprintf(text, sizeof(text), "%u", i);
                draw->AddText(ImVec2(p.x + 8.0f, p.y - 7.0f), colour, text);
            }
        }
    }

    // --- bindings -------------------------------------------------------------------------------------------------------

    // "x0.85 (sky light 0.23)": a binding's live value at g_at, or why there's none.
    std::string BindingNow(uint32_t id) {
        float value = 0.0f, input = 0.0f;

        if (!g_atValid) {
            return "not in the world";
        }

        if (!SXC::Bindings::Value(id, g_at.x, g_at.y, g_at.z, value, &input)) {
            return "missing";
        }

        SXC::Data::Table* bindings = SXC::Bindings::Table();
        const SXC::Data::Row row = bindings ? bindings->Find(id) : SXC::Data::Row();
        const SXC::Bindings::InputInfo* info = row ? SXC::Bindings::InputOf(row.Uint("Input")) : nullptr;
        char text[96];
        std::snprintf(text, sizeof(text), "x%.2f (%s %.2f)", value, info ? info->name : "?", input);
        return text;
    }

    // A setting row's binding: a combo of the Bindings table's rows, and its value now.
    void DrawBindingPicker(SXC::Data::Row& row) {
        SXC::Data::Table* bindings = SXC::Bindings::Table();
        const int column = IndexOf(ColumnBinding);
        const uint32_t bound = row.Uint(column);

        if (!bindings) {
            return;
        }

        std::string label = bound ? SXC::Bindings::NameOf(bound) : "always";

        if (bound && label.empty()) {
            label = "#" + std::to_string(bound) + " (missing)";
        }

        ImGui::SetNextItemWidth(130.0f);

        if (ImGui::BeginCombo("##binding", label.c_str())) {
            if (ImGui::Selectable("always", bound == 0)) {
                row.SetUint(column, 0, 0);
            }

            for (uint32_t i = 0; i < bindings->RowCount(); i++) {
                const SXC::Data::Row b = bindings->At(i);
                const std::string name = SXC::Bindings::NameOf(b.Id());
                ImGui::PushID(static_cast<int>(b.Id()));

                if (ImGui::Selectable(name.c_str(), bound == b.Id())) {
                    row.SetUint(column, 0, b.Id());
                }

                SXC::Ui::ItemTooltip("%s", BindingNow(b.Id()).c_str());
                ImGui::PopID();
            }

            ImGui::EndCombo();
        }

        SXC::Ui::ItemTooltip("How much this setting applies, by the world (a binding, below under Bindings): 0 = the model's own, "
                             "1 = this row's, blended between. Gravity and the winds: this row's x the binding. Off: the emitter "
                             "thinned out by it (1 = off) - torches lit at night are Off bound to a \"day\" binding. always: no "
                             "binding.");

        if (bound) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", BindingNow(bound).c_str());
        }
    }

    struct Preset {
        const char* name;
        uint32_t input;
        float from, to;
        uint32_t curve;
        float fade;
        const char* tooltip;
    };

    constexpr Preset kPresets[] = {
        { "day", SXC::Bindings::InputSkyLight, 0.25f, 0.4f, SXC::Bindings::CurveSmooth, 0.0f,
          "Sky light 0.25 -> 0.4: 0 at night, 1 by day (smooth). Off bound to it: lit at night only. Tune From / To by the live "
          "sky light." },
        { "night", SXC::Bindings::InputSkyLight, 0.4f, 0.25f, SXC::Bindings::CurveSmooth, 0.0f,
          "Sky light 0.4 -> 0.25: 0 by day, 1 at night." },
        { "night (clock)", SXC::Bindings::InputTimeOfDay, 20.0f, 6.0f, SXC::Bindings::CurveWindow, 1.0f,
          "1 from 20:00 to 6:00 on the sky's clock, an hour's fade at each end - the same everywhere, dark zones or not." },
        { "wind", SXC::Bindings::InputWind, 0.0f, 1.0f, SXC::Bindings::CurveLinear, 0.0f, "The wind's strength, 0 calm -> 1 strong." },
        { "strong wind", SXC::Bindings::InputWind, 0.5f, 1.0f, SXC::Bindings::CurveSmooth, 0.0f, "0 below half strength, 1 at full." },
        { "rain", SXC::Bindings::InputRain, 0.0f, 1.0f, SXC::Bindings::CurveLinear, 0.0f, "The rain's intensity." },
    };

    void AddBinding(SXC::Data::Table& table, const Preset* preset) {
        const SXC::Data::Schema& schema = table.GetSchema();
        SXC::Data::Row row = table.Add();
        const std::string name = preset ? preset->name : "binding " + std::to_string(row.Id());
        row.SetString(schema.IndexOf("Name"), 0, name.c_str());

        if (preset) {
            row.SetUint(schema.IndexOf("Input"), 0, preset->input);
            row.SetFloat(schema.IndexOf("From"), 0, preset->from);
            row.SetFloat(schema.IndexOf("To"), 0, preset->to);
            row.SetUint(schema.IndexOf("Curve"), 0, preset->curve);
            row.SetFloat(schema.IndexOf("Fade"), 0, preset->fade);
        }
    }

    void DrawBindings() {
        SXC::Data::Table* table = SXC::Bindings::Table();

        if (!table || !ImGui::CollapsingHeader("Bindings (values from the world)")) {
            return;
        }

        ImGui::TextWrapped("A binding reads the world (wind, time of day, sky light, weather) and gives a value: From..To of the "
                           "input through the curve onto Low..High. Setting rows pick one; one binding drives any number of "
                           "rows. Live values at %s.", g_atValid ? (g_emitter >= 0 ? "the selected emitter" : "you") : "-");
        ImGui::TextDisabled("Bindings: %u rows%s", table->RowCount(), table->HasChanges() ? ", unsaved changes" : "");
        ImGui::SameLine();
        ImGui::BeginDisabled(!table->HasChanges());

        if (ImGui::SmallButton("Save##bindings")) {
            std::string error;
            g_bindingStatus = table->Save(&error) ? "saved" : "not saved: " + error;
        }

        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!table->CanUndo());

        if (ImGui::SmallButton("Undo##bindings")) {
            table->Undo();
        }

        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!table->CanRedo());

        if (ImGui::SmallButton("Redo##bindings")) {
            table->Redo();
        }

        ImGui::EndDisabled();

        if (!g_bindingStatus.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", g_bindingStatus.c_str());
        }

        const SXC::Data::Schema& schema = table->GetSchema();
        const int nameColumn = schema.IndexOf("Name"), inputColumn = schema.IndexOf("Input"), fromColumn = schema.IndexOf("From"),
                  toColumn = schema.IndexOf("To"), curveColumn = schema.IndexOf("Curve"), fadeColumn = schema.IndexOf("Fade"),
                  lowColumn = schema.IndexOf("Low"), highColumn = schema.IndexOf("High");
        int remove = -1;

        if (table->RowCount() &&
            ImGui::BeginTable("bindings", 10, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit)) {
            for (const char* h : { "name", "input", "from", "to", "curve", "fade", "low", "high", "now", "" }) {
                ImGui::TableSetupColumn(h);
            }

            ImGui::TableHeadersRow();
            uint32_t inputCount = 0;
            const SXC::Bindings::InputInfo* inputs = SXC::Bindings::InputList(inputCount);

            for (uint32_t i = 0; i < table->RowCount(); i++) {
                SXC::Data::Row row = table->At(i);
                const SXC::Bindings::InputInfo* input = SXC::Bindings::InputOf(row.Uint(inputColumn));
                const float lo = input ? input->minimum : 0.0f, hi = input ? input->maximum : 1.0f, speed = (hi - lo) / 400.0f;
                ImGui::PushID(static_cast<int>(row.Id()));
                ImGui::TableNextRow();

                ImGui::TableNextColumn();
                char name[64];
                std::snprintf(name, sizeof(name), "%s", row.String(nameColumn).c_str());
                ImGui::SetNextItemWidth(110.0f);

                if (ImGui::InputText("##name", name, sizeof(name))) {
                    row.SetString(nameColumn, 0, name);
                }

                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(100.0f);

                if (ImGui::BeginCombo("##input", input ? input->name : "?")) {
                    for (uint32_t k = 0; k < inputCount; k++) {
                        if (ImGui::Selectable(inputs[k].name, input == &inputs[k])) {
                            row.SetUint(inputColumn, 0, inputs[k].id);
                        }

                        SXC::Ui::ItemTooltip("%s", inputs[k].tooltip);
                    }

                    ImGui::EndCombo();
                }

                if (input) {
                    SXC::Ui::ItemTooltip("%s", input->tooltip);
                }

                const auto drag = [&row](const char* id, int column, float speedOf, float minimum, float maximum, const char* tip) {
                    ImGui::TableNextColumn();
                    float v = row.Float(column);
                    ImGui::SetNextItemWidth(60.0f);

                    if (ImGui::DragFloat(id, &v, speedOf, minimum, maximum, "%.2f")) {
                        row.SetFloat(column, 0, v);
                    }

                    SXC::Ui::ItemTooltip("%s", tip);
                };

                drag("##from", fromColumn, speed, lo, hi, "The input where the curve starts (0). Above To: backwards.");
                drag("##to", toColumn, speed, lo, hi, "The input where the curve ends (1).");

                ImGui::TableNextColumn();
                const uint32_t curve = row.Uint(curveColumn);
                ImGui::SetNextItemWidth(80.0f);

                if (ImGui::BeginCombo("##curve", SXC::Bindings::CurveName(curve))) {
                    for (uint32_t c = SXC::Bindings::CurveLinear; c <= SXC::Bindings::CurveWindow; c++) {
                        if (ImGui::Selectable(SXC::Bindings::CurveName(c), curve == c)) {
                            row.SetUint(curveColumn, 0, c);
                        }
                    }

                    ImGui::EndCombo();
                }

                SXC::Ui::ItemTooltip("linear / smooth: From -> 0, To -> 1. step: 0 or 1, switching halfway. window: 1 inside From..To, "
                                     "0 outside, eased over Fade (the time of day wraps past midnight).");

                ImGui::BeginDisabled(curve != SXC::Bindings::CurveWindow);
                drag("##fade", fadeColumn, speed, 0.0f, hi - lo, "window: how far inside the window it takes to reach 1.");
                ImGui::EndDisabled();
                drag("##low", lowColumn, 0.01f, -10.0f, 10.0f, "The value at 0 (for a setting row: 0 = the model's own).");
                drag("##high", highColumn, 0.01f, -10.0f, 10.0f, "The value at 1 (for a setting row: 1 = the row's setting).");

                ImGui::TableNextColumn();
                ImGui::TextUnformatted(BindingNow(row.Id()).c_str());
                ImGui::TableNextColumn();

                if (ImGui::SmallButton("x")) {
                    remove = static_cast<int>(i);
                }

                SXC::Ui::ItemTooltip("Delete the binding (rows using it then apply fully, shown as missing).");
                ImGui::PopID();
            }

            ImGui::EndTable();
        }

        if (remove >= 0) {
            table->Remove(static_cast<uint32_t>(remove));
        }

        if (ImGui::Button("New binding")) {
            AddBinding(*table, nullptr);
        }

        for (const Preset& p : kPresets) {
            ImGui::SameLine();
            char label[48];
            std::snprintf(label, sizeof(label), "+ %s", p.name);

            if (ImGui::SmallButton(label)) {
                AddBinding(*table, &p);
            }

            SXC::Ui::ItemTooltip("%s", p.tooltip);
        }
    }

    // --- the panel's parts ----------------------------------------------------------------------------------------------

    void DrawTableState(SXC::Data::Table& table) {
        ImGui::TextDisabled("ParticleOverrides: %u rows%s", table.RowCount(), table.HasChanges() ? ", unsaved changes" : "");
        ImGui::SameLine();
        ImGui::BeginDisabled(!table.HasChanges());

        if (ImGui::SmallButton("Save")) {
            std::string error;
            g_status = table.Save(&error) ? "saved" : "not saved: " + error;
        }

        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!table.CanUndo());

        if (ImGui::SmallButton("Undo")) {
            table.Undo();
        }

        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!table.CanRedo());

        if (ImGui::SmallButton("Redo")) {
            table.Redo();
        }

        ImGui::EndDisabled();

        if (!Enabled()) {
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "Not applied: the setting Particles / Apply ParticleOverrides is off.");
        }

        if (!g_status.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", g_status.c_str());
        }
    }

    void DrawEmitterList(SXC::Data::Table& table, const CM2Model* model, const std::string& key) {
        const M2Data* data = model->m_shared->m_data;
        std::vector<uint32_t> rows;

        if (!ImGui::BeginTable("emitters", 8, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY,
                               ImVec2(0.0f, std::min(240.0f, 26.0f + 21.0f * EmitterCount(model))))) {
            return;
        }

        ImGui::TableSetupScrollFreeze(0, 1);

        for (const char* h : { "#", "texture", "bone", "rate /s", "live", "gravity", "wind", "changed" }) {
            ImGui::TableSetupColumn(h);
        }

        ImGui::TableHeadersRow();

        for (uint32_t i = 0; i < EmitterCount(model); i++) {
            const M2Particle& p = data->m_particles[i];
            const CParticleEmitter2* e = model->m_particleEmitters[i];

            if (!e) {
                continue;
            }

            RowsOf(table, key, static_cast<int>(i), rows);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(static_cast<int>(i));
            char label[16];
            std::snprintf(label, sizeof(label), "%u", i);

            if (ImGui::Selectable(label, g_emitter == static_cast<int>(i), ImGuiSelectableFlags_SpanAllColumns)) {
                g_emitter = static_cast<int>(i);
            }

            ImGui::PopID();
            const std::string texture = TextureOf(model, i);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(texture.empty() ? "(by id)" : texture.c_str());
            ImGui::TableNextColumn(); ImGui::Text("%u", p.m_boneIndex);
            ImGui::TableNextColumn(); ImGui::Text("%.1f", e->m_params.m_emissionRate);
            ImGui::TableNextColumn(); ImGui::Text("%u", static_cast<unsigned>(const_cast<CParticleEmitter2*>(e)->m_liveList.Count()));   // Count() isn't const
            ImGui::TableNextColumn();

            if (e->m_sxcOverride.worldGravity) {
                const float* d = e->m_sxcOverride.worldGravityDir;
                ImGui::Text("%.2f world (%.2f %.2f %.2f)", e->m_params.m_gravity, d[0], d[1], d[2]);
            } else if (e->m_sxcRetail.gravityVector) {
                ImGui::Text("%.2f emitter (%.2f %.2f %.2f)", e->m_params.m_gravity, e->m_sxcRetail.gravityDir[0], e->m_sxcRetail.gravityDir[1], e->m_sxcRetail.gravityDir[2]);
            } else {
                ImGui::Text("%.2f emitter down", e->m_params.m_gravity);
            }

            SXC::Ui::ItemTooltip("emitter: in the space the particles live in (turned with the bone for some emitters); world: the "
                                  "editor's, down is down.");

            ImGui::TableNextColumn();
            const bool dynamic = (e->m_sxcRetail.retail && (e->m_sxcRetail.flags & 0x80000000u)) || e->m_sxcOverride.wind;
            ImGui::TextUnformatted(e->m_sxcOverride.airWind ? "air" : dynamic ? "as retail" : (e->m_windTime > 0.0f ? "static" : "-"));
            ImGui::TableNextColumn();

            if (!rows.empty()) {
                ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "%u", static_cast<unsigned>(rows.size()));
            }
        }

        ImGui::EndTable();
    }

    void DrawSettings(SXC::Data::Table& table, const CM2Model* model, const std::string& key) {
        if (g_emitter < 0 || g_emitter >= static_cast<int>(EmitterCount(model)) || !model->m_particleEmitters[g_emitter]) {
            ImGui::TextDisabled("Select an emitter (the list, or its number over the world).");
            return;
        }

        const CParticleEmitter2* e = model->m_particleEmitters[g_emitter];
        std::vector<uint32_t> rows;
        RowsOf(table, key, g_emitter, rows);
        ImGui::SeparatorText("Emitter");
        ImGui::Text("#%d: %s", g_emitter, TextureOf(model, static_cast<uint32_t>(g_emitter)).c_str());
        ImGui::TextDisabled("now: rate %.1f/s, life %.2f s (+-%.2f), speed %.2f (x%.2f), gravity %.2f%s, drag %.2f", e->m_params.m_emissionRate,
                            e->m_params.m_life, e->m_params.m_lifeVariation, e->m_params.m_speed, e->m_params.m_variation, e->m_params.m_gravity,
                            e->m_sxcOverride.worldGravity ? " (world)" : e->m_sxcRetail.gravityVector ? " (emitter, sideways)" : " (emitter, down)", e->m_drag);
        ImGui::TextDisabled("particles live in %s", (e->m_flags & 0x200) ? "the emitter's space (they move with it)" : "the world (or the model's frame)");

        const int fieldColumn = IndexOf(ColumnField), valueColumn = IndexOf(ColumnValue), flagsColumn = IndexOf(ColumnFlags);
        std::vector<uint32_t> remove;
        uint32_t present = 0;

        for (uint32_t index : rows) {
            SXC::Data::Row row = table.At(index);
            const FieldInfo* info = InfoOf(row.Uint(fieldColumn));
            ImGui::PushID(static_cast<int>(row.Id()));
            bool on = !(row.Uint(flagsColumn) & kFlagDisabled);

            if (ImGui::Checkbox("##on", &on)) {
                row.SetUint(flagsColumn, 0, on ? row.Uint(flagsColumn) & ~kFlagDisabled : row.Uint(flagsColumn) | kFlagDisabled);
            }

            SXC::Ui::ItemTooltip("Applied; off: kept but not applied (work in progress).");
            ImGui::SameLine();

            if (!info) {
                ImGui::TextDisabled("unknown setting %u", row.Uint(fieldColumn));
            } else {
                present |= 1u << info->id;
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(info->name);
                SXC::Ui::ItemTooltip("%s", info->tooltip);

                if (info->values) {
                    float v[4];

                    for (uint32_t k = 0; k < 4; k++) {
                        v[k] = row.Float(valueColumn, k);
                    }

                    ImGui::SameLine(190.0f);
                    ImGui::SetNextItemWidth(info->values == 1 ? 160.0f : 260.0f);
                    const float speed = (info->maximum - info->minimum) / 400.0f;
                    bool changed = info->values == 1   ? ImGui::DragFloat("##v", v, speed, info->minimum, info->maximum, "%.3f")
                                   : info->values == 2 ? ImGui::DragFloat2("##v", v, speed, info->minimum, info->maximum, "%.3f")
                                                       : ImGui::DragFloat3("##v", v, speed, info->minimum, info->maximum, "%.3f");

                    if (changed) {
                        for (uint32_t k = 0; k < info->values; k++) {
                            row.SetFloat(valueColumn, k, v[k]);
                        }
                    }
                }

                ImGui::SameLine(info->values == 0 ? 190.0f : (info->values == 1 ? 360.0f : 460.0f));
                DrawBindingPicker(row);
            }

            ImGui::SameLine();

            if (ImGui::SmallButton("x")) {
                remove.push_back(index);
            }

            SXC::Ui::ItemTooltip("Delete: the model's own value again.");
            ImGui::PopID();
        }

        if (!remove.empty()) {
            RemoveRows(table, remove);
        }

        // Add a setting: the ones the emitter hasn't got yet.
        uint32_t count = 0;
        const FieldInfo* fields = FieldList(count);
        ImGui::SetNextItemWidth(220.0f);

        if (ImGui::BeginCombo("##add", "add setting...")) {
            for (uint32_t i = 0; i < count; i++) {
                if (present & (1u << fields[i].id)) {
                    continue;
                }

                if (ImGui::Selectable(fields[i].name)) {
                    AddSetting(table, key, static_cast<uint32_t>(g_emitter), e, fields[i].id);
                }

                SXC::Ui::ItemTooltip("%s", fields[i].tooltip);
            }

            ImGui::EndCombo();
        }

        ImGui::SameLine();
        ImGui::BeginDisabled(rows.empty());

        if (ImGui::Button("Restore emitter")) {
            RemoveRows(table, rows);
        }

        SXC::Ui::ItemTooltip("Deletes this emitter's rows: the model's own emitter again.");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(rows.empty());

        if (ImGui::Button("Restore model")) {
            std::vector<uint32_t> all;
            RowsOf(table, key, -1, all);
            RemoveRows(table, all);
        }

        SXC::Ui::ItemTooltip("Deletes the rows of every emitter of this model.");
        ImGui::EndDisabled();
    }
}

namespace SXC::ParticleView {
    static void DrawBody() {
        ImGui::TextWrapped("The models with particles near you; their emitters are circled over the world (the selected model's "
                           "numbered). Change only what you need: each setting you add is a row of ParticleOverrides, deleting it "
                           "restores the model's own.");
        SXC::Data::Table* table = SXC::ParticleOverrides::Table();

        if (!table) {
            ImGui::TextDisabled("The ParticleOverrides table isn't registered.");
            return;
        }

        DrawTableState(*table);
        ImGui::Checkbox("draw in the world", &g_draw);
        ImGui::SameLine();
        ImGui::Checkbox("only the selected", &g_onlySelected);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(200.0f);
        ImGui::SliderFloat("within (yd)##particles", &g_range, 5.0f, 300.0f, "%.0f");

        C3Vector player;
        const CM2Scene* scene = World::s_m2Scene;

        if (!scene || !Player(player)) {
            ImGui::TextDisabled("Not in the world.");
            return;
        }

        g_at = player;
        g_atValid = true;

        std::vector<Found> found;

        for (CM2Model* model = scene->m_modelList; model; model = model->m_sceneNext) {
            Collect(model, 0, player, found);
        }

        std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.distance < b.distance; });
        bool selectedFound = false;

        for (const Found& f : found) {
            selectedFound |= f.model == g_selected;
        }

        if (!selectedFound) {
            g_selected = found.empty() ? nullptr : found.front().model;
            g_emitter = -1;
        }

        if (g_draw) {
            for (const Found& f : found) {
                if (!g_onlySelected || f.model == g_selected) {
                    DrawEmitters(f.model, f.model == g_selected);
                }
            }
        }

        ImGui::SeparatorText("Near you (in view)");

        if (found.empty()) {
            ImGui::TextDisabled("No model with particles within %.0f yd in view.", g_range);
            return;
        }

        std::vector<uint32_t> rows;

        if (ImGui::BeginTable("models", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY,
                              ImVec2(0.0f, std::min(200.0f, 26.0f + 21.0f * found.size())))) {
            ImGui::TableSetupScrollFreeze(0, 1);

            for (const char* h : { "model", "yd", "emitters", "changed" }) {
                ImGui::TableSetupColumn(h);
            }

            ImGui::TableHeadersRow();

            for (const Found& f : found) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(f.model);

                if (ImGui::Selectable(NameOf(f.model), f.model == g_selected, ImGuiSelectableFlags_SpanAllColumns)) {
                    if (g_selected != f.model) {
                        g_emitter = -1;
                    }

                    g_selected = f.model;
                }

                ImGui::PopID();
                ImGui::TableNextColumn(); ImGui::Text("%.1f", f.distance);
                ImGui::TableNextColumn(); ImGui::Text("%u", EmitterCount(f.model));
                ImGui::TableNextColumn();
                RowsOf(*table, ModelKey(f.model->m_shared->m_fileName), -1, rows);

                if (!rows.empty()) {
                    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "%u", static_cast<unsigned>(rows.size()));
                }
            }

            ImGui::EndTable();
        }

        if (!g_selected) {
            return;
        }

        if (g_emitter >= 0 && g_emitter < static_cast<int>(EmitterCount(g_selected))) {
            g_at = EmitterAt(g_selected, static_cast<uint32_t>(g_emitter));
        }

        const std::string key = ModelKey(g_selected->m_shared->m_fileName);
        ImGui::SeparatorText("Selected");
        ImGui::TextWrapped("%s", g_selected->m_shared->m_fileName);
        DrawEmitterList(*table, g_selected, key);
        DrawSettings(*table, g_selected, key);
    }

    void DrawPanel(void*) {
        g_atValid = false;
        DrawBody();
        ImGui::Spacing();
        DrawBindings();
    }
}
