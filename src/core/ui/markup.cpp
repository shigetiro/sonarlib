// SPDX-License-Identifier: GPL-3.0-or-later
// A page's tree of elements, replaced in RmlUi only where it changed (ui/pages.hpp).
#include "ui/pages.hpp"

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace sonar::ui {

void Markup::begin() {
    next_count_ = 0;
    current_ = UINT32_MAX;
    depth_ = 0;
    stops_.clear();
    stop_nodes_.clear();
    failed_ = false;
}

Markup::Node* Markup::push(Kind kind, const char* tag, const char* id, const char* cls) {
    if (failed_)
        return nullptr;
    Node* node = next_count_ < next_.size() ? &next_[next_count_] : next_.emplace_back();
    if (!node) {
        failed_ = true;
        return nullptr;
    }
    node->kind = kind;
    node->focus = false;
    node->element = nullptr;
    std::snprintf(node->tag, sizeof node->tag, "%s", tag);
    if (kind == Kind::close)
        node->id[0] = '\0';
    else if (id && id[0])
        std::snprintf(node->id, sizeof node->id, "%s", id);
    else
        std::snprintf(node->id, sizeof node->id, "pb%u", next_count_);
    node->inner.clear();
    if (!node->cls.assign(cls ? cls : "")) {
        failed_ = true;
        return nullptr;
    }
    ++next_count_;
    return node;
}

void Markup::open(const char* tag, const char* id, const char* cls) {
    current_ = UINT32_MAX;
    if (depth_ == sizeof open_ / sizeof open_[0]) {
        failed_ = true;
        return;
    }
    if (push(Kind::open, tag, id, cls))
        open_[depth_++] = next_count_ - 1;
}

void Markup::close() {
    current_ = UINT32_MAX;
    if (depth_ == 0) {
        failed_ = true;
        return;
    }
    char tag[sizeof Node::tag];
    std::memcpy(tag, next_[open_[--depth_]].tag, sizeof tag);
    (void)push(Kind::close, tag, nullptr, nullptr);
}

void Markup::leaf(const char* tag, const char* id, const char* cls) {
    current_ = push(Kind::leaf, tag, id, cls) ? next_count_ - 1 : UINT32_MAX;
}

void Markup::stop(const char* tag, const char* id, const char* cls, const Stop& stop) {
    if (!id || !id[0]) {
        failed_ = true;
        return;
    }
    leaf(tag, id, cls);
    if (current_ == UINT32_MAX)
        return;
    Stop* added = stops_.emplace_back(stop);
    if (!added || !stop_nodes_.push_back(current_)) {
        if (added)
            stops_.pop_back();
        failed_ = true;
        return;
    }
    std::snprintf(added->id, sizeof added->id, "%s", id);
}

void Markup::extra_stop(const Stop& stop) {
    if (failed_)
        return;
    if (!stops_.push_back(stop)) {
        failed_ = true;
        return;
    }
    if (!stop_nodes_.push_back(UINT32_MAX)) {
        stops_.pop_back();
        failed_ = true;
    }
}

void Markup::raw(std::string_view markup) {
    if (failed_)
        return;
    if (current_ == UINT32_MAX || !next_[current_].inner.append(markup))
        failed_ = true;
}

void Markup::text(std::string_view text) {
    if (failed_)
        return;
    if (current_ == UINT32_MAX || !append_escaped(next_[current_].inner, text))
        failed_ = true;
}

void Markup::format(const char* format, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, format);
    const int written = std::vsnprintf(buffer, sizeof buffer, format, args);
    va_end(args);
    if (written < 0) {
        failed_ = true;
        return;
    }
    raw(std::string_view(buffer, static_cast<size_t>(written) < sizeof buffer ? static_cast<size_t>(written)
                                                                              : sizeof buffer - 1));
}

const char* Markup::leaf_id() const { return current_ == UINT32_MAX ? "" : next_[current_].id; }

int Markup::find_stop(const char* id) const {
    if (!id)
        return -1;
    for (size_t i = 0; i < stops_.size(); ++i)
        if (std::strcmp(stops_[i].id, id) == 0)
            return static_cast<int>(i);
    return -1;
}

void Markup::move_focus(int index) {
    for (uint32_t i = 0; i < next_count_; ++i)
        next_[i].focus = false;
    if (index < 0 || static_cast<size_t>(index) >= stop_nodes_.size())
        return;
    const uint32_t node = stop_nodes_[static_cast<size_t>(index)];
    if (node != UINT32_MAX)
        next_[node].focus = true;
}

// ---- Handing the tree over ----

bool Markup::same_shape() const {
    if (!has_applied_ || next_count_ != applied_count_)
        return false;
    for (uint32_t i = 0; i < next_count_; ++i) {
        const Node &a = next_[i], &b = applied_[i];
        if (a.kind != b.kind || std::strcmp(a.tag, b.tag) != 0 || std::strcmp(a.id, b.id) != 0)
            return false;
    }
    return true;
}

bool Markup::write_class(String& out, const Node& node) {
    out.clear();
    return out.append(node.cls.view()) && (!node.focus || out.append(node.cls.empty() ? "focus" : " focus"));
}

bool Markup::rebuild(Rml::Element* body) {
    scratch_.clear();
    for (uint32_t i = 0; i < next_count_; ++i) {
        const Node& node = next_[i];
        bool ok = true;
        if (node.kind == Kind::close) {
            ok = scratch_.append("</") && scratch_.append(node.tag) && scratch_.append(">");
        } else {
            ok = scratch_.append("<") && scratch_.append(node.tag) && scratch_.append(" id=\"") &&
                 scratch_.append(node.id) && scratch_.append("\" class=\"") && append_escaped(scratch_, node.cls) &&
                 (!node.focus || scratch_.append(node.cls.empty() ? "focus" : " focus")) && scratch_.append("\">");
            if (ok && node.kind == Kind::leaf)
                ok = scratch_.append(node.inner.view()) && scratch_.append("</") && scratch_.append(node.tag) &&
                     scratch_.append(">");
        }
        if (!ok)
            return false;
    }
    body->SetInnerRML(Rml::String(scratch_.view()));

    // Each node's element, by its place under its parent, or by its id when RmlUi made the tree otherwise.
    Rml::ElementDocument* document = body->GetOwnerDocument();
    Rml::Element* parents[sizeof open_ / sizeof open_[0] + 1] = {body};
    int child[sizeof open_ / sizeof open_[0] + 1] = {};
    uint32_t depth = 0;
    for (uint32_t i = 0; i < next_count_; ++i) {
        Node& node = next_[i];
        if (node.kind == Kind::close) {
            if (depth > 0)
                --depth;
            continue;
        }
        Rml::Element* parent = parents[depth];
        Rml::Element* element = parent ? parent->GetChild(child[depth]++) : nullptr;
        if (!element || element->GetId() != node.id)
            element = document ? document->GetElementById(node.id) : nullptr;
        node.element = element;
        if (node.kind == Kind::open && depth + 1 < sizeof parents / sizeof parents[0]) {
            parents[++depth] = element;
            child[depth] = 0;
        }
    }
    return true;
}

bool Markup::apply(Rml::Element* body) {
    if (failed_ || !body || depth_ != 0)
        return false;
    bool whole = !same_shape();
    if (!whole) {
        for (uint32_t i = 0; i < next_count_ && !whole; ++i)
            if (next_[i].kind != Kind::close && !applied_[i].element)
                whole = true;
    }
    if (whole) {
        if (!rebuild(body))
            return false;
    } else {
        for (uint32_t i = 0; i < next_count_; ++i) {
            Node& node = next_[i];
            const Node& old = applied_[i];
            node.element = old.element;
            if (node.kind == Kind::close)
                continue;
            if (node.focus != old.focus || node.cls.view() != old.cls.view()) {
                if (!write_class(scratch_, node))
                    return false;
                node.element->SetClassNames(Rml::String(scratch_.view()));
            }
            if (node.kind == Kind::leaf && node.inner.view() != old.inner.view())
                node.element->SetInnerRML(Rml::String(node.inner.view()));
        }
    }
    next_.swap(applied_);
    applied_count_ = next_count_;
    has_applied_ = true;
    return true;
}

void Markup::forget() {
    has_applied_ = false;
    for (Node& node : applied_)
        node.element = nullptr;
}

Markup::Checkpoint Markup::checkpoint() const {
    return Checkpoint{next_count_, stops_.size(), depth_, current_, failed_};
}

void Markup::rollback(const Checkpoint& mark) {
    next_count_ = mark.next_count;
    depth_ = mark.depth;
    current_ = mark.current;
    failed_ = mark.failed;
    while (stops_.size() > mark.stop_count)
        stops_.pop_back();
    while (stop_nodes_.size() > mark.stop_count)
        stop_nodes_.pop_back();
}

} // namespace sonar::ui
