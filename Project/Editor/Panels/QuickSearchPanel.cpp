#include "Panels/QuickSearchPanel.h"

#include "Assets/AssetSearchQuery.h"
#include "Assets/EditorAssetDragPayload.h"
#include "Inspector/EditorSelectionService.h"
#include "Panels/AssetBrowser.h"
#include "Panels/EditorPanelPrimitives.h"

#include <UI/Controls/Button.h>
#include <UI/Controls/Image.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/UIElement.h>
#include <UI/Layout/UIScrollRange.h>

#include <algorithm>
#include <cctype>
#include <cmath>

namespace NLS::Editor
{
namespace
{
constexpr uint64_t kQuickSearchFieldIdentity = 0x51c5ea7c4001f001ull;
constexpr size_t kMaxQuickSearchResults = 64u;

std::string LowerAscii(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

void PlaceAbsolute(UI::UIElement& element, float x, float y, float w, float h)
{
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {x, y};
    layout.size = {(std::max)(0.0f, w), (std::max)(0.0f, h)};
    layout.clipChildren = true;
    element.SetLayout(layout);
}
}

void QuickSearchPreviews::BeginLayout(const size_t visibleCapacity)
{
    if (visibleCapacity)
        m_capacity = (std::max)({m_capacity, size_t{128}, visibleCapacity * 2u + 30u});
    for (auto& [_, row] : m_pending)
        row.visible = false;
}

QuickSearchPreviews::Result QuickSearchPreviews::Bind(const std::string& key, const Clock::time_point now)
{
    if (const auto it = m_ready.find(key); it != m_ready.end())
        return it->second;
    auto [it, inserted] = m_pending.try_emplace(key);
    auto& row = it->second;
    if (inserted)
    {
        row.start = now;
        row.due = now + std::chrono::milliseconds(200);
    }
    row.visible = true;
    if (row.delivery && row.delivery->status == AssetThumbnailServiceStatus::Fresh)
    {
        auto ready = std::move(row.delivery);
        Complete(key, ready);
        return ready;
    }
    return {};
}

void QuickSearchPreviews::EndLayout()
{
    std::erase_if(m_pending, [](const auto& pair)
                  { return !pair.second.visible; });
}

bool QuickSearchPreviews::HasDue(const Clock::time_point now) const
{
    return std::any_of(m_pending.begin(), m_pending.end(), [now](const auto& pair)
                       {
        const auto& row = pair.second;
        return row.visible && (row.due <= now || (row.delivery && row.delivery->status == AssetThumbnailServiceStatus::Fresh)); });
}

bool QuickSearchPreviews::TakeDue(const std::string& key, const Clock::time_point now)
{
    const auto it = m_pending.find(key);
    if (it == m_pending.end() || !it->second.visible || it->second.due > now)
        return false;
    auto& row = it->second;
    ++row.attempts;
    if (row.attempts > 100u)
        row.due = Clock::time_point::max();
    else
        row.due = row.attempts == 1u && now < row.start + std::chrono::milliseconds(500) ? row.start + std::chrono::milliseconds(500) : now + std::chrono::milliseconds(500);
    return true;
}

void QuickSearchPreviews::Track(const std::string& key, Result result)
{
    const auto it = m_pending.find(key);
    if (it == m_pending.end() || !it->second.visible || !it->second.attempts || !result)
        return;
    if (result->status == AssetThumbnailServiceStatus::Fresh)
        Complete(key, std::move(result));
    else
        it->second.delivery = std::move(result);
}

void QuickSearchPreviews::Complete(const std::string& key, Result preview)
{
    const auto it = m_pending.find(key);
    if (!preview || it == m_pending.end() || !it->second.visible || !it->second.attempts)
        return;
    m_pending.erase(it);
    m_ready.emplace(key, std::move(preview));
    m_creationOrder.push_back(key);
    while (m_ready.size() > m_capacity)
    {
        m_ready.erase(m_creationOrder.front());
        m_creationOrder.pop_front();
    }
}

void QuickSearchPreviews::Clear()
{
    m_pending.clear();
    m_ready.clear();
    m_creationOrder.clear();
}

QuickSearchPanel::QuickSearchPanel(const std::string& title, const bool opened)
    : UI::Panel({.name = title, .identity = title, .dock = UI::EPanelDock::Floating, .opened = opened})
{
}

QuickSearchPanel::~QuickSearchPanel() = default;

void QuickSearchPanel::OpenQuickSearch()
{
    SetOpened(true);
    Focus();
    RequestContentFocus(kQuickSearchFieldIdentity);
    MarkContentDirty();
}

void QuickSearchPanel::OnOpenChanged(const bool opened)
{
    UI::Panel::OnOpenChanged(opened);
    if (!opened)
    {
        m_iconRevision.reset();
        m_previews.Clear();
        m_previewCatalog.reset();
        m_layoutRetry = {};
    }
}

void QuickSearchPanel::PrepareContent()
{
    if (!m_query.empty())
    {
        RefreshObjectReferencePickerEntries();
        const auto now = QuickSearchPreviews::Clock::now();
        if (m_previews.HasDue(now) || (m_layoutRetry != QuickSearchPreviews::Clock::time_point{} && now >= m_layoutRetry))
            MarkContentDirty();
        ObserveContent(GetObjectReferencePickerEntriesRevision(), AssetBrowser::GetActiveInstance(), m_scrollOffset, m_iconRevision ? *m_iconRevision : 0u);
    }
}

void QuickSearchPanel::RefreshResults()
{
    const auto revision = GetObjectReferencePickerEntriesRevision();
    if (m_query == m_lastQuery && revision == m_catalogRevision)
        return;
    if (m_query != m_lastQuery)
        m_scrollOffset = 0.0f;
    if (revision != m_catalogRevision)
        m_previews.Clear();
    m_lastQuery = m_query;
    m_catalogRevision = revision;
    m_results.clear();
    if (m_query.empty())
    {
        m_selectedIndex = 0u;
        return;
    }

    const auto parsed = ParseAssetSearchQuery(m_query);
    const auto nameNeedle = LowerAscii(parsed.name);
    const auto typeFilter = parsed.types.empty() ? AssetBrowserItemType::All : parsed.types.front();

    struct Match
    {
        const ObjectReferencePickerEntry* entry;
        bool prefix;
        size_t order;
    };
    std::vector<Match> matches;
    const auto& catalog = GetObjectReferencePickerEntries();
    matches.reserve(catalog.size());
    for (size_t index = 0; index < catalog.size(); ++index)
    {
        const auto& entry = catalog[index];
        const auto artifactType = GetEditorAssetDragPayloadArtifactType(entry.payload);
        if (typeFilter != AssetBrowserItemType::All)
        {
            const auto mapped = artifactType == Core::ArtifactType::Texture ? std::optional{AssetBrowserItemType::Texture} : AssetBrowserGeneratedArtifactItemType(artifactType);
            if (mapped != typeFilter)
                continue;
        }
        const auto path = GetEditorAssetDragPayloadPath(entry.payload);
        if (!parsed.pathGlob.empty() && !AssetBrowserPathMatchesGlob(path, parsed.pathGlob))
            continue;
        const auto name = nameNeedle.empty() ? std::string{} : LowerAscii(entry.displayName);
        if (!nameNeedle.empty() && name.find(nameNeedle) == std::string::npos && LowerAscii(path).find(nameNeedle) == std::string::npos)
            continue;
        matches.push_back({&entry, !nameNeedle.empty() && name.starts_with(nameNeedle), index});
    }
    const auto count = (std::min)(matches.size(), kMaxQuickSearchResults);
    std::partial_sort(matches.begin(), matches.begin() + count, matches.end(), [](const Match& left, const Match& right)
                      {
        if (left.prefix != right.prefix)
            return left.prefix;
        if (AssetBrowserNaturalLess(left.entry->displayName, right.entry->displayName))
            return true;
        if (AssetBrowserNaturalLess(right.entry->displayName, left.entry->displayName))
            return false;
        return left.order < right.order; });
    m_results.reserve(count);
    for (size_t index = 0; index < count; ++index)
        m_results.push_back(*matches[index].entry);
    if (m_selectedIndex >= m_results.size())
        m_selectedIndex = m_results.empty() ? 0u : m_results.size() - 1u;
}

void QuickSearchPanel::OpenEntry(const ObjectReferencePickerEntry& entry)
{
    const auto path = GetEditorAssetDragPayloadPath(entry.payload);
    const auto subAssetKey = GetEditorAssetDragPayloadSubAssetKey(entry.payload);
    const auto selectionPath = subAssetKey.empty() ? path : path + "#" + subAssetKey;
    const auto artifactType = static_cast<NLS::Core::ArtifactType>(entry.payload.artifactType);
    const auto kind = artifactType == NLS::Core::ArtifactType::Material
        ? InspectorTargetKind::Material
        : InspectorTargetKind::AssetImporter;
    const auto mappedType = AssetBrowserGeneratedArtifactItemType(artifactType);
    const std::string typeLabel = artifactType == NLS::Core::ArtifactType::Texture
        ? AssetBrowserItemTypeDisplayLabel(AssetBrowserItemType::Texture)
        : mappedType.has_value() ? AssetBrowserItemTypeDisplayLabel(*mappedType) : "Asset";
    EditorSelectionService::Get().Select(InspectorTargetHandle::FromAsset(
        kind, selectionPath, GetEditorAssetDragPayloadGuid(entry.payload), typeLabel));
    if (m_assetOpener)
        m_assetOpener(entry);
    SetOpened(false);
}

void QuickSearchPanel::HandleKey(UI::UIEvent& event)
{
    if (event.keyCode == 38 || event.keyCode == 40 || event.keyCode == 13)
        RefreshResults();
    switch (event.keyCode)
    {
    case 27:
        SetOpened(false);
        event.StopPropagation();
        break;
    case 38:
        if (!m_results.empty())
        {
            m_selectedIndex = m_selectedIndex == 0u ? m_results.size() - 1u : m_selectedIndex - 1u;
            m_revealSelection = true;
            MarkContentDirty();
        }
        event.StopPropagation();
        break;
    case 40:
        if (!m_results.empty())
        {
            m_selectedIndex = (m_selectedIndex + 1u) % m_results.size();
            m_revealSelection = true;
            MarkContentDirty();
        }
        event.StopPropagation();
        break;
    case 13:
        if (m_selectedIndex < m_results.size())
            OpenEntry(m_results[m_selectedIndex]);
        event.StopPropagation();
        break;
    default:
        break;
    }
}

std::unique_ptr<UI::UIElement> QuickSearchPanel::BuildContent(float width, float height)
{
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "quick-search-root");
    auto& rootRef = *root;
    PlaceAbsolute(rootRef, 0, 0, width, height);
    ApplyPanelSurface(rootRef);
    rootRef.AddEventListener(UI::UIEventType::KeyDown, [this](UI::UIEvent& event) { HandleKey(event); });

    constexpr float gap = 4.0f;
    constexpr float rowHeight = 25.0f;
    constexpr float resultRowHeight = 22.0f;

    RefreshResults();
    m_iconRevision.reset();
    m_layoutRetry = {};

    auto field = std::make_unique<UI::TextField>("quick-search-field");
    field->SetIdentity(kQuickSearchFieldIdentity);
    UI::TextFieldOptions fieldOptions;
    fieldOptions.placeholder = "Search assets...";
    fieldOptions.filter.maxLengthBytes = 255;
    fieldOptions.commitMode = UI::ETextFieldCommitMode::Continuous;
    field->Synchronize(m_query, fieldOptions);
    ApplyPanelSearchField(*field);
    field->AddEventListener(UI::UIEventType::ValueChanged, [this](UI::UIEvent& event) {
        m_query = static_cast<const UI::TextField&>(*event.target).GetEditBuffer();
        m_iconRevision.reset();
        m_scrollOffset = 0.0f;
        m_revealSelection = false;
        m_selectedIndex = 0u;
        MarkContentDirty();
    });
    PlaceAbsolute(*field, gap, gap, (std::max)(0.0f, width - 2 * gap), rowHeight);
    rootRef.AddChild(std::move(field));

    const float resultsY = gap + rowHeight + gap;
    const float resultsHeight = (std::max)(0.0f, height - resultsY - gap);
    auto list = std::make_unique<UI::ScrollView>("quick-search-results");
    UI::ScrollViewOptions listOptions;
    listOptions.region.size = {(std::max)(0.0f, width - 2 * gap), resultsHeight};
    listOptions.region.border = false;
    listOptions.syncOffsetOnReconcile = true;
    list->Synchronize(listOptions);
    PlaceAbsolute(*list, gap, resultsY, (std::max)(0.0f, width - 2 * gap), resultsHeight);

    const auto now = QuickSearchPreviews::Clock::now();
    auto* browser = AssetBrowser::GetActiveInstance();
    const auto catalog = browser ? browser->GetAssetDatabaseSnapshot() : nullptr;
    if (m_previewCatalog.owner_before(catalog) || catalog.owner_before(m_previewCatalog))
    {
        m_previews.Clear();
        m_previewCatalog = catalog;
    }
    const auto capacity = static_cast<size_t>(resultsHeight / resultRowHeight) + 10u;
    m_previews.BeginLayout((std::min)(capacity, m_results.size()));
    if (m_query.empty())
    {
        auto hint = std::make_unique<UI::Label>("quick-search-hint");
        hint->SetText("Type to search assets");
        hint->AddClass("editor-empty-state");
        PlaceAbsolute(*hint, gap, gap, (std::max)(0.0f, width - 4 * gap), resultRowHeight);
        list->AddChild(std::move(hint));
    }
    else if (m_results.empty())
    {
        auto hint = std::make_unique<UI::Label>("quick-search-empty");
        hint->SetText("No assets match \"" + m_query + "\"");
        hint->AddClass("editor-empty-state");
        PlaceAbsolute(*hint, gap, gap, (std::max)(0.0f, width - 4 * gap), resultRowHeight);
        list->AddChild(std::move(hint));
    }
    else
    {
        list->SetContentExtent({listOptions.region.size.x, resultRowHeight * static_cast<float>(m_results.size())});
        if (m_revealSelection)
        {
            const auto top = static_cast<float>(m_selectedIndex) * resultRowHeight;
            const auto bottom = top + resultRowHeight;
            m_scrollOffset = UI::UIScrollRange{
                resultRowHeight * static_cast<float>(m_results.size()), resultsHeight}
                                 .Reveal(m_scrollOffset, top, bottom);
            m_revealSelection = false;
        }
        list->SetOffset({0.0f, m_scrollOffset});
        m_scrollOffset = list->GetScrollOffset().y;
        list->SetScrollChangedCallback([this](Maths::Vector2 offset)
                                       {
            m_scrollOffset = offset.y;
            MarkContentDirty(); });
        const auto first = static_cast<size_t>(m_scrollOffset / resultRowHeight);
        const auto end = resultsHeight > 0.0f && listOptions.region.size.x > 0.0f ? (std::min)(m_results.size(), static_cast<size_t>(std::ceil((m_scrollOffset + resultsHeight) / resultRowHeight))) : first;
        if (resultsHeight <= 0.0f || listOptions.region.size.x <= 0.0f)
            m_layoutRetry = now + std::chrono::milliseconds(10);
        size_t starts = 0u;
        const auto bindPreview = [&](const size_t index) -> QuickSearchPreviews::Result
        {
            if (!catalog)
                return {};
            const auto& payload = m_results[index].payload;
            const auto key = GetEditorAssetDragPayloadGuid(payload) + "/" + GetEditorAssetDragPayloadSubAssetKey(payload) + "/" + GetEditorAssetDragPayloadPath(payload);
            auto preview = m_previews.Bind(key, now);
            if (!preview && starts < 2u && m_previews.TakeDue(key, now))
            {
                ++starts;
                auto result = browser->RequestSearchPreview(payload, index == m_selectedIndex);
                m_previews.Track(key, result);
                if (result && result->status == AssetThumbnailServiceStatus::Fresh)
                    preview = std::move(result);
            }
            return preview;
        };
        const auto selected = first <= m_selectedIndex && m_selectedIndex < end ? bindPreview(m_selectedIndex) : nullptr;
        if (browser && first < end)
            m_iconRevision = std::make_shared<uint64_t>(0u);
        for (size_t index = first; index < end; ++index)
        {
            const auto itemY = static_cast<float>(index) * resultRowHeight;
            const auto& entry = m_results[index];
            auto rowPanel = std::make_unique<UI::UIElement>(UI::UIElementType::Panel,
                "quick-result/" + std::to_string(index));
            PlaceAbsolute(*rowPanel, 0.0f, itemY, (std::max)(0.0f, width - 2 * gap), resultRowHeight);
            rowPanel->SetInteractive(true);
            ApplyPanelRow(*rowPanel, index == m_selectedIndex);
            auto& rowRef = *rowPanel;
            rowRef.AddEventListener(UI::UIEventType::PointerUp, [this, index, revision = m_catalogRevision, query = m_query](UI::UIEvent& event)
                                    {
                if (revision != GetObjectReferencePickerEntriesRevision() || query != m_query)
                    return;
                m_selectedIndex = index;
                MarkContentDirty();
                if (index < m_results.size())
                    OpenEntry(m_results[index]);
                event.StopPropagation(); });
            float nameLeft = gap;
            if (browser)
            {
                const auto name = "quick-result-image/" + std::to_string(index);
                std::unique_ptr<UI::Image> image;
                const auto preview = index == m_selectedIndex ? selected : bindPreview(index);
                if (preview)
                    image = browser->MakeSearchPreviewImage(name, *preview, m_iconRevision);
                if (!image)
                    image = browser->MakeReferenceImage(name, entry.payload, m_iconRevision);
                if (image)
                {
                    PlaceAbsolute(*image, gap, (resultRowHeight - 16.0f) * 0.5f, 16.0f, 16.0f);
                    rowRef.AddChild(std::move(image));
                    nameLeft += 16.0f + gap;
                }
            }
            auto nameLabel = std::make_unique<UI::Label>("quick-result-name/" + std::to_string(index));
            nameLabel->SetText(entry.displayName);
            PlaceAbsolute(*nameLabel, nameLeft, 2.0f, (std::max)(0.0f, width * 0.6f - nameLeft), resultRowHeight - 4.0f);
            rowRef.AddChild(std::move(nameLabel));
            auto pathLabel = std::make_unique<UI::Label>("quick-result-path/" + std::to_string(index));
            pathLabel->SetText(GetEditorAssetDragPayloadPath(entry.payload));
            pathLabel->AddClass("editor-empty-state");
            PlaceAbsolute(*pathLabel, width * 0.62f, 2.0f, (std::max)(0.0f, width * 0.36f), resultRowHeight - 4.0f);
            rowRef.AddChild(std::move(pathLabel));
            list->AddChild(std::move(rowPanel));
        }
    }
    m_previews.EndLayout();
    rootRef.AddChild(std::move(list));
    return root;
}
}
