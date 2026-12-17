#include "Panels/CurveEditorWindow.h"

#include "UI/Controls/Button.h"
#include "UI/Controls/CurveEditor.h"
#include "UI/Controls/Dropdown.h"
#include "UI/Controls/Label.h"
#include "UI/Controls/NumericExpression.h"
#include "UI/Controls/NumericField.h"
#include "UI/Controls/PropertyField.h"
#include "UI/Controls/TextField.h"
#include "UI/Controls/Toggle.h"
#include "UI/Core/IdentityScope.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace NLS::Editor
{
namespace
{
    void PlaceAt(UI::UIElement& element, const float x, const float y, const float width, const float height)
    {
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.offsetMin = { x, y };
        layout.size = { width, height };
        element.SetLayout(layout);
    }

    void PlaceArea(UI::UIElement& element, const float left, const float top, const float rightInset,
        const float bottomInset)
    {
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.anchorMin = { 0.0f, 0.0f };
        layout.anchorMax = { 1.0f, 1.0f };
        layout.offsetMin = { left, top };
        layout.offsetMax = { -rightInset, -bottomInset };
        element.SetLayout(layout);
    }

    int32_t WrapToDropdownIndex(const int32_t wrap)
    {
        // EvaluateCurve treats 2 as repeat and 4 as ping-pong; everything else clamps.
        return wrap == 2 ? 1 : wrap == 4 ? 2 : 0;
    }

    constexpr std::array<int32_t, 3> kWrapValues{ 1, 2, 4 };
}

CurveEditorWindow::CurveEditorWindow(const std::string& title, bool opened)
    : UI::Panel({ .name = title, .identity = "curve-editor", .dock = UI::EPanelDock::Center, .opened = opened })
{
}

void CurveEditorWindow::OpenCurve(std::string title, UI::CurveData curve,
    std::function<void(const UI::CurveData& curve)> onChanged)
{
    MarkContentDirty();
    m_title = std::move(title);
    m_curve = std::move(curve);
    m_onChanged = std::move(onChanged);
    m_bound = true;
    m_selectedKey = m_curve.keys.empty() ? -1 : 0;
    m_resetViewport = true;
}

void CurveEditorWindow::NotifyChanged()
{
    MarkContentDirty();
    if (m_onChanged)
        m_onChanged(m_curve);
}

void CurveEditorWindow::ApplyPreset(const int32_t index)
{
    double t0 = 0.0;
    double t1 = 1.0;
    float v0 = 0.0f;
    float v1 = 1.0f;
    if (!m_curve.keys.empty())
    {
        t0 = m_curve.keys.front().time;
        t1 = m_curve.keys.back().time;
        v0 = v1 = m_curve.keys.front().value[0];
        for (const auto& key : m_curve.keys)
        {
            v0 = (std::min)(v0, key.value[0]);
            v1 = (std::max)(v1, key.value[0]);
        }
        if (v1 - v0 < 1e-5f)
        {
            v0 = 0.0f;
            v1 = 1.0f;
        }
    }
    if (t1 - t0 < 1e-9)
        t1 = t0 + 1.0;
    const float slope = static_cast<float>((v1 - v0) / (t1 - t0));

    const auto makeKey = [](const double time, const float value, const float inTangent, const float outTangent)
    {
        UI::CurveKey key;
        key.time = time;
        key.value[0] = value;
        key.inTangent[0] = inTangent;
        key.outTangent[0] = outTangent;
        return key;
    };

    switch (index)
    {
    case 0:
        m_curve.keys = { makeKey(t0, v0, slope, slope), makeKey(t1, v1, slope, slope) };
        break;
    case 1:
        m_curve.keys = { makeKey(t0, v0, 0.0f, 0.0f), makeKey(t1, v1, 2.0f * slope, 0.0f) };
        break;
    case 2:
        m_curve.keys = { makeKey(t0, v0, 0.0f, 2.0f * slope), makeKey(t1, v1, 0.0f, 0.0f) };
        break;
    case 3:
        m_curve.keys = { makeKey(t0, v0, 0.0f, 0.0f), makeKey(t1, v1, 0.0f, 0.0f) };
        break;
    case 4:
        m_curve.keys = {
            makeKey(t0, v0, 0.0f, std::numeric_limits<float>::infinity()),
            makeKey(t1, v1, 0.0f, 0.0f) };
        break;
    case 5:
    {
        constexpr float kPi = 3.14159265358979323846f;
        const float mid = (v0 + v1) * 0.5f;
        const float half = (v1 - v0) * 0.5f;
        m_curve.keys.clear();
        for (int step = 0; step <= 4; ++step)
        {
            const float phase = static_cast<float>(step) / 4.0f * 2.0f * kPi;
            const double time = t0 + (t1 - t0) * static_cast<double>(step) / 4.0;
            const float value = mid + std::sin(phase) * half;
            const float tangent = std::cos(phase) * 2.0f * kPi * half / static_cast<float>(t1 - t0);
            m_curve.keys.push_back(makeKey(time, value, tangent, tangent));
        }
        break;
    }
    default:
        return;
    }
    m_selectedKey = 0;
    NotifyChanged();
}

void CurveEditorWindow::AddKeyAtMidpoint()
{
    UI::CurveKey added;
    double time = 0.0;
    if (m_curve.keys.empty())
    {
        added.time = 0.0;
    }
    else if (m_curve.keys.size() == 1u)
    {
        added.time = m_curve.keys.front().time + 1.0;
        added.inTangent = m_curve.keys.front().outTangent;
        added.outTangent = m_curve.keys.front().outTangent;
        added.value = m_curve.keys.front().value;
    }
    else
    {
        time = (m_curve.keys.front().time + m_curve.keys.back().time) * 0.5;
        added.time = time;
        for (size_t channel = 0; channel < 4u; ++channel)
            added.value[channel] = UI::EvaluateCurve(m_curve, time, channel);
    }
    size_t insertAt = 0;
    while (insertAt < m_curve.keys.size() && m_curve.keys[insertAt].time < added.time)
        ++insertAt;
    m_curve.keys.insert(m_curve.keys.begin() + static_cast<std::ptrdiff_t>(insertAt), added);
    m_selectedKey = static_cast<int32_t>(insertAt);
    NotifyChanged();
}

void CurveEditorWindow::RemoveSelectedKey()
{
    if (m_selectedKey < 0 || m_curve.keys.size() <= 1u)
        return;
    m_curve.keys.erase(m_curve.keys.begin() + m_selectedKey);
    m_selectedKey = (std::min)(m_selectedKey, static_cast<int32_t>(m_curve.keys.size()) - 1);
    NotifyChanged();
}

std::unique_ptr<UI::UIElement> CurveEditorWindow::BuildContent(float width, float height)
{
    UI::IdentityScopeGuard identity(GetContentIdentity());
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "curve-editor");
    root->SetLayout(UI::UILayoutParams{});

    if (!m_bound)
    {
        auto label = std::make_unique<UI::Label>("curve-editor/empty");
        label->SetText("Select a curve in the Inspector to edit it here.");
        PlaceAt(*label, 12.0f, 12.0f, 420.0f, 22.0f);
        root->AddChild(std::move(label));
        return root;
    }

    // Toolbar: presets, wrap modes and snapping, in one row.
    auto toolbar = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "curve-editor/toolbar");
    PlaceAt(*toolbar, 0.0f, 0.0f, width, 30.0f);

    auto preset = std::make_unique<UI::Dropdown>("curve-editor/preset");
    {
        UI::DropdownOptions options;
        options.items = { "Linear", "Ease In", "Ease Out", "Ease In-Out", "Constant", "Sine" };
        options.placeholder = "Preset…";
        options.selected = -1;
        preset->Synchronize(options);
    }
    preset->AddEventListener(UI::UIEventType::ValueChanged,
        [this](UI::UIEvent& event)
        {
            if (auto* dropdown = dynamic_cast<UI::Dropdown*>(event.currentTarget))
                ApplyPreset(dropdown->GetSelected());
        });
    PlaceAt(*preset, 8.0f, 3.0f, 130.0f, 24.0f);
    toolbar->AddChild(std::move(preset));

    const auto makeWrapDropdown = [this](const std::string& id, const float x, const bool pre)
    {
        auto dropdown = std::make_unique<UI::Dropdown>(id);
        UI::DropdownOptions options;
        options.items = { "Clamp", "Loop", "PingPong" };
        options.selected = WrapToDropdownIndex(pre ? m_curve.preWrap : m_curve.postWrap);
        dropdown->Synchronize(options);
        dropdown->AddEventListener(UI::UIEventType::ValueChanged,
            [this, pre](UI::UIEvent& event)
            {
                auto* target = dynamic_cast<UI::Dropdown*>(event.currentTarget);
                if (target == nullptr)
                    return;
                const int32_t selected = target->GetSelected();
                if (selected < 0 || selected >= static_cast<int32_t>(kWrapValues.size()))
                    return;
                if (pre)
                    m_curve.preWrap = kWrapValues[static_cast<size_t>(selected)];
                else
                    m_curve.postWrap = kWrapValues[static_cast<size_t>(selected)];
                NotifyChanged();
            });
        PlaceAt(*dropdown, x, 3.0f, 110.0f, 24.0f);
        return dropdown;
    };
    toolbar->AddChild(makeWrapDropdown("curve-editor/pre-wrap", 146.0f, true));
    toolbar->AddChild(makeWrapDropdown("curve-editor/post-wrap", 264.0f, false));

    auto snapLabel = std::make_unique<UI::Label>("curve-editor/snap-label");
    snapLabel->SetText("Snap");
    PlaceAt(*snapLabel, 386.0f, 5.0f, 36.0f, 20.0f);
    toolbar->AddChild(std::move(snapLabel));
    auto snap = std::make_unique<UI::Toggle>("curve-editor/snap");
    {
        UI::ToggleOptions options;
        options.isOn = m_snap;
        snap->Synchronize(options);
    }
    snap->AddEventListener(UI::UIEventType::ValueChanged,
        [this](UI::UIEvent& event)
        {
            if (auto* toggle = dynamic_cast<UI::Toggle*>(event.currentTarget))
            {
                m_snap = toggle->IsOn();
                MarkContentDirty();
            }
        });
    PlaceAt(*snap, 424.0f, 7.0f, 16.0f, 16.0f);
    toolbar->AddChild(std::move(snap));

    auto brokenLabel = std::make_unique<UI::Label>("curve-editor/broken-label");
    brokenLabel->SetText("Broken");
    PlaceAt(*brokenLabel, 448.0f, 5.0f, 44.0f, 20.0f);
    toolbar->AddChild(std::move(brokenLabel));
    auto broken = std::make_unique<UI::Toggle>("curve-editor/broken-tangents");
    {
        UI::ToggleOptions options;
        options.isOn = m_selectedKey >= 0 && m_selectedKey < static_cast<int32_t>(m_curve.keys.size()) &&
            (m_curve.keys[static_cast<size_t>(m_selectedKey)].weightedMode & 256) != 0;
        broken->Synchronize(options);
    }
    broken->AddEventListener(UI::UIEventType::ValueChanged,
        [this](UI::UIEvent& event)
        {
            auto* toggle = dynamic_cast<UI::Toggle*>(event.currentTarget);
            if (toggle == nullptr || m_selectedKey < 0 ||
                m_selectedKey >= static_cast<int32_t>(m_curve.keys.size()))
                return;
            auto& key = m_curve.keys[static_cast<size_t>(m_selectedKey)];
            if (toggle->IsOn())
                key.weightedMode |= 256;
            else
                key.weightedMode &= ~256;
            NotifyChanged();
        });
    PlaceAt(*broken, 494.0f, 7.0f, 16.0f, 16.0f);
    toolbar->AddChild(std::move(broken));
    root->AddChild(std::move(toolbar));

    const float inspectorHeight = m_selectedKey >= 0 ? 118.0f : 30.0f;

    auto canvas = std::make_unique<UI::CurveEditor>("curve-editor/canvas");
    {
        UI::CurveEditorOptions options;
        options.curve = m_curve;
        options.snapTime = m_snap ? 0.05f : 0.0f;
        options.snapValue = m_snap ? 0.05f : 0.0f;
        options.resetViewport = m_resetViewport;
        canvas->Synchronize(options);
        canvas->SetSelectedKey(m_selectedKey);
    }
    canvas->OnCurveChanged = [this](const UI::CurveData& curve)
    {
        m_curve = curve;
        if (m_selectedKey >= static_cast<int32_t>(m_curve.keys.size()))
            m_selectedKey = static_cast<int32_t>(m_curve.keys.size()) - 1;
        NotifyChanged();
    };
    canvas->OnSelectionChanged = [this](const int32_t index)
    {
        m_selectedKey = index;
        MarkContentDirty();
    };
    PlaceArea(*canvas, 8.0f, 38.0f, 8.0f, inspectorHeight + 16.0f);
    root->AddChild(std::move(canvas));
    m_resetViewport = false;

    auto inspector = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "curve-editor/key-inspector");
    PlaceArea(*inspector, 8.0f, 0.0f, 8.0f, 8.0f);
    {
        UI::UILayoutParams layout = inspector->GetLayout();
        layout.anchorMin = { 0.0f, 1.0f };
        layout.anchorMax = { 1.0f, 1.0f };
        layout.offsetMin = { 8.0f, -(inspectorHeight + 8.0f) };
        layout.offsetMax = { -8.0f, -8.0f };
        inspector->SetLayout(layout);
    }

    if (m_selectedKey < 0 || m_selectedKey >= static_cast<int32_t>(m_curve.keys.size()))
    {
        auto hint = std::make_unique<UI::Label>("curve-editor/key-hint");
        hint->SetText("Double-click the curve to add a key. Alt-click a key to remove it. Drag empty space to select keys; Alt+drag pans.");
        PlaceAt(*hint, 4.0f, 4.0f, 520.0f, 20.0f);
        inspector->AddChild(std::move(hint));
    }
    else
    {
        const auto& key = m_curve.keys[static_cast<size_t>(m_selectedKey)];
        enum class Member { Time, Value, InTangent, OutTangent, InWeight, OutWeight, WeightedMode };
        const auto makeField = [this](const std::string& id, const std::string& label, const std::string& text,
                                 const bool integer, const Member member)
        {
            auto field = std::make_unique<UI::PropertyField>(id);
            field->SetLabel(label);
            field->SetKind(integer ? UI::UIPropertyKind::Int : UI::UIPropertyKind::Float);
            auto editor = std::make_unique<UI::TextField>(id + "/editor");
            UI::TextFieldOptions editorOptions;
            editorOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
            editor->Synchronize(text, editorOptions);
            editor->AddEventListener(UI::UIEventType::ValueChanged,
                [this, member](UI::UIEvent& event)
                {
                    auto* target = dynamic_cast<UI::TextField*>(event.currentTarget);
                    if (target == nullptr || m_selectedKey < 0 ||
                        m_selectedKey >= static_cast<int32_t>(m_curve.keys.size()))
                        return;
                    double number = 0.0;
                    std::string error;
                    if (!UI::EvaluateExpressionAs(target->GetEditBuffer(), number, error))
                        return;
                    auto& edited = m_curve.keys[static_cast<size_t>(m_selectedKey)];
                    switch (member)
                    {
                    case Member::Time: edited.time = number; break;
                    case Member::Value: edited.value[0] = static_cast<float>(number); break;
                    case Member::InTangent: edited.inTangent[0] = static_cast<float>(number); break;
                    case Member::OutTangent: edited.outTangent[0] = static_cast<float>(number); break;
                    case Member::InWeight: edited.inWeight = static_cast<float>(number); break;
                    case Member::OutWeight: edited.outWeight = static_cast<float>(number); break;
                    case Member::WeightedMode: edited.weightedMode = static_cast<int>(number); break;
                    }
                    if (member == Member::Time)
                    {
                        // Keep keys time-sorted and the selection on the key the user is editing.
                        std::vector<size_t> order(m_curve.keys.size());
                        for (size_t i = 0; i < order.size(); ++i)
                            order[i] = i;
                        const size_t selectedBefore = static_cast<size_t>(m_selectedKey);
                        std::stable_sort(order.begin(), order.end(),
                            [this](const size_t a, const size_t b)
                            { return m_curve.keys[a].time < m_curve.keys[b].time; });
                        std::vector<UI::CurveKey> sorted;
                        sorted.reserve(m_curve.keys.size());
                        for (const size_t index : order)
                            sorted.push_back(m_curve.keys[index]);
                        m_curve.keys = std::move(sorted);
                        for (size_t i = 0; i < order.size(); ++i)
                            if (order[i] == selectedBefore)
                                m_selectedKey = static_cast<int32_t>(i);
                    }
                    NotifyChanged();
                });
            field->SetValueEditor(std::move(editor));
            return field;
        };

        const float columnWidth = (std::max)(0.0f, width - 16.0f) / 4.0f;
        const auto addField = [&](std::unique_ptr<UI::PropertyField> field, const size_t column, const size_t row)
        {
            PlaceAt(*field, static_cast<float>(column) * columnWidth + 4.0f,
                4.0f + static_cast<float>(row) * 26.0f, columnWidth - 8.0f, 22.0f);
            inspector->AddChild(std::move(field));
        };
        addField(makeField("curve-editor/key/time", "Time", UI::NumericField::FormatValue(key.time), false, Member::Time), 0u, 0u);
        addField(makeField("curve-editor/key/value", "Value", UI::NumericField::FormatValue(key.value[0]), false, Member::Value), 1u, 0u);
        addField(makeField("curve-editor/key/in-tangent", "In", UI::NumericField::FormatValue(key.inTangent[0]), false, Member::InTangent), 2u, 0u);
        addField(makeField("curve-editor/key/out-tangent", "Out", UI::NumericField::FormatValue(key.outTangent[0]), false, Member::OutTangent), 3u, 0u);
        addField(makeField("curve-editor/key/in-weight", "In W", UI::NumericField::FormatValue(key.inWeight), false, Member::InWeight), 0u, 1u);
        addField(makeField("curve-editor/key/out-weight", "Out W", UI::NumericField::FormatValue(key.outWeight), false, Member::OutWeight), 1u, 1u);
        addField(makeField("curve-editor/key/weighted-mode", "Mode", UI::NumericField::FormatValue(key.weightedMode), true, Member::WeightedMode), 2u, 1u);

        auto remove = std::make_unique<UI::Button>("curve-editor/key/remove");
        remove->SetText("Remove Key");
        remove->AddEventListener(UI::UIEventType::Click,
            [this](UI::UIEvent&) { RemoveSelectedKey(); });
        PlaceAt(*remove, 3.0f * columnWidth + 4.0f, 30.0f, columnWidth - 8.0f, 22.0f);
        inspector->AddChild(std::move(remove));

        auto add = std::make_unique<UI::Button>("curve-editor/add-key");
        add->SetText("Add Key");
        add->AddEventListener(UI::UIEventType::Click,
            [this](UI::UIEvent&) { AddKeyAtMidpoint(); });
        PlaceAt(*add, 3.0f * columnWidth + 4.0f, 56.0f, columnWidth - 8.0f, 22.0f);
        inspector->AddChild(std::move(add));
    }
    root->AddChild(std::move(inspector));

    (void)height;
    return root;
}
}
