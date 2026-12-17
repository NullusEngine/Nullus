#include "Panels/SceneViewOverlayHost.h"

#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/Shape.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace NLS::Editor
{
SceneViewOverlayHost::SceneViewOverlayHost(SceneViewOverlayLayout& layout)
    : m_layout(layout)
{
}

bool SceneViewOverlayHost::Register(SceneViewOverlaySpec spec)
{
    if (spec.id.empty() || !spec.buildContent ||
        std::any_of(m_specs.begin(), m_specs.end(), [&](const auto& existing) { return existing.id == spec.id; }))
        return false;
    m_layout.Ensure(spec.id, spec.defaultDock, spec.defaultFloatingRect);
    m_specs.push_back(std::move(spec));
    return true;
}

void SceneViewOverlayHost::Place(UI::UIElement& element, const NLS::Maths::Rect rect)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {rect.x, rect.y};
    layout.size = {rect.width, rect.height};
    element.SetLayout(layout);
}

std::unique_ptr<UI::UIElement> SceneViewOverlayHost::BuildCollapsedButton(
    const SceneViewOverlaySpec& spec, const NLS::Maths::Rect rect,
    const std::function<void(bool)>& stateChanged)
{
    std::string label = spec.collapsedLabel;
    if (label.empty())
    {
        const auto title = spec.title ? spec.title() : spec.id;
        label = title.empty() ? "+" : title.substr(0u, 1u);
    }
    auto button = std::make_unique<UI::Button>("scene-overlay/" + spec.id + "/collapsed");
    button->SetText(std::move(label));
    Place(*button, rect);
    button->AddEventListener(UI::UIEventType::Click, [this, id = spec.id, stateChanged](UI::UIEvent& event)
    {
        m_layout.ToggleCollapsed(id);
        if (stateChanged) stateChanged(true);
        event.StopPropagation();
    });
    return button;
}

void SceneViewOverlayHost::AddDragHandle(UI::UIElement& root, const SceneViewOverlaySpec& spec,
    const NLS::Maths::Rect rect, const NLS::Maths::Rect viewport,
    const std::function<void(bool)>& stateChanged)
{
    auto dragRect = spec.dragHandleRect;
    if (dragRect.width <= 0.0f || dragRect.height <= 0.0f)
    {
        if (spec.headerHeight <= 0.0f) return;
        const float buttonWidth = (spec.collapsible ? 18.0f : 0.0f) + (spec.closeable ? 18.0f : 0.0f);
        dragRect = {0.0f, 0.0f, (std::max)(0.0f, rect.width - buttonWidth), spec.headerHeight};
    }
    // The handle is a child of the positioned frame. Its layout stays frame-local.
    auto handle = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene-overlay/" + spec.id + "/drag");
    handle->SetInteractive(true);
    handle->SetFocusable(false);
    Place(*handle, dragRect);
    const auto preferred = spec.preferredSize;
    const auto id = spec.id;
    handle->AddEventListener(UI::UIEventType::PointerDown, [this, id, viewport, preferred, stateChanged](UI::UIEvent& event)
    {
        if (!m_layout.BeginDrag(id, event.position, viewport, preferred)) return;
        event.requestPointerCapture = true;
        if (stateChanged) stateChanged(false);
        event.StopPropagation();
    });
    handle->AddEventListener(UI::UIEventType::PointerMove, [this, id, viewport, preferred, stateChanged](UI::UIEvent& event)
    {
        if (!m_layout.IsDragging(id)) return;
        if (m_layout.UpdateDrag(event.position, viewport, preferred) && stateChanged) stateChanged(false);
        event.StopPropagation();
    });
    handle->AddEventListener(UI::UIEventType::PointerUp, [this, id, viewport, preferred, stateChanged](UI::UIEvent& event)
    {
        if (!m_layout.IsDragging(id)) return;
        if (m_layout.EndDrag(event.position, viewport, preferred) && stateChanged) stateChanged(true);
        event.StopPropagation();
    });
    handle->AddEventListener(UI::UIEventType::PointerCancel, [this, id, stateChanged](UI::UIEvent& event)
    {
        if (!m_layout.IsDragging(id)) return;
        m_layout.CancelDrag();
        if (stateChanged) stateChanged(true);
        event.StopPropagation();
    });
    if (spec.backgroundVisible && spec.setBackgroundVisible)
        handle->AddEventListener(UI::UIEventType::ContextMenu, [spec, stateChanged](UI::UIEvent& event)
        {
            spec.setBackgroundVisible(!spec.backgroundVisible());
            if (stateChanged) stateChanged(true);
            event.StopPropagation();
        });
    root.AddChild(std::move(handle));
}

void SceneViewOverlayHost::Build(UI::UIElement& parent, const NLS::Maths::Rect viewport,
    const std::function<void(bool)>& stateChanged)
{
    m_canvas.Clear();
    std::vector<const SceneViewOverlaySpec*> ordered;
    ordered.reserve(m_specs.size());
    for (const auto& spec : m_specs)
    {
        const auto& state = m_layout.Ensure(spec.id, spec.defaultDock, spec.defaultFloatingRect);
        if (state.visible && (!spec.shouldBuild || spec.shouldBuild())) ordered.push_back(&spec);
    }
    std::stable_sort(ordered.begin(), ordered.end(), [&](const auto* lhs, const auto* rhs)
    {
        const auto* left = m_layout.Find(lhs->id);
        const auto* right = m_layout.Find(rhs->id);
        if (left->zOrder != right->zOrder) return left->zOrder < right->zOrder;
        return left->order < right->order;
    });

    for (const auto* spec : ordered)
    {
        const auto* state = m_layout.Find(spec->id);
        if (state == nullptr || !state->visible) continue;
        auto preferredSize = spec->preferredSize;
        preferredSize.x = (std::min)(preferredSize.x, (std::max)(0.0f, viewport.width - 16.0f));
        preferredSize.y = (std::min)(preferredSize.y, (std::max)(0.0f, viewport.height - 16.0f));
        if (preferredSize.x <= 0.0f || preferredSize.y <= 0.0f) continue;
        const auto rect = m_layout.ResolveRect(spec->id, viewport, preferredSize);
        if (rect.width <= 0.0f || rect.height <= 0.0f) continue;

        if (state->collapsed)
        {
            auto collapsed = BuildCollapsedButton(*spec, rect, stateChanged);
            auto* layer = collapsed.get();
            parent.AddChild(std::move(collapsed));
            m_canvas.AddLayer(*layer, rect, state->zOrder * 2u);
            continue;
        }

        auto frame = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "scene-overlay/" + spec->id);
        frame->SetInteractive(false);
        Place(*frame, rect);
        if (spec->drawFrame && (!spec->backgroundVisible || spec->backgroundVisible()))
        {
            auto background = std::make_unique<UI::Shape>("scene-overlay/" + spec->id + "/background");
            background->SetInteractive(false);
            background->AddShapePolygon({{0.0f, 0.0f}, {rect.width, 0.0f}, {rect.width, rect.height},
                {0.0f, rect.height}}, spec->backgroundColor);
            background->AddShapePolyline({{0.0f, 0.0f}, {rect.width, 0.0f}, {rect.width, rect.height},
                {0.0f, rect.height}, {0.0f, 0.0f}}, 1.0f, {0.72f, 0.72f, 0.74f, 0.8f});
            Place(*background, {0.0f, 0.0f, rect.width, rect.height});
            frame->AddChild(std::move(background));
        }
        if (spec->headerHeight > 0.0f)
        {
            auto header = std::make_unique<UI::Shape>("scene-overlay/" + spec->id + "/header");
            header->SetInteractive(false);
            header->AddShapePolygon({{0.0f, 0.0f}, {rect.width, 0.0f}, {rect.width, spec->headerHeight},
                {0.0f, spec->headerHeight}}, {0.08f, 0.08f, 0.09f, 0.98f});
            Place(*header, {0.0f, 0.0f, rect.width, spec->headerHeight});
            frame->AddChild(std::move(header));
            auto title = std::make_unique<UI::Label>("scene-overlay/" + spec->id + "/title");
            title->SetText(spec->title ? spec->title() : spec->id);
            title->SetInteractive(false);
            Place(*title, {6.0f, 1.0f, (std::max)(0.0f, rect.width - 44.0f), spec->headerHeight - 2.0f});
            frame->AddChild(std::move(title));
        }
        const NLS::Maths::Rect contentRect{0.0f, spec->headerHeight, rect.width,
            (std::max)(0.0f, rect.height - spec->headerHeight)};
        if (spec->buildContent && contentRect.width > 0.0f && contentRect.height > 0.0f)
        {
            if (auto content = spec->buildContent(rect, contentRect, viewport))
            {
                Place(*content, contentRect);
                content->SetInteractive(spec->contentInteractive);
                frame->AddChild(std::move(content));
            }
        }

        AddDragHandle(*frame, *spec, rect, viewport, stateChanged);
        if (spec->collapsible)
        {
            auto collapse = std::make_unique<UI::Button>("scene-overlay/" + spec->id + "/collapse");
            collapse->SetText("-");
            Place(*collapse, {rect.width - (spec->closeable ? 36.0f : 18.0f), 2.0f, 16.0f, 16.0f});
            collapse->AddEventListener(UI::UIEventType::Click, [this, id = spec->id, stateChanged](UI::UIEvent& event)
            {
                m_layout.ToggleCollapsed(id);
                if (stateChanged) stateChanged(true);
                event.StopPropagation();
            });
            frame->AddChild(std::move(collapse));
        }
        if (spec->closeable)
        {
            auto close = std::make_unique<UI::Button>("scene-overlay/" + spec->id + "/close");
            close->SetText("x");
            Place(*close, {rect.width - 18.0f, 2.0f, 16.0f, 16.0f});
            close->AddEventListener(UI::UIEventType::Click, [this, id = spec->id, stateChanged](UI::UIEvent& event)
            {
                m_layout.SetVisible(id, false);
                if (stateChanged) stateChanged(true);
                event.StopPropagation();
            });
            frame->AddChild(std::move(close));
        }
        auto* layer = frame.get();
        parent.AddChild(std::move(frame));
        m_canvas.AddLayer(*layer, rect, state->zOrder * 2u);
    }
}

void SceneViewOverlayHost::Clear()
{
    m_canvas.Clear();
    m_specs.clear();
}

} // namespace NLS::Editor