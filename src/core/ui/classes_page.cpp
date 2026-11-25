// SPDX-License-Identifier: GPL-3.0-or-later
// The Classes page and its live source.
#include "ui/pages.hpp"

#include "ui/rml_system.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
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

void ClassesPage::write(Markup& m, ClassesSource& source) {
    ClassesSummary& s = summary_;
    got_ = 0;
    if (!source.summary(s)) {
        m.leaf("div", "cl-wait", "lines");
        m.raw("<div class=\"line\">Classing the next frame.</div>");
        return;
    }
    if (first_ >= s.row_count)
        first_ = s.row_count ? (s.row_count - 1) / chunk * chunk : 0;

    // Each class's draws, and its switch.
    m.open("div", "cl-classes", "section");
    m.leaf("h2", nullptr, nullptr);
    m.format("Frame %" PRIu64 ": %u draws", s.serial, s.row_count);
    m.open("div", "cl-classes-box", "box");
    m.open("table", "cl-counts", "t");
    m.leaf("tr", "cl-counts-head", nullptr);
    m.raw("<th>Class</th><th class=\"n\">Draws</th><th>Hide</th>");
    const uint32_t hidden = source.hidden();
    char id[24], value[16];
    for (uint32_t cls = 0; cls < render::class_count; ++cls) {
        std::snprintf(id, sizeof id, "cl-c%u", cls);
        const bool hides = cls != SL_DRAW_CLASS_UNKNOWN; // never hidden
        if (hides) {
            std::snprintf(value, sizeof value, "%u", cls);
            m.stop("tr", id, nullptr, action_stop(StopKind::toggle, "hide", value));
        } else {
            m.leaf("tr", id, nullptr);
        }
        m.raw("<td>");
        m.text(render::class_name(cls));
        m.format("</td><td class=\"n\">%u</td><td class=\"n\">", s.counts[cls]);
        if (hides)
            m.format("<div class=\"switch%s\" id=\"cl-sw%u\"><div class=\"knob\"></div></div>",
                     (hidden >> cls) & 1u ? " on" : "", cls);
        m.raw("</td>");
    }
    m.close();
    m.close();
    m.leaf("div", "cl-counts-lines", "lines");
    m.format("<div class=\"line\">Classed without a shape: %u; textures with no name: %u</div>", s.unshaped, s.unnamed);
    m.format("<div class=\"line\">Rules: %u loaded, %u bad lines%s</div>", s.rules, s.bad_lines,
             s.loading ? ", loading" : "");
    m.stop("div", "cl-reload", "btn small", action_stop(StopKind::button, "reload", nullptr));
    m.raw("Reload");
    m.close();

    // The frame's draws, a chunk at a time: only the rows shown are copied.
    m.open("div", "cl-draws", "section");
    m.leaf("h2", nullptr, nullptr);
    m.raw("Draws");
    m.open("div", "cl-draws-box", "box");
    m.open("table", "cl-rows", "t");
    m.leaf("tr", "cl-rows-head", nullptr);
    m.raw("<th class=\"n\">Draw</th><th class=\"n\">View</th><th>Class</th><th>Reason</th><th>Flags</th>"
          "<th>Texture</th><th>Rule</th>");
    const uint32_t want = s.row_count > first_ ? std::min(chunk, s.row_count - first_) : 0;
    got_ = want ? source.rows(first_, want, rows_) : 0;
    for (uint32_t i = 0; i < got_; ++i) {
        const render::ClassesRow& row = rows_[i];
        std::snprintf(id, sizeof id, "cl-d%u", i);
        if (row.name[0]) {
            std::snprintf(value, sizeof value, "%u", first_ + i);
            m.stop("tr", id, nullptr, action_stop(StopKind::button, "copy", value));
        } else {
            m.leaf("tr", id, nullptr);
        }
        render::class_flags_text(row.flags, flags_);
        m.format("<td class=\"n\">%u</td><td class=\"n\">%u</td><td>%s</td><td>%s</td><td class=\"dim\">", row.draw,
                 row.view, render::class_name(row.cls), render::class_reason_name(row.reason));
        m.text(flags_);
        m.raw("</td>");
        if (row.name[0]) {
            m.raw("<td class=\"m\">");
            m.text(row.name);
            m.format(" <span class=\"btn small\" id=\"cl-copy%u\" data-act=\"copy\" data-v=\"%u\">Copy</span></td>", i,
                     first_ + i);
        } else {
            m.raw("<td class=\"dim\">-</td>");
        }
        m.raw("<td>");
        m.text(row.rule[0] ? row.rule : "-");
        m.raw("</td>");
    }
    m.close();
    m.close();
    m.open("div", "cl-pager", "pager");
    m.stop("div", "cl-prev", first_ > 0 ? "btn small" : "btn small off",
           action_stop(StopKind::button, "prev", nullptr));
    m.raw("Previous");
    m.stop("div", "cl-next", first_ + chunk < s.row_count ? "btn small" : "btn small off",
           action_stop(StopKind::button, "next", nullptr));
    m.raw("Next");
    m.leaf("span", "cl-range", "range");
    if (got_)
        m.format("rows %u&#x2013;%u of %u", first_ + 1, first_ + got_, s.row_count);
    else
        m.raw("No draws");
    m.close();
    m.close();
}

bool ClassesPage::act(const char* act, const char* value, ClassesSource& source, RmlSystem& system) {
    if (std::strcmp(act, "hide") == 0) {
        const uint32_t cls = static_cast<uint32_t>(std::strtoul(value, nullptr, 10));
        if (cls < render::class_count && cls != SL_DRAW_CLASS_UNKNOWN)
            source.set_hidden(source.hidden() ^ (1u << cls));
        return true;
    }
    if (std::strcmp(act, "reload") == 0) {
        source.reload();
        return true;
    }
    if (std::strcmp(act, "copy") == 0) {
        const uint32_t index = static_cast<uint32_t>(std::strtoul(value, nullptr, 10));
        if (index >= first_ && index - first_ < got_ && rows_[index - first_].name[0])
            system.copy(rows_[index - first_].name);
        return true;
    }
    if (std::strcmp(act, "prev") == 0) {
        first_ = first_ >= chunk ? first_ - chunk : 0;
        return true;
    }
    if (std::strcmp(act, "next") == 0) {
        if (first_ + chunk < summary_.row_count)
            first_ += chunk;
        return true;
    }
    return false;
}

} // namespace sonar::ui
