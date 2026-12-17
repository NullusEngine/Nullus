#include "ECSBakingPanel.h"
#include "UI/Controls/TextField.h"
#include "UI/Documents/UIElementFactory.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "UI/Controls/PanelTreeBuilders.h"
#include "UI/Core/DisabledScope.h"
#include "UI/Core/UIElement.h"

namespace NLS::Editor
{
namespace
{
    // The control row and the entity list are laid out against one surface, so their heights are
    // summed rather than measured from a window: the panel draws into its own draw list and the
    // layout is the description of what that list will contain.
    constexpr float kRowHeight = 24.0f;
    constexpr float kRowGap = 4.0f;
    constexpr uint64_t kEntityRowIdentityBase = 0x2000u;
    constexpr float kButtonWidth = 120.0f;
    constexpr float kEntityListHeight = 220.0f;
    constexpr float kLineHeight = 18.0f;
    // The left indent of a component's detail, so a child row reads as belonging to its header.
    constexpr float kIndentWidth = 16.0f;
}

ECSBakingPanel::ECSBakingPanel(const std::string& name, const bool opened,
    SceneBakingService& service, std::filesystem::path assetsRoot,
    std::function<bool(const std::filesystem::path&)> import)
    : NLS::UI::Panel([&name, opened]
    {
        NLS::UI::PanelSpec spec;
        spec.name = name;
        spec.identity = "ecs-baking";
        spec.dock = NLS::UI::EPanelDock::Right;
        spec.opened = opened;
        spec.minSize = {360.0f, 260.0f};
        return spec;
    }()), m_service(service), m_assetsRoot(std::move(assetsRoot)), m_import(std::move(import))
{
}

void ECSBakingPanel::PrepareContent()
{
    const auto& result = m_service.GetLastResult();
    ObserveContent(m_service.IsLive(), m_service.GetUnavailableReason(), m_service.GetBakeCount(), m_service.GetPreview().GetWorld().GetEntityCount(), result.diagnostics, static_cast<bool>(result.artifact));
}

std::unique_ptr<UI::UIElement> ECSBakingPanel::BuildContent(float surfaceWidth, float surfaceHeight)
{
    const bool live = m_service.IsLive();
    const auto unavailable = m_service.GetUnavailableReason();
    const auto& result = m_service.GetLastResult();
    const size_t entityCount = m_service.GetPreview().GetWorld().GetEntityCount();

    auto root = std::make_unique<NLS::UI::UIElement>(
        NLS::UI::UIElementType::ScrollView, "ecsBaking");
    {
        NLS::UI::UILayoutParams layout;
        layout.mode = NLS::UI::UILayoutMode::Absolute;
        layout.size = { surfaceWidth, surfaceHeight };
        layout.offsetMin = { 0.0f, 0.0f };
        layout.anchorMin = { 0.0f, 0.0f };
        layout.anchorMax = { 0.0f, 0.0f };
        root->SetLayout(layout);
        NLS::UI::UIStyle style = root->GetStyle();
        style.backgroundColor = { 0.0f, 0.0f, 0.0f, 0.0f };
        root->SetStyle(style);
        root->SetInteractive(false);
    }

    // ---- Rows -------------------------------------------------------------
    float y = 0.0f;

    // A row of text is where the panel's own words go. The checkbox and buttons are interactive;
    // a label is not, or a routed click would report the label instead of the control beside it.
    auto appendRowLabel = [&root, surfaceWidth](const std::string& identity, const std::string& text,
        const float rowY, const float rowX, const NLS::Maths::Color& color)
    {
        auto element = NLS::UI::CreateElement(NLS::UI::UIElementType::Text, identity);
        if (element == nullptr)
            return static_cast<NLS::UI::UIElement*>(nullptr);
        NLS::UI::UILayoutParams layout;
        layout.mode = NLS::UI::UILayoutMode::Absolute;
        layout.size = { std::max(1.0f, surfaceWidth - rowX), kLineHeight };
        layout.offsetMin = { rowX, rowY };
        layout.anchorMin = { 0.0f, 0.0f };
        layout.anchorMax = { 0.0f, 0.0f };
        element->SetLayout(layout);
        NLS::UI::UIStyle style = element->GetStyle();
        style.color = color;
        style.backgroundColor = { 0.0f, 0.0f, 0.0f, 0.0f };
        element->SetStyle(style);
        element->SetText(text);
        element->SetInteractive(false);
        auto* result = element.get();
        root->AddChild(std::move(element));
        return result;
    };

    // A toggle row: an interactive Toggle element carrying its own value, so the panel reads the
    // state back from what the router reports rather than from an ImGui local.
    auto appendToggle = [&root](const std::string& identity, const std::string& label,
        const float rowY, const bool value)
    {
        auto element = NLS::UI::CreateElement(
            NLS::UI::UIElementType::Toggle, identity);
        if (element == nullptr)
            return static_cast<NLS::UI::UIElement*>(nullptr);
        NLS::UI::UILayoutParams layout;
        layout.mode = NLS::UI::UILayoutMode::Absolute;
        layout.size = { 160.0f, kRowHeight };
        layout.offsetMin = { 0.0f, rowY };
        layout.anchorMin = { 0.0f, 0.0f };
        layout.anchorMax = { 0.0f, 0.0f };
        element->SetLayout(layout);
        NLS::UI::UIStyle style = element->GetStyle();
        style.backgroundColor = { 0.0f, 0.0f, 0.0f, 0.0f };
        element->SetStyle(style);
        element->SetText(label);
        element->SetInteractive(true);
        element->SetSelected(value);
        auto* result = element.get();
        root->AddChild(std::move(element));
        return result;
    };

    // A push button: an interactive Button carrying its label.
    auto appendButton = [&root](const std::string& identity, const std::string& label,
        const float rowY, const float rowX)
    {
        auto element = NLS::UI::CreateElement(
            NLS::UI::UIElementType::Button, identity);
        if (element == nullptr)
            return static_cast<NLS::UI::UIElement*>(nullptr);
        NLS::UI::UILayoutParams layout;
        layout.mode = NLS::UI::UILayoutMode::Absolute;
        layout.size = { kButtonWidth, kRowHeight };
        layout.offsetMin = { rowX, rowY };
        layout.anchorMin = { 0.0f, 0.0f };
        layout.anchorMax = { 0.0f, 0.0f };
        element->SetLayout(layout);
        NLS::UI::UIStyle style = element->GetStyle();
        style.backgroundColor = { 0.10f, 0.12f, 0.16f, 1.0f };
        element->SetStyle(style);
        element->SetText(label);
        element->SetInteractive(true);
        auto* result = element.get();
        root->AddChild(std::move(element));
        return result;
    };

    const bool actionsEnabled = unavailable.empty();
    // One condition disables the whole action group, so one scope expresses it. Every element built
    // inside comes out disabled, and because the hit test refuses a disabled element without
    // descending, that covers their children too -- the toggle's own parts included.
    std::optional<NLS::UI::DisabledScopeGuard> disabledActions;
    if (!actionsEnabled)
        disabledActions.emplace();
    if (auto* toggle = appendToggle("##liveBaking", "Live Baking", y, live))
        toggle->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&)
                                 { m_service.SetLive(!m_service.IsLive()); });
    y += kRowHeight + kRowGap;
    if (auto* incremental = appendButton("##bakeIncremental", "Bake Incremental", y, 0.0f))
        incremental->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&)
                                      { m_service.RequestBake(Engine::BakingMode::Incremental); });
    if (auto* full = appendButton("##bakeFull", "Bake Full", y, kButtonWidth + kRowGap))
        full->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&)
                               { m_service.RequestBake(Engine::BakingMode::Full); });
    y += kRowHeight + kRowGap;
    if (auto* exportButton = appendButton("##exportScene", "Export ECS Scene", y, 0.0f))
        exportButton->AddEventListener(UI::UIEventType::Click, [this](UI::UIEvent&)
                                       { ExportScene(); });
    disabledActions.reset();

    {
        auto field = std::make_unique<UI::TextField>("##outputPath");
        NLS::UI::UILayoutParams layout;
        layout.mode = NLS::UI::UILayoutMode::Absolute;
        layout.size = {std::max(120.0f, surfaceWidth - kButtonWidth - kRowGap * 2.0f), kRowHeight};
        layout.offsetMin = {kButtonWidth + kRowGap, y};
        layout.anchorMin = {0.0f, 0.0f};
        layout.anchorMax = {0.0f, 0.0f};
        field->SetLayout(layout);
        NLS::UI::UIStyle style = field->GetStyle();
        style.backgroundColor = {0.08f, 0.09f, 0.12f, 1.0f};
        field->SetStyle(style);
        UI::TextFieldOptions options;
        options.commitMode = UI::ETextFieldCommitMode::Continuous;
        field->Synchronize(m_output, options);
        field->SetInteractive(actionsEnabled);
        field->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event)
                                { m_output = static_cast<const UI::TextField&>(*event.target).GetEditBuffer(); });
        root->AddChild(std::move(field));
    }
    y += kRowHeight + kRowGap;

    if (!unavailable.empty())
    {
        appendRowLabel("##unavailable", unavailable, y, 0.0f, { 0.95f, 0.55f, 0.35f, 1.0f });
        y += kLineHeight;
    }
    if (!m_exportMessage.empty())
    {
        appendRowLabel("##exportMessage", m_exportMessage, y, 0.0f, { 0.60f, 0.80f, 0.60f, 1.0f });
        y += kLineHeight;
    }

    appendRowLabel("##previewCount", "CPU Preview: " + std::to_string(entityCount) + " entities",
        y, 0.0f, { 0.80f, 0.82f, 0.86f, 1.0f });
    y += kLineHeight;
    appendRowLabel("##bakerStats",
        "Bakers rebuilt: " + std::to_string(result.statistics.rebuilt) +
        "   Reused: " + std::to_string(result.statistics.reused) +
        "   Removed: " + std::to_string(result.statistics.removed),
        y, 0.0f, { 0.80f, 0.82f, 0.86f, 1.0f });
    y += kLineHeight;

    for (const auto& diagnostic : result.diagnostics)
    {
        appendRowLabel("##diagnostic", diagnostic, y, 0.0f, { 0.95f, 0.55f, 0.35f, 1.0f });
        y += kLineHeight;
    }

    // ---- Entity list -------------------------------------------------------
    //
    // A clipped list rather than one row per entity: an artifact can hold thousands, and building
    // a row for every one of them would spend the frame on rows nobody can see. Only the rows inside
    // the window are built, which is what the scroll offset is for.
    std::vector<NLS::UI::UIElement*> entityRows;
    std::unique_ptr<NLS::UI::UIElement> entityList;
    if (result.artifact)
    {
        const uint32_t visibleRows = static_cast<uint32_t>(kEntityListHeight / kLineHeight);
        std::vector<NLS::UI::SelectableRowSpec> rows;
        const uint32_t lastRow = std::min(
            static_cast<uint32_t>(result.artifact->entities.size()),
            visibleRows + 2u);
        for (uint32_t index = 0; index < lastRow; ++index)
        {
            const auto& entity = result.artifact->entities[index];
            NLS::UI::SelectableRowSpec row;
            row.label = entity.id + " (" + std::to_string(entity.components.size()) + " components)";
            row.selected = (m_selected == entity.id);
            row.identity = kEntityRowIdentityBase + index;
            rows.push_back(std::move(row));
        }

        NLS::UI::PanelTreeSizes listSizes;
        listSizes.surfaceWidth = surfaceWidth;
        listSizes.surfaceHeight = kEntityListHeight;
        entityList = NLS::UI::BuildSelectableListTree(listSizes, {}, rows, &entityRows);
        for (size_t i = 0; i < entityRows.size(); ++i)
        {
            const auto& entity = result.artifact->entities[i];
            entityRows[i]->AddEventListener(UI::UIEventType::Click, [this, id = entity.id](UI::UIEvent&)
                                            {
                m_selected = id;
                MarkContentDirty(); });
        }
        if (entityList != nullptr)
        {
            NLS::UI::UILayoutParams layout;
            layout.mode = NLS::UI::UILayoutMode::Absolute;
            layout.size = { surfaceWidth, kEntityListHeight };
            layout.offsetMin = { 0.0f, y };
            layout.anchorMin = { 0.0f, 0.0f };
            layout.anchorMax = { 0.0f, 0.0f };
            entityList->SetLayout(layout);
            root->AddChild(std::move(entityList));
        }
        // that knows the index.
        y += kEntityListHeight + kRowGap;
    }

    // ---- Selected entity ---------------------------------------------------
    if (result.artifact)
    {
        const auto selected = std::find_if(result.artifact->entities.begin(), result.artifact->entities.end(),
            [this](const auto& entity) { return entity.id == m_selected; });
        if (selected != result.artifact->entities.end())
        {
            appendRowLabel("##authoringId", "Authoring ID: " + selected->authoringId, y, 0.0f,
                { 0.85f, 0.87f, 0.92f, 1.0f });
            y += kLineHeight;

            for (const auto& component : selected->components)
            {
                // A component's value is a whole JSON object, so it is a TreeNode and collapses. A
                // panel that printed every one of them flat would spend its height on detail nobody
                // asked to see. The expanded set lives in the panel by name, because the tree is
                // rebuilt every frame and an element's own state would be discarded with it.
                const bool expanded = m_expandedComponents.count(component.name) > 0u;
                const bool isContainer = component.value.is_object() || component.value.is_array();

                auto row = NLS::UI::CreateElement(
                    isContainer ? NLS::UI::UIElementType::TreeNode
                                : NLS::UI::UIElementType::Text,
                    "##component");
                if (row == nullptr)
                    continue;
                NLS::UI::UILayoutParams layout;
                layout.mode = NLS::UI::UILayoutMode::Absolute;
                layout.size = { std::max(1.0f, surfaceWidth - kIndentWidth), kLineHeight };
                layout.offsetMin = { 0.0f, y };
                layout.anchorMin = { 0.0f, 0.0f };
                layout.anchorMax = { 0.0f, 0.0f };
                row->SetLayout(layout);
                NLS::UI::UIStyle style = row->GetStyle();
                style.color = { 0.78f, 0.80f, 0.84f, 1.0f };
                style.backgroundColor = { 0.0f, 0.0f, 0.0f, 0.0f };
                row->SetStyle(style);
                row->SetText(component.name);
                row->SetInteractive(isContainer);
                row->SetExpanded(expanded);
                if (isContainer)
                    row->AddEventListener(UI::UIEventType::Click, [this, name = component.name](UI::UIEvent&)
                                          {
                        if (!m_expandedComponents.erase(name))
                            m_expandedComponents.insert(name);
                        MarkContentDirty(); });
                root->AddChild(std::move(row));
                y += kLineHeight;

                // Only an expanded component lays out its detail; a collapsed one takes one row.
                if (expanded)
                {
                    const auto json = component.value.dump(2);
                    appendRowLabel("##componentDetail", json, y, kIndentWidth,
                        { 0.70f, 0.72f, 0.76f, 1.0f });
                    y += kLineHeight;
                }
            }
        }
    }
    return root;
}

void ECSBakingPanel::ExportScene()
{
    try
    {
        const auto relative = std::filesystem::u8path(m_output).lexically_normal();
        const auto rootPath = std::filesystem::weakly_canonical(m_assetsRoot);
        const auto destination = std::filesystem::weakly_canonical(rootPath / relative);
        const auto within = destination.lexically_relative(rootPath);
        if (relative.is_absolute() || within.empty() || *within.begin() == "..")
            m_exportMessage = "Choose an output inside the project Assets folder.";
        else if (m_service.ExportScene(destination, m_import))
            m_exportMessage = "ECS Scene exported and imported: " + relative.generic_string();
        else
            m_exportMessage = m_service.GetLastResult().diagnostics.empty() ? "ECS Scene export failed." : m_service.GetLastResult().diagnostics.front();
    }
    catch (const std::exception& exception)
    {
        m_exportMessage = exception.what();
    }
    MarkContentDirty();
}
} // namespace NLS::Editor
