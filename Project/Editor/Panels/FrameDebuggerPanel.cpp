#include "Panels/FrameDebuggerPanel.h"

#include "Profiling/ProfilerFrameAnalysis.h"
#include "Rendering/Context/Driver.h"
#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Core/RHIDevice.h"
#include "Rendering/RHI/Core/RHIRenderSurfaceConvention.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "UI/RetainedEditorForm.h"
#include <UI/Controls/DisclosureArrow.h>
#include <UI/Controls/Dropdown.h>
#include <UI/Controls/Image.h>
#include <UI/Controls/MinMaxSlider.h>
#include <UI/Controls/Slider.h>
#include <UI/Core/IdentityScope.h>
#include <UI/Text/UIClipboard.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <string>

namespace NLS::Editor
{
namespace
{
using EventProperties = std::vector<FrameDebugProperty>;

std::string PropertyText(const EventProperties& properties)
{
    std::string text;
    for (const auto& field : properties)
        text += field.label + "\t" + field.value + "\n";
    return text;
}

void CopyEventText(const std::string& text)
{
    if (auto* clipboard = UI::UIClipboardSystem::Get())
        clipboard->SetText(text);
}

void AddDisclosure(UI::UIElement& parent, const bool open)
{
    auto style = parent.GetStyle();
    style.textIndent = 18.0f;
    style.textIndentSpecified = true;
    style.textAlign = UI::UITextAlign::Left;
    style.textAlignSpecified = true;
    parent.SetStyle(style);
    auto arrow = std::make_unique<UI::DisclosureArrow>("arrow",
                                                       open ? UI::DisclosureArrowDirection::Down : UI::DisclosureArrowDirection::Right);
    RetainedEditorForm::Place(*arrow, {3, 3, 12, 12});
    parent.AddChild(std::move(arrow));
}

void AddPropertyRows(RetainedEditorForm& form, const EventProperties& properties, const float width)
{
    const float keyWidth = (std::min)(150.0f, width * 0.40f);
    for (const auto& field : properties)
    {
        auto row = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "property/" + field.id);
        row->SetInteractive(true);
        row->SetTooltip(field.value);
        row->AddEventListener(UI::UIEventType::Click, [value = field.value](UI::UIEvent&)
                              { CopyEventText(value); });
        auto key = std::make_unique<UI::Label>("key");
        key->SetText(field.label);
        key->AddClass("editor-property-label");
        key->SetInteractive(false);
        RetainedEditorForm::Place(*key, {6, 0, keyWidth - 6, 18});
        row->AddChild(std::move(key));
        auto value = std::make_unique<UI::Label>("frame-debug-detail-" + field.id);
        value->SetText(field.value);
        value->SetTooltip(field.value);
        value->SetInteractive(false);
        RetainedEditorForm::Place(*value, {keyWidth, 0, width - keyWidth, 18});
        row->AddChild(std::move(value));
        form.Add(std::move(row), 18);
    }
}

std::string DescribeCounts(const NLS::Render::FrameDebugEvent& event)
{
    using Type = NLS::Render::FrameDebugEventType;
    switch (event.type)
    {
        case Type::Draw:
            return std::to_string(event.countA) + " verts x" + std::to_string(event.countB) + " inst (first " + std::to_string(event.countC) + ", inst " + std::to_string(event.countD) + ")";
        case Type::DrawIndexed:
            return std::to_string(event.countA) + " indices x" + std::to_string(event.countB) + " inst (first " + std::to_string(event.countC) + ", base " + std::to_string(event.countD) + ")";
        case Type::Dispatch:
            return "groups " + std::to_string(event.countA) + "x" + std::to_string(event.countB) + "x" + std::to_string(event.countC);
        case Type::DrawIndirect:
        case Type::DrawIndexedIndirect:
        case Type::DispatchIndirect:
            return "args offset " + std::to_string(event.countA);
        case Type::CopyBuffer:
            return std::to_string(event.byteCount) + " bytes";
        case Type::SetViewport:
            return std::to_string(event.countA) + "x" + std::to_string(event.countB);
        case Type::SetScissor:
            return std::to_string(event.countA) + "x" + std::to_string(event.countB);
        default:
            return {};
    }
}

std::string DescribeEvent(const NLS::Render::FrameDebugEvent& event)
{
    std::string text = NLS::Render::FrameDebugEventTypeName(event.type);
    if (!event.name.empty())
        text += " " + event.name;
    const std::string counts = DescribeCounts(event);
    if (!counts.empty())
        text += " · " + counts;
    return text;
}

bool MatchesEvent(const NLS::Render::FrameDebugEvent& event, const std::string& search)
{
    const auto matches = [&](const std::string& value)
    {
        return NLS::Base::ProfilerNameMatchesSearch(value, search);
    };
    return matches(NLS::Render::FrameDebugEventTypeName(event.type)) || matches(event.name) || matches(event.pipelineName) || matches(event.materialName) || matches(event.resourceName) || matches(event.renderTargetName) || matches(event.vertexShaderName) || matches(event.fragmentShaderName) || matches(event.computeShaderName) || matches(event.vertexBufferName) || matches(event.indexBufferName) || std::any_of(event.boundTextureNames.begin(), event.boundTextureNames.end(), matches) || std::any_of(event.boundBufferNames.begin(), event.boundBufferNames.end(), matches);
}
}

FrameDebuggerPanel::FrameDebuggerPanel(const std::string& title, bool opened)
    : AnalysisPanel({.name = title, .identity = "frame-debugger", .dock = UI::EPanelDock::Right, .opened = opened, .minSize = {420.0f, 300.0f}})
{
}

FrameDebuggerPanel::~FrameDebuggerPanel()
{
    ReleasePreviews();
}

void FrameDebuggerPanel::ReleasePreviews()
{
    if (m_previewView || !m_boundPreviewKeepAlive.empty())
    {
        if (auto* driver = NLS::Render::TryGetLocatedDriver())
        {
            if (m_previewView)
                NLS::Render::DriverUIAccess::ReleaseUiTextureView(*driver, m_previewView);
            for (const auto& view : m_boundPreviewKeepAlive)
                NLS::Render::DriverUIAccess::ReleaseUiTextureView(*driver, view);
        }
    }
    m_previewViewToken = nullptr;
    m_previewView.reset();
    m_previewTextureId = {};
    m_boundPreviewIds.clear();
    m_boundPreviewKeepAlive.clear();
}

void FrameDebuggerPanel::CaptureNextFrame()
{
    NLS::Render::FrameDebugCaptureStore::Instance().ArmNextFrame(Render::TryGetLocatedDriver() != nullptr);
    m_statusText = "Armed: capturing the next frame...";
}

void FrameDebuggerPanel::RecaptureFromSelectedEvent()
{
    auto& store = NLS::Render::FrameDebugCaptureStore::Instance();
    store.SetSnapshotFocusEventOrdinal(m_selectedIndex);
    store.ArmNextFrame(Render::TryGetLocatedDriver() != nullptr);
    m_statusText = "Capturing from event " + std::to_string(m_selectedIndex + 1) + "...";
}

void FrameDebuggerPanel::ReplayToSelectedEvent()
{
    auto* driver = NLS::Render::TryGetLocatedDriver();
    if (driver == nullptr)
    {
        m_statusText = "Replay failed: no driver available.";
        return;
    }
    if (m_replayStream.empty())
    {
        m_statusText = "Replay failed: no replay stream in this capture.";
        return;
    }
    MarkContentDirty();
    ReleasePreviews();
    m_replayTexture.reset();
    m_replayView.reset();
    m_rawReplay.reset();
    m_replayEventIndex = -1;
    std::string error;
    auto texture = NLS::Render::DriverUIAccess::ReplayFrameDebugToEvent(
        *driver, m_replayStream, m_selectedIndex, error, m_attachment);
    if (texture == nullptr)
    {
        m_statusText = "Replay failed: " + error;
        return;
    }
    m_rawReplay = std::move(texture);
    m_pixels = {};
    m_replayEventIndex = static_cast<int64_t>(m_selectedIndex);
    RefreshReplayPreview();
}

void FrameDebuggerPanel::ResetInspection()
{
    ReleasePreviews();
    m_pixels = {};
    m_rawReplay.reset();
    m_replayTexture.reset();
    m_replayView.reset();
    m_replayEventIndex = -1;
    m_mesh.clear();
    m_parameters.clear();
    m_readBuffers = false;
}

void FrameDebuggerPanel::RefreshReplayPreview()
{
    auto* driver = Render::TryGetLocatedDriver();
    if (!driver || !m_rawReplay)
        return;
    const auto device = Render::DriverRendererAccess::GetExplicitDevice(*driver);
    if (!device)
        return;
    ReleasePreviews();
    m_replayTexture.reset();
    m_replayView.reset();
    if (m_attachment >= 0 && m_channels == 7 && m_black == 0 && m_white == 1)
        m_replayTexture = m_rawReplay;
    else
    {
        std::string error;
        if (m_pixels.samples.empty() && !m_pixels.Read(*device, m_rawReplay, m_attachment, error))
        {
            m_statusText = "Preview unavailable: " + error;
            return;
        }
        const auto pixels = m_pixels.Display(m_attachment < 0 ? 7 : m_channels, m_black, m_white);
        if (pixels.empty())
            return;
        Render::RHITextureDesc desc;
        desc.extent = {m_pixels.width, m_pixels.height, 1};
        desc.usage = Render::TextureUsageFlags::Sampled | Render::TextureUsageFlags::CopyDst;
        desc.format = Render::TextureFormat::RGBA8;
        desc.debugName = m_attachment == -1 ? "Depth" : (m_attachment == -2 ? "Stencil" : "Color " + std::to_string(m_attachment));
        Render::RHITextureUploadDesc upload;
        upload.data = pixels.data();
        upload.dataSize = pixels.size();
        upload.extent = desc.extent;
        upload.rowPitch = desc.extent.width * 4;
        upload.slicePitch = upload.rowPitch * desc.extent.height;
        m_replayTexture = device->CreateTexture(desc, upload);
    }
    if (m_replayTexture)
    {
        Render::RHITextureViewDesc view;
        view.format = m_replayTexture->GetDesc().format;
        view.colorSpace = m_replayTexture->GetDesc().colorSpace;
        view.subresourceRange = {0, 1, 0, 1};
        m_replayView = device->CreateTextureView(m_replayTexture, view);
    }
    m_statusText = m_replayView ? "Replayed to event " + std::to_string(m_selectedIndex + 1) + "." : "Replay preview creation failed.";
}

void FrameDebuggerPanel::BuildOutputControls(RetainedEditorForm& form, const float width)
{
    const auto command = std::find_if(m_replayStream.rbegin(), m_replayStream.rend(), [this](const auto& entry)
                                      { return entry.eventIndex <= m_selectedIndex && entry.kind == Render::FrameReplayKind::PassBegin; });
    if (command == m_replayStream.rend())
        return;
    const auto& pass = command->passDesc;
    std::vector<int32_t> slots;
    UI::DropdownOptions targets;
    for (int32_t slot = 0; slot < static_cast<int32_t>(pass.colorAttachments.size()); ++slot)
    {
        if (!pass.colorAttachments[slot].view)
            continue;
        slots.push_back(slot);
        targets.items.push_back("RT " + std::to_string(slot));
    }
    if (pass.depthStencilAttachment && pass.depthStencilAttachment->view)
    {
        slots.push_back(-1);
        targets.items.push_back("Depth");
        const auto depth = pass.depthStencilAttachment->view->GetTexture();
        if (depth && depth->GetDesc().format == Render::TextureFormat::Depth24Stencil8)
        {
            slots.push_back(-2);
            targets.items.push_back("Stencil");
        }
    }
    if (slots.empty())
        return;
    auto found = std::find(slots.begin(), slots.end(), m_attachment);
    if (found == slots.end())
    {
        found = slots.begin();
        m_attachment = *found;
    }
    targets.selected = static_cast<int32_t>(std::distance(slots.begin(), found));
    targets.visibleRowCount = static_cast<int32_t>(slots.size());
    const bool paused = !IsContinuousCaptureEnabled();
    auto bar = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "frame-debug-outputs");
    bar->AddClass("editor-panel-toolbar");
    auto picker = std::make_unique<UI::Dropdown>("frame-debug-attachment");
    (void)picker->Synchronize(targets);
    picker->SetEnabled(paused);
    const float buttonWidth = (std::min)(30.0f, (width - 72) / 4);
    const float pickerWidth = 72.0f;
    RetainedEditorForm::Place(*picker, {0, 1, pickerWidth - 2, 20});
    picker->AddEventListener(UI::UIEventType::ValueChanged, [this, slots](UI::UIEvent& e)
                             {
        const auto index = static_cast<const UI::Dropdown&>(*e.target).GetSelected();
        if (index < 0 || static_cast<size_t>(index) >= slots.size())
            return;
        m_attachment = slots[index];
        ResetInspection();
        ReplayToSelectedEvent(); });
    bar->AddChild(std::move(picker));
    for (size_t i = 0; i < 4; ++i)
    {
        const auto bit = static_cast<uint8_t>(1u << i);
        const auto label = std::string(1, "RGBA"[i]);
        AddShellButton(*bar, "frame-debug-channel/" + label, label, pickerWidth + static_cast<float>(i) * buttonWidth, buttonWidth - 1, [this, bit]
                       {
                m_channels = m_channels == bit ? 7 : bit;
                if (m_rawReplay)
                    RefreshReplayPreview();
                else
                    ReplayToSelectedEvent(); },
                       (m_channels & bit) != 0 && m_attachment >= 0,
                       paused && m_attachment >= 0);
    }
    const bool wide = width >= 468.0f;
    const float levelsX = wide ? 196.0f : 0.0f;
    const float levelsWidth = width - levelsX;
    auto levels = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "frame-debug-levels");
    levels->AddClass("editor-panel-toolbar");
    const float resetWidth = 45.0f;
    const float fieldWidth = levelsWidth >= 258 ? 40.0f : 31.0f;
    const float labelWidth = levelsWidth >= 258 ? 48.0f : 0.0f;
    const float trackWidth = (std::min)(200.0f, levelsWidth - labelWidth - fieldWidth * 2 - resetWidth - 18);
    if (labelWidth > 0)
        AddShellLabel(*levels, "frame-debug-levels-title", "Levels", 2, labelWidth - 2);
    const auto refresh = [this]
    {
        if (m_rawReplay)
            RefreshReplayPreview();
        else
            ReplayToSelectedEvent();
    };
    const auto makeLimit = [&](bool isBlack, float x)
    {
        auto field = std::make_unique<UI::TextField>(isBlack ? "frame-debug-black" : "frame-debug-white");
        UI::TextFieldOptions options;
        options.commitMode = UI::ETextFieldCommitMode::SingleLine;
        options.filter.maxLengthBytes = 16;
        field->Synchronize(std::format("{:.4g}", isBlack ? m_black : m_white), options);
        field->SetEnabled(paused);
        field->SetTooltip(isBlack ? "Black level" : "White level");
        RetainedEditorForm::Place(*field, {x, 2, fieldWidth, 18});
        field->AddEventListener(UI::UIEventType::ValueChanged, [this, isBlack, refresh](UI::UIEvent& event)
                                {
            const auto& text = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
            float value = 0;
            const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (ec != std::errc{} || end != text.data() + text.size() || !std::isfinite(value))
                return;
            if (isBlack ? value >= m_white : value <= m_black)
                return;
            (isBlack ? m_black : m_white) = value;
            refresh(); });
        levels->AddChild(std::move(field));
    };
    makeLimit(true, labelWidth);
    const float trackX = labelWidth + fieldWidth + 7;
    const auto colorIndex = m_attachment >= 0 ? static_cast<size_t>(m_attachment) : pass.colorAttachments.size();
    const auto texture = colorIndex < pass.colorAttachments.size() && pass.colorAttachments[colorIndex].view ?
                             pass.colorAttachments[colorIndex].view->GetTexture() :
                             nullptr;
    const bool hdr = texture && (texture->GetDesc().format == Render::TextureFormat::RGBA16F || texture->GetDesc().format == Render::TextureFormat::RGBA32F);
    auto range = std::make_unique<UI::MinMaxSlider>("frame-debug-level-range");
    range->SetRange((std::min)(0.0f, m_black), (std::max)(hdr ? 16.0f : 1.0f, m_white));
    range->SetValues(m_black, m_white);
    range->SetStep(0.001f);
    range->SetFocusable(true);
    range->SetEnabled(paused);
    range->SetTooltip(std::format("Levels  {:.4g} - {:.4g}", m_black, m_white));
    range->SetAccessibilityLabel("Output levels");
    RetainedEditorForm::Place(*range, {trackX, 5, trackWidth, 13});
    range->OnValueChanged = [this, refresh](float black, float white)
    {
        if (!(black < white))
            return;
        m_black = black;
        m_white = white;
        refresh();
    };
    levels->AddChild(std::move(range));
    makeLimit(false, trackX + trackWidth + 7);
    AddShellButton(*levels, "frame-debug-reset-levels", "Reset", levelsWidth - resetWidth, resetWidth, [this]
                   {
        m_channels = 7;
        m_black = 0;
        m_white = 1;
        RefreshReplayPreview(); },
                   false,
                   paused)
        .SetTooltip("Restore RGB and levels 0 to 1");
    RetainedEditorForm::Place(*levels, {levelsX, wide ? 0.0f : 23.0f, levelsWidth, 23});
    bar->AddChild(std::move(levels));
    form.Add(std::move(bar), wide ? 23.0f : 46.0f);
}

void FrameDebuggerPanel::SetContinuousCaptureEnabled(const bool enabled)
{
    m_selectLastOnCapture = enabled && !IsContinuousCaptureEnabled();
    NLS::Render::FrameDebugCaptureStore::Instance().SetContinuousEnabled(enabled, Render::TryGetLocatedDriver() != nullptr);
    m_statusText = enabled ? "Continuous capture enabled." : "Continuous capture disabled.";
}

bool FrameDebuggerPanel::IsContinuousCaptureEnabled() const
{
    return NLS::Render::FrameDebugCaptureStore::Instance().IsContinuousEnabled();
}

void FrameDebuggerPanel::SelectEvent(const size_t index)
{
    if (m_events.empty())
        return;
    const auto next = (std::min)(index, m_events.size() - 1u);
    if (m_selectedIndex != next)
        ResetInspection();
    m_selectedIndex = next;
    m_revealSelection = true;
    MarkContentDirty();
}

void FrameDebuggerPanel::StepNextEvent()
{
    if (!m_events.empty())
        SelectEvent(m_selectedIndex + 1u);
}

void FrameDebuggerPanel::StepPreviousEvent()
{
    if (m_selectedIndex > 0u)
        SelectEvent(m_selectedIndex - 1u);
}

void FrameDebuggerPanel::TogglePassCollapsed(const size_t passOrdinal)
{
    if (m_collapsedPasses.contains(passOrdinal))
        m_collapsedPasses.erase(passOrdinal);
    else
        m_collapsedPasses.insert(passOrdinal);
}

void FrameDebuggerPanel::PollCapture()
{
    auto& store = NLS::Render::FrameDebugCaptureStore::Instance();
    if (!store.HasCapturedFrame())
        return;
    ResetInspection();
    m_events = store.TakeCapturedFrame(&m_replayStream);
    m_hasCapture = !m_events.empty();
    // Keep the user's place across continuous-capture replacements.
    m_selectedIndex = m_events.empty() ? 0u : (std::min)(m_selectedIndex, m_events.size() - 1u);
    if (m_selectLastOnCapture && !m_events.empty())
    {
        m_selectedIndex = m_events.size() - 1;
        m_selectLastOnCapture = false;
        m_revealSelection = true;
    }
    if (!store.IsContinuousEnabled())
    {
        m_collapsedPasses.clear();
        m_revealSelection = true;
    }
    m_statusText = "Captured " + std::to_string(m_events.size()) + " events.";
}

void FrameDebuggerPanel::OnOpenChanged(const bool opened)
{
    if (opened)
        return;
    if (IsContinuousCaptureEnabled())
        SetContinuousCaptureEnabled(false);
    ReleasePreviews();
}

void FrameDebuggerPanel::BuildEventTree(UI::UIElement& root, const float width, const float height)
{
    auto search = std::make_unique<UI::TextField>("frame-debug-search");
    UI::TextFieldOptions options;
    options.placeholder = "Search events";
    options.commitMode = UI::ETextFieldCommitMode::Continuous;
    options.filter.maxLengthBytes = 256;
    search->Synchronize(m_search, options);
    ApplyPanelSearchField(*search);
    RetainedEditorForm::Place(*search, {4, 26, width - 8, 18});
    search->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event)
                             {
        m_search = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
        m_treeOffset = 0;
        m_revealSelection = m_search.empty(); });
    root.AddChild(std::move(search));

    struct Row
    {
        size_t index;
        size_t pass;
        bool header;
        bool indented;
    };
    using Type = NLS::Render::FrameDebugEventType;
    constexpr float rowHeight = 18.0f;
    const float viewHeight = (std::max)(1.0f, height - 47.0f);
    std::vector<Row> rows;
    rows.reserve(m_events.size());
    size_t ordinal = 0;
    size_t selectedRow = m_events.size() * 2;
    for (size_t first = 0; first < m_events.size();)
    {
        const bool grouped = m_events[first].type == Type::BeginRenderPass;
        size_t end = first + 1;
        if (grouped)
        {
            while (end < m_events.size() && m_events[end].type != Type::BeginRenderPass)
            {
                if (m_events[end++].type == Type::EndRenderPass)
                    break;
            }
            if (m_revealSelection && m_selectedIndex >= first && m_selectedIndex < end)
                m_collapsedPasses.erase(ordinal);
        }
        const size_t startRow = rows.size();
        if (grouped)
            rows.push_back({first, ordinal, true, false});
        const bool searching = !m_search.empty();
        const bool matchPass = grouped && searching && MatchesEvent(m_events[first], m_search);
        if (!grouped || searching || !m_collapsedPasses.contains(ordinal))
        {
            for (size_t index = first; index < end; ++index)
            {
                if (searching && !matchPass && !MatchesEvent(m_events[index], m_search))
                    continue;
                if (index == m_selectedIndex)
                    selectedRow = rows.size();
                rows.push_back({index, ordinal, false, grouped});
            }
        }
        if (grouped)
        {
            if (searching && rows.size() == startRow + 1)
                rows.pop_back();
            ++ordinal;
        }
        first = end;
    }

    if (m_revealSelection && selectedRow < rows.size())
    {
        const float top = static_cast<float>(selectedRow) * rowHeight;
        m_treeOffset = (std::clamp)(m_treeOffset, top + rowHeight - (std::max)(viewHeight, rowHeight), top);
    }
    m_revealSelection = false;
    auto tree = std::make_unique<UI::ScrollView>("frame-debug-tree");
    UI::ScrollViewOptions scroll;
    scroll.region.size = {width, viewHeight};
    scroll.region.border = false;
    scroll.region.offset = {0, 47};
    scroll.syncOffsetOnReconcile = true;
    tree->Synchronize(scroll);
    tree->SetContentExtent({width, rowHeight * static_cast<float>(rows.size())});
    tree->SetOffset({0, m_treeOffset});
    m_treeOffset = tree->GetScrollOffset().y;
    tree->SetScrollChangedCallback([this](Maths::Vector2 position)
                                   { m_treeOffset = position.y; });
    if (rows.empty())
        AddPanelEmptyState(*tree, "frame-debug-no-match", "No matching events", 4, 0, width - 8);

    const size_t firstVisible = static_cast<size_t>(m_treeOffset / rowHeight);
    const size_t last = (std::min)(rows.size(), firstVisible + static_cast<size_t>(viewHeight / rowHeight) + 3);
    for (size_t i = firstVisible > 0 ? firstVisible - 1 : 0; i < last; ++i)
    {
        const auto& row = rows[i];
        const auto& event = m_events[row.index];
        const std::string id = row.header ? "frame-debug-pass/" + std::to_string(row.pass) :
                                            "frame-debug-event/" + std::to_string(row.index);
        auto button = std::make_unique<UI::Button>(id);
        const bool folded = m_search.empty() && m_collapsedPasses.contains(row.pass);
        const auto label = row.header ? std::string("Pass ") + std::to_string(row.pass + 1) + "  " + event.name :
                                        std::to_string(row.index + 1) + "  " + DescribeEvent(event);
        if (row.header)
            AddDisclosure(*button, !folded);
        const auto eventName = event.name.empty() ? event.pipelineName : event.name;
        const std::string caption = std::to_string(row.index + 1) + "   " + Render::FrameDebugEventTypeName(event.type) + "  " + eventName;
        button->SetText(row.header ? label : caption);
        button->SetTooltip(label);
        const bool selected = !row.header && row.index == m_selectedIndex;
        ApplyPanelRow(*button, selected);
        button->AddClass("analysis-row");
        if (row.header)
            button->AddClass("analysis-foldout");
        button->SetSelected(selected);
        const float inset = row.indented ? 16.0f : 2.0f;
        RetainedEditorForm::Place(*button, {inset, static_cast<float>(i) * rowHeight, width - inset - 4, rowHeight});
        button->AddEventListener(UI::UIEventType::Click, [this, row](UI::UIEvent&)
                                 {
            if (!row.header)
                SelectEvent(row.index);
            else if (m_search.empty())
                TogglePassCollapsed(row.pass);
            else
            {
                m_search.clear();
                SelectEvent(row.index);
            } });
        tree->AddChild(std::move(button));
    }
    root.AddChild(std::move(tree));
}

void FrameDebuggerPanel::BuildPreview(RetainedEditorForm& form, const float width)
{
    if (!m_replayView && (m_attachment != 0 || m_channels != 7 || m_black != 0 || m_white != 1))
    {
        form.Label("frame-debug-no-preview", "Replay required for selected output");
        return;
    }
    {
        std::shared_ptr<NLS::Render::RHITextureView> previewView;
        std::string previewName;
        uint32_t previewWidth = 0u;
        uint32_t previewHeight = 0u;
        std::string source = "Event snapshot";
        if (m_replayEventIndex == static_cast<int64_t>(m_selectedIndex) && m_replayView != nullptr &&
            m_replayTexture != nullptr)
        {
            previewView = m_replayView;
            previewName = m_replayTexture->GetDesc().debugName;
            previewWidth = m_replayTexture->GetDesc().extent.width;
            previewHeight = m_replayTexture->GetDesc().extent.height;
            source = "Replay";
        }
        else
        {
            const NLS::Render::FrameDebugEvent* previewSource = nullptr;
            for (size_t index = m_selectedIndex;;)
            {
                const auto& candidate = m_events[index];
                const bool pass = candidate.type == NLS::Render::FrameDebugEventType::BeginRenderPass;
                if (index != m_selectedIndex && candidate.type == NLS::Render::FrameDebugEventType::EndRenderPass)
                    break;
                if (pass || (index == m_selectedIndex && candidate.renderTargetView))
                {
                    previewSource = &candidate;
                    if (pass)
                        source = "Pass target";
                    break;
                }
                if (index == 0u)
                    break;
                --index;
            }
            if (previewSource != nullptr)
            {
                previewView = previewSource->renderTargetView;
                previewName = previewSource->renderTargetName;
                previewWidth = previewSource->renderTargetWidth;
                previewHeight = previewSource->renderTargetHeight;
                if (previewWidth == 0u || previewHeight == 0u)
                {
                    for (size_t index = m_selectedIndex;;)
                    {
                        const auto& candidate = m_events[index];
                        if (candidate.type == NLS::Render::FrameDebugEventType::BeginRenderPass &&
                            candidate.renderTargetWidth > 0u)
                        {
                            previewName = candidate.renderTargetName;
                            previewWidth = candidate.renderTargetWidth;
                            previewHeight = candidate.renderTargetHeight;
                            break;
                        }
                        if (index == 0u)
                            break;
                        --index;
                    }
                }
            }
        }
        if (previewView != nullptr)
        {
            if (auto* driver = NLS::Render::TryGetLocatedDriver())
            {
                if (previewView.get() != m_previewViewToken)
                {
                    m_previewTextureId = NLS::Render::DriverUIAccess::RegisterUiTextureView(
                        *driver, previewView, NLS::UI::UiTextureSynchronizationScope::PreviousFrameOrStatic);
                    m_previewViewToken = previewView.get();
                    m_previewView = previewView;
                }
                if (m_previewTextureId.IsValid())
                {
                    auto image = std::make_unique<NLS::UI::Image>("frame-debug-preview-image");
                    NLS::UI::ImageOptions options;
                    options.textureId = m_previewTextureId.value;
                    options.textureGeneration = m_previewTextureId.generation;
                    options.fit = UI::EImageFit::Contain;
                    options.textureWidth = previewWidth;
                    options.textureHeight = previewHeight;
                    const auto convention = NLS::Render::GetRenderSurfaceConvention(driver->GetNativeDeviceInfo().backend);
                    if (convention.RequiresPresentedTextureVerticalFlip())
                    {
                        options.hasTextureUv = true;
                        options.uvTopLeft = {0, 1};
                        options.uvBottomRight = {1, 0};
                    }
                    (void)image->Synchronize(options);
                    const float aspect = previewWidth > 0u && previewHeight > 0u ? static_cast<float>(previewHeight) / static_cast<float>(previewWidth) : 0.5625f;
                    const float previewBoxHeight = (std::min)(width * aspect, 355.0f);
                    form.Add(std::move(image), previewBoxHeight);
                    form.Label("frame-debug-preview-caption",
                               source + "  " + previewName + " " + std::to_string(previewWidth) + "x" + std::to_string(previewHeight));
                    return;
                }
            }
        }
    }

    form.Label("frame-debug-no-preview", "No render target for this event");
}

void FrameDebuggerPanel::PrepareContent()
{
    if (NLS::Render::FrameDebugCaptureStore::Instance().HasCapturedFrame())
        MarkContentDirty();
    ObserveContent(IsContinuousCaptureEnabled(), m_selectedIndex, m_statusText, m_treeWidth, m_search);
    ObserveContent(m_attachment, m_channels, m_black, m_white, m_replayView.get());
    ObserveContent(m_collapsedPasses, m_collapsedSections);
}

std::unique_ptr<UI::UIElement> FrameDebuggerPanel::BuildContent(const float width, const float height)
{
    UI::IdentityScopeGuard identity(GetContentIdentity());
    PollCapture();
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "frame-debugger");
    RetainedEditorForm::Place(*root, {0, 0, width, height});
    ApplyPanelSurface(*root);
    root->AddClass("analysis-window");
    auto& toolbar = AddPanelToolbar(*root, "frame-debug-toolbar", 0, 0, width, 23);
    const bool continuous = IsContinuousCaptureEnabled();
    AddShellButton(toolbar, "frame-debug-enable", continuous ? "Disable" : "Enable", 4, 74, [this]
                   { SetContinuousCaptureEnabled(!IsContinuousCaptureEnabled()); },
                   continuous)
        .SetTooltip("Toggle continuous capture");
    AddShellButton(toolbar, "frame-debug-capture", "Capture", 82, 76, [this]
                   { CaptureNextFrame(); },
                   false,
                   !continuous)
        .SetTooltip("Capture Next Frame");
    auto slider = std::make_unique<UI::Slider>("frame-debug-limit");
    UI::SliderOptions limit;
    limit.range = {1.0, static_cast<double>((std::max)(size_t{1}, m_events.size())), 1.0};
    limit.value = static_cast<double>(m_selectedIndex + 1);
    slider->Synchronize(limit);
    slider->SetEnabled(m_events.size() > 1);
    slider->SetTooltip("Event limit");
    RetainedEditorForm::Place(*slider, {162, 2, width - 348, 19});
    slider->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event)
                             { SelectEvent(static_cast<size_t>(static_cast<const UI::Slider&>(*event.target).GetValue()) - 1); });
    toolbar.AddChild(std::move(slider));
    AddShellLabel(toolbar, "frame-debug-index", m_hasCapture ? std::to_string(m_selectedIndex + 1) + " / " + std::to_string(m_events.size()) : "0 / 0", width - 182, 110);
    AddStepButton(toolbar, "frame-debug-prev", "Previous Event", width - 55, false, m_selectedIndex > 0, [this]
                  { StepPreviousEvent(); });
    AddStepButton(toolbar, "frame-debug-next", "Next Event", width - 29, true, m_selectedIndex + 1 < m_events.size(), [this]
                  { StepNextEvent(); });

    auto& actions = AddPanelToolbar(*root, "frame-debug-actions", 0, height - 23, width, 23);
    AddShellButton(actions, "frame-debug-recapture", "Recapture", 4, 86, [this]
                   { RecaptureFromSelectedEvent(); },
                   false,
                   m_hasCapture)
        .SetTooltip("Recapture From Event");
    AddShellButton(actions, "frame-debug-replay", "Replay", 94, 68, [this]
                   { ReplayToSelectedEvent(); },
                   false,
                   m_hasCapture && !m_replayStream.empty() && !continuous)
        .SetTooltip("Replay To Event");
    AddShellLabel(actions, "status", m_statusText, 168, width - 172).SetTooltip(m_statusText);
    if (!m_hasCapture)
    {
        AddPanelEmptyState(*root, "frame-debug-empty", "No frame events captured", 8, 32, width - 16);
        return root;
    }

    const float minimum = (std::min)(1024.0f * 0.33f, (std::max)(0.0f, width - 205.0f));
    const float maximum = (std::max)(minimum, width - 205.0f);
    const float treeWidth = (std::clamp)(m_treeWidth > 0 ? m_treeWidth : minimum, minimum, maximum);
    BuildEventTree(*root, treeWidth, height - 23);
    const float bodyHeight = (std::max)(1.0f, height - 47);
    auto& splitter = AddPanelSplitter(*root, "frame-debug-splitter", treeWidth, 24, 5, bodyHeight);
    splitter.AddEventListener(UI::UIEventType::PointerDown, [this, treeWidth](UI::UIEvent& event)
                              {
        m_resizing = true;
        m_dragOrigin = event.position.x - treeWidth;
        event.requestPointerCapture = true; });
    splitter.AddEventListener(UI::UIEventType::PointerMove, [this, minimum, maximum](UI::UIEvent& event)
                              {
        if (m_resizing)
            m_treeWidth = (std::clamp)(event.position.x - m_dragOrigin, minimum, maximum); });
    splitter.AddEventListener(UI::UIEventType::PointerUp, [this](UI::UIEvent&)
                              { m_resizing = false; });

    const float detailWidth = (std::max)(1.0f, width - treeWidth - 5);
    RetainedEditorForm form("frame-debug-details", detailWidth, bodyHeight - 23);
    const auto& selected = m_events[m_selectedIndex];
    const std::string heading = "Event " + std::to_string(m_selectedIndex + 1) + "  " + DescribeEvent(selected);
    const auto shaderText = [](const std::string& name, const std::string& entry, const uint64_t bytes)
    {
        if (name.empty())
            return std::string("-");
        return name + (entry.empty() ? std::string{} : ":" + entry) + (bytes > 0 ? " (" + std::to_string(bytes) + " B)" : std::string{});
    };
    const auto display = [](const std::string& name)
    { return name.empty() ? std::string("-") : name; };
    const auto* target = &selected;
    if (target->renderTargetName.empty())
    {
        for (size_t index = m_selectedIndex; index > 0; --index)
        {
            const auto& candidate = m_events[index - 1];
            if (candidate.type == Render::FrameDebugEventType::EndRenderPass)
                break;
            if (candidate.type == Render::FrameDebugEventType::BeginRenderPass)
            {
                target = &candidate;
                break;
            }
        }
    }
    const auto replay = std::find_if(m_replayStream.begin(), m_replayStream.end(), [this](const auto& entry)
                                     { return entry.eventIndex == m_selectedIndex && (entry.kind == Render::FrameReplayKind::Draw || entry.kind == Render::FrameReplayKind::Dispatch); });
    if (replay != m_replayStream.end() && m_mesh.empty() && m_parameters.empty())
        InspectFrameDebugCommand(*replay, nullptr, m_mesh, m_parameters);
    static constexpr std::array queues{"Graphics", "Compute", "Copy"};
    const EventProperties fields{
        {"frame", "Frame", std::to_string(selected.frameId)},
        {"buffer", "Command buffer", std::to_string(selected.commandBufferIndex + 1)},
        {"queue", "Queue", queues.at(static_cast<size_t>(selected.queue))},
        {"type", "Event type", Render::FrameDebugEventTypeName(selected.type)},
        {"counts", "Counts", display(DescribeCounts(selected))},
        {"pipeline", "Pipeline", display(selected.pipelineName)},
        {"target", "RenderTarget", display(target->renderTargetName)},
        {"size", "Size", target->renderTargetWidth ? std::to_string(target->renderTargetWidth) + " x " + std::to_string(target->renderTargetHeight) : "-"},
        {"resource", "Resource", display(selected.resourceName)},
        {"shaders", "Vertex shader", shaderText(selected.vertexShaderName, selected.vertexShaderEntryPoint, selected.vertexShaderBytecodeBytes)},
        {"fragment", "Fragment shader", shaderText(selected.fragmentShaderName, selected.fragmentShaderEntryPoint, selected.fragmentShaderBytecodeBytes)},
        {"compute", "Compute shader", shaderText(selected.computeShaderName, selected.computeShaderEntryPoint, selected.computeShaderBytecodeBytes)},
        {"topology", "Topology", display(selected.primitiveTopologyName)},
        {"material", "Material", display(selected.materialName)},
        {"object", "Object", selected.objectIndex >= 0 ? "#" + std::to_string(selected.objectIndex) : "-"}};
    EventProperties buffers{{"buffers", "Vertex buffer", display(selected.vertexBufferName)},
                            {"indexbuffer", "Index buffer", display(selected.indexBufferName)}};
    EventProperties textures;
    const auto resources = [](EventProperties& into, const std::vector<std::string>& names, const std::string& id, const std::string& label)
    {
        for (size_t index = 0; index < names.size(); ++index)
            into.push_back({index == 0 ? id : id + "/" + std::to_string(index), label + " " + std::to_string(index), names[index]});
        if (names.empty())
            into.push_back({id, label, "-"});
    };
    resources(textures, selected.boundTextureNames, "textures", "Texture");
    resources(buffers, selected.boundBufferNames, "boundbuffers", "Buffer");
    const float rowWidth = (std::max)(1.0f, detailWidth - 8);
    const auto addSection = [&](const std::string& name, const EventProperties& data)
    {
        const auto id = "frame-debug-foldout/" + name;
        const bool open = !m_collapsedSections.contains(name);
        auto header = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, id + "/header");
        header->AddClass("editor-panel-toolbar");
        auto toggle = std::make_unique<UI::Button>(id);
        toggle->SetText(name);
        toggle->SetExpanded(open);
        toggle->SetAccessibilityLabel(name);
        ApplyPanelRow(*toggle, false);
        toggle->AddClass("analysis-row");
        toggle->AddClass("analysis-foldout");
        RetainedEditorForm::Place(*toggle, {0, 0, rowWidth - (data.empty() ? 0 : 54), 20});
        AddDisclosure(*toggle, open);
        toggle->AddEventListener(UI::UIEventType::Click, [this, name](UI::UIEvent&)
                                 {
            if (m_collapsedSections.erase(name) == 0)
                m_collapsedSections.insert(name); });
        header->AddChild(std::move(toggle));
        if (!data.empty())
        {
            AddShellButton(*header, "frame-debug-copy/" + name, "Copy", rowWidth - 54, 54, [text = PropertyText(data)]
                           { CopyEventText(text); },
                           false,
                           UI::UIClipboardSystem::Get() != nullptr)
                .SetTooltip("Copy " + name);
        }
        form.Add(std::move(header), 22);
        if (open)
            AddPropertyRows(form, data, rowWidth);
        return open;
    };
    auto& detailBar = AddPanelToolbar(*root, "frame-debug-detail-toolbar", treeWidth + 5, 24, detailWidth, 23);
    AddShellLabel(detailBar, "frame-debug-selection", heading, 4, detailWidth - 123).SetTooltip(heading);
    AddShellButton(detailBar, "frame-debug-copy-event", "Copy Event Info", detailWidth - 117, 114, [text = heading + "\n" + PropertyText(fields) + PropertyText(textures) + PropertyText(buffers) + PropertyText(m_mesh) + PropertyText(m_parameters)]
                   { CopyEventText(text); },
                   false,
                   UI::UIClipboardSystem::Get() != nullptr);
    if (addSection("Output", {}))
    {
        BuildOutputControls(form, rowWidth);
        BuildPreview(form, rowWidth);
    }
    if (replay != m_replayStream.end() && !IsContinuousCaptureEnabled())
    {
        const size_t offset = static_cast<size_t>(std::distance(m_replayStream.begin(), replay));
        form.Button("frame-debug-read-buffers", m_readBuffers ? "Refresh buffer values" : "Read buffer values", [this, offset]
                    {
            auto* driver = Render::TryGetLocatedDriver();
            if (!driver || offset >= m_replayStream.size() || m_replayStream[offset].eventIndex != m_selectedIndex)
                return;
            const auto device = Render::DriverRendererAccess::GetExplicitDevice(*driver);
            if (!device)
                return;
            m_mesh.clear();
            m_parameters.clear();
            InspectFrameDebugCommand(m_replayStream[offset], device.get(), m_mesh, m_parameters);
            m_readBuffers = true;
            MarkContentDirty(); });
    }
    if (!m_mesh.empty())
        addSection("Meshes", m_mesh);
    if (!m_parameters.empty())
        addSection("Shader Properties", m_parameters);
    addSection("Details", fields);
    const bool showTextures = addSection("Textures", textures);
    if (showTextures && !selected.boundTextureViews.empty())
    {
        if (auto* driver = NLS::Render::TryGetLocatedDriver())
        {
            const auto convention = NLS::Render::GetRenderSurfaceConvention(driver->GetNativeDeviceInfo().backend);
            const size_t boundShown = (std::min)(selected.boundTextureViews.size(), size_t{4u});
            for (size_t boundIndex = 0u; boundIndex < boundShown; ++boundIndex)
            {
                const auto& boundView = selected.boundTextureViews[boundIndex];
                if (boundView == nullptr)
                    continue;
                auto found = m_boundPreviewIds.find(boundView.get());
                NLS::UI::UiTextureId boundTextureId{};
                if (found != m_boundPreviewIds.end())
                {
                    boundTextureId = found->second;
                }
                else
                {
                    boundTextureId = NLS::Render::DriverUIAccess::RegisterUiTextureView(
                        *driver, boundView, NLS::UI::UiTextureSynchronizationScope::PreviousFrameOrStatic);
                    m_boundPreviewIds.emplace(boundView.get(), boundTextureId);
                    m_boundPreviewKeepAlive.push_back(boundView);
                }
                if (!boundTextureId.IsValid())
                    continue;
                auto image = std::make_unique<NLS::UI::Image>(
                    "frame-debug-bound-texture-image/" + std::to_string(boundIndex));
                NLS::UI::ImageOptions options;
                options.textureId = boundTextureId.value;
                options.textureGeneration = boundTextureId.generation;
                const auto boundTexture = boundView->GetTexture();
                const uint32_t boundWidth = boundTexture != nullptr ? boundTexture->GetDesc().extent.width : 0u;
                const uint32_t boundHeight = boundTexture != nullptr ? boundTexture->GetDesc().extent.height : 0u;
                options.fit = UI::EImageFit::Contain;
                options.textureWidth = boundWidth;
                options.textureHeight = boundHeight;
                if (convention.RequiresPresentedTextureVerticalFlip())
                {
                    options.hasTextureUv = true;
                    options.uvTopLeft = {0, 1};
                    options.uvBottomRight = {1, 0};
                }
                (void)image->Synchronize(options);
                form.Add(std::move(image), 140.0f);
                form.Label("frame-debug-bound-texture-caption/" + std::to_string(boundIndex),
                           "Bound texture: " + (boundTexture != nullptr ? boundTexture->GetDesc().debugName : std::string("-")));
            }
        }
    }

    addSection("Buffers", buffers);
    auto detail = form.Finish();
    auto layout = detail->GetLayout();
    layout.offsetMin = {treeWidth + 5, 47};
    detail->SetLayout(layout);
    root->AddChild(std::move(detail));
    return root;
}
} // namespace NLS::Editor
