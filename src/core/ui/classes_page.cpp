// The Classes page and its live source.
#include "ui/pages.hpp"

#include <imgui.h>

#include <algorithm>
#include <cinttypes>
#include <cstring>

namespace sonar::ui {
namespace {

class LiveClasses final : public ClassesSource {
  public:
    void want(bool on) override { render::classes_want(render::classes_want_page, on); }

    bool summary(ClassesSummary& out) override {
        return render::classes_read(
            [](void* user, const render::ClassesSnapshot& s) {
                ClassesSummary& to = *static_cast<ClassesSummary*>(user);
                std::memcpy(to.counts, s.counts, sizeof to.counts);
                to.row_count = s.row_count;
                to.unshaped = s.unshaped;
                to.unnamed = s.unnamed;
                to.rules = s.rules;
                to.bad_lines = s.bad_lines;
                to.loading = s.loading;
                to.serial = s.serial;
            },
            &out);
    }

    uint32_t rows(uint32_t first, uint32_t count, render::ClassesRow* out) override {
        struct Copy {
            uint32_t first, count;
            render::ClassesRow* out;
            uint32_t copied = 0;
        } copy{first, count, out};
        (void)render::classes_read(
            [](void* user, const render::ClassesSnapshot& s) {
                Copy& c = *static_cast<Copy*>(user);
                if (c.first >= s.row_count)
                    return;
                c.copied = std::min(c.count, s.row_count - c.first);
                std::memcpy(c.out, s.rows.data() + c.first, sizeof *c.out * c.copied);
            },
            &copy);
        return copy.copied;
    }

    uint32_t hidden() override { return render::classes_hidden(); }
    void set_hidden(uint32_t mask) override { render::classes_set_hidden(mask); }
    void reload() override { render::classes_reload(); }
};

} // namespace

ClassesSource& live_classes() {
    static LiveClasses source;
    return source;
}

void ClassesPage::draw(ClassesSource& source) {
    ClassesSummary& s = summary_;
    if (!source.summary(s)) {
        ImGui::TextDisabled("Classing the next frame.");
        return;
    }

    ImGui::Text("Frame %" PRIu64 ": %u draws", s.serial, s.row_count);
    const uint32_t hidden = source.hidden();
    if (ImGui::BeginTable("counts", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Class");
        ImGui::TableSetupColumn("Draws");
        ImGui::TableSetupColumn("Hide");
        ImGui::TableHeadersRow();
        for (uint32_t cls = 0; cls < render::class_count; ++cls) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(render::class_name(cls));
            ImGui::TableNextColumn();
            ImGui::Text("%u", s.counts[cls]);
            ImGui::TableNextColumn();
            if (cls == SL_DRAW_CLASS_UNKNOWN)
                continue; // never hidden
            ImGui::PushID(static_cast<int>(cls));
            bool hide = (hidden >> cls) & 1u;
            if (ImGui::Checkbox("##hide", &hide))
                source.set_hidden(hide ? hidden | (1u << cls) : hidden & ~(1u << cls));
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::Text("Classed without a shape: %u; textures with no name: %u", s.unshaped, s.unnamed);
    ImGui::Text("Rules: %u loaded, %u bad lines%s", s.rules, s.bad_lines, s.loading ? ", loading" : "");
    ImGui::SameLine();
    if (ImGui::Button("Reload"))
        source.reload();

    ImGui::SeparatorText("Draws");
    constexpr ImGuiTableFlags flags =
        ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_SizingFixedFit;
    const float line = ImGui::GetTextLineHeightWithSpacing();
    const float height = std::max(ImGui::GetContentRegionAvail().y, line * 8.0f);
    if (!ImGui::BeginTable("draws", 7, flags, ImVec2(0.0f, height)))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Draw");
    ImGui::TableSetupColumn("View");
    ImGui::TableSetupColumn("Class");
    ImGui::TableSetupColumn("Reason");
    ImGui::TableSetupColumn("Flags");
    ImGui::TableSetupColumn("Texture");
    ImGui::TableSetupColumn("Rule");
    ImGui::TableHeadersRow();
    // Only the rows shown are copied, a chunk at a time: a frame of thousands of draws costs the rows on screen.
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(s.row_count));
    while (clipper.Step()) {
        for (uint32_t first = static_cast<uint32_t>(clipper.DisplayStart);
             first < static_cast<uint32_t>(clipper.DisplayEnd); first += chunk) {
            const uint32_t want = std::min(chunk, static_cast<uint32_t>(clipper.DisplayEnd) - first);
            const uint32_t got = source.rows(first, want, rows_);
            for (uint32_t i = 0; i < want; ++i) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (i >= got) { // a newer frame has fewer draws
                    ImGui::TextDisabled("-");
                    continue;
                }
                const render::ClassesRow& row = rows_[i];
                ImGui::Text("%u", row.draw);
                ImGui::TableNextColumn();
                ImGui::Text("%u", row.view);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(render::class_name(row.cls));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(render::class_reason_name(row.reason));
                ImGui::TableNextColumn();
                render::class_flags_text(row.flags, flags_);
                ImGui::TextUnformatted(flags_);
                ImGui::TableNextColumn();
                if (row.name[0]) {
                    ImGui::PushID(static_cast<int>(first + i));
                    if (ImGui::SmallButton("Copy"))
                        ImGui::SetClipboardText(row.name);
                    ImGui::PopID();
                    ImGui::SameLine();
                    ImGui::TextUnformatted(row.name);
                } else {
                    ImGui::TextDisabled("-");
                }
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.rule[0] ? row.rule : "-");
            }
        }
    }
    ImGui::EndTable();
}

} // namespace sonar::ui
