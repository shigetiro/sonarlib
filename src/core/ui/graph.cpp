// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's line graph (ui/graph.hpp).
#include "ui/graph.hpp"

#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementInstancer.h>
#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/Geometry.h>
#include <RmlUi/Core/Mesh.h>
#include <RmlUi/Core/PropertyIdSet.h>
#include <RmlUi/Core/RenderManager.h>

#include <cmath>
#include <cstring>

namespace sonar::ui {
namespace {

constexpr uint32_t max_points = 1024;

class Graph final : public Rml::Element {
  public:
    explicit Graph(const Rml::String& name) : Rml::Element(name) {}

    void set(const float* points, uint32_t count, float top) {
        count = count < max_points ? count : max_points;
        if (count == count_ && top == top_ && std::memcmp(points, points_, count * sizeof(float)) == 0)
            return;
        std::memcpy(points_, points, count * sizeof(float));
        count_ = count;
        top_ = top;
        dirty_ = true;
    }

  protected:
    void OnRender() override {
        if (dirty_)
            generate();
        geometry_.Render(GetAbsoluteOffset(Rml::BoxArea::Content));
    }
    void OnResize() override { dirty_ = true; }
    void OnPropertyChange(const Rml::PropertyIdSet& changed) override {
        Rml::Element::OnPropertyChange(changed);
        if (changed.Contains(Rml::PropertyId::Color) || changed.Contains(Rml::PropertyId::Opacity))
            dirty_ = true;
    }

  private:
    void quad(Rml::Mesh& mesh, Rml::Vector2f a, Rml::Vector2f b, Rml::Vector2f c, Rml::Vector2f d,
              Rml::ColourbPremultiplied ca, Rml::ColourbPremultiplied cb) {
        const int base = static_cast<int>(mesh.vertices.size());
        mesh.vertices.push_back(Rml::Vertex{a, ca, {}});
        mesh.vertices.push_back(Rml::Vertex{b, ca, {}});
        mesh.vertices.push_back(Rml::Vertex{c, cb, {}});
        mesh.vertices.push_back(Rml::Vertex{d, cb, {}});
        for (const int i : {0, 1, 2, 0, 2, 3})
            mesh.indices.push_back(base + i);
    }

    void generate() {
        dirty_ = false;
        Rml::Mesh mesh = geometry_.Release(Rml::Geometry::ReleaseMode::ClearMesh);
        const Rml::Vector2f size = GetBox().GetSize(Rml::BoxArea::Content);
        if (count_ >= 2 && size.x > 0 && size.y > 0 && top_ > 0) {
            const Rml::ComputedValues& computed = GetComputedValues();
            const Rml::Colourb color = computed.color();
            const float opacity = computed.opacity();
            const Rml::ColourbPremultiplied line = color.ToPremultiplied(opacity);
            const Rml::ColourbPremultiplied fill = color.ToPremultiplied(opacity * 0.16f);
            const Rml::ColourbPremultiplied none = color.ToPremultiplied(0.0f);
            const Rml::Context* context = GetContext();
            const float half = 0.75f * (context ? context->GetDensityIndependentPixelRatio() : 1.0f);
            const auto at = [&](uint32_t i) {
                const float v = points_[i] < 0 ? 0 : points_[i] > top_ ? top_ : points_[i];
                return Rml::Vector2f(size.x * static_cast<float>(i) / static_cast<float>(count_ - 1),
                                     size.y * (1.0f - v / top_));
            };
            mesh.vertices.reserve(size_t{count_} * 8);
            mesh.indices.reserve(size_t{count_} * 12);
            for (uint32_t i = 0; i + 1 < count_; ++i) {
                const Rml::Vector2f a = at(i), b = at(i + 1);
                // The fill, from the line fading to nothing at the bottom.
                quad(mesh, a, b, Rml::Vector2f(b.x, size.y), Rml::Vector2f(a.x, size.y), fill, none);
                // The line, a segment as a quad across its normal.
                const Rml::Vector2f d = b - a;
                const float length = std::sqrt(d.x * d.x + d.y * d.y);
                if (length <= 0)
                    continue;
                const Rml::Vector2f n(-d.y / length * half, d.x / length * half);
                quad(mesh, a + n, b + n, b - n, a - n, line, line);
            }
        }
        if (Rml::RenderManager* render = GetRenderManager())
            geometry_ = render->MakeGeometry(std::move(mesh));
    }

    Rml::Geometry geometry_;
    float points_[max_points] = {};
    uint32_t count_ = 0;
    float top_ = 1;
    bool dirty_ = true;
};

} // namespace

void register_graph() {
    static Rml::ElementInstancerGeneric<Graph> instancer;
    Rml::Factory::RegisterElementInstancer("sl-graph", &instancer);
}

void graph_set_points(Rml::Element* graph, const float* points, uint32_t count, float top) {
    if (graph && graph->GetTagName() == "sl-graph")
        static_cast<Graph*>(graph)->set(points, count, top);
}

} // namespace sonar::ui
