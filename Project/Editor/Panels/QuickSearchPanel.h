#pragma once

#include "Assets/AssetBrowserPresentation.h"

#include <UI/Panels/Panel.h>

#include <chrono>
#include <cstddef>
#include <deque>
#include <cstdint>
#include <unordered_map>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace NLS::Editor
{
struct AssetThumbnailServiceResult;

/// @brief Schedules delayed preview requests for the current search viewport.
class QuickSearchPreviews
{
public:
    using Clock = std::chrono::steady_clock;
    using Result = std::shared_ptr<const AssetThumbnailServiceResult>;

    /// @brief Starts a layout pass and updates the high-water mark for retained results.
    /// @param visibleCapacity Estimated list capacity, limited to the number of matches.
    void BeginLayout(size_t visibleCapacity);

    /// @brief Binds a result for the current layout without resetting its original deadline.
    /// @param key Stable asset, sub-asset and size identity.
    /// @param now Current editor time.
    /// @return A retained preview if one exists.
    [[nodiscard]] Result Bind(const std::string& key, Clock::time_point now);

    /// @brief Cancels delayed requests for rows removed by the layout pass.
    void EndLayout();

    /// @brief Determines whether a new layout is needed for a pending preview.
    /// @param now Current editor time.
    /// @return True if a visible request is due.
    [[nodiscard]] bool HasDue(Clock::time_point now) const;

    /// @brief Claims one scheduled attempt, leaving at most 100 subsequent retries.
    /// @param key Bound row identity.
    /// @param now Current editor time.
    /// @return True once per deadline while the row is visible.
    [[nodiscard]] bool TakeDue(const std::string& key, Clock::time_point now);

    /// @brief Keeps an outstanding request alive until the row leaves the viewport.
    /// @param key Row identity.
    /// @param result Shared service response updated on the editor thread.
    void Track(const std::string& key, Result result);

    /// @brief Retains the first successful result for a live binding.
    /// @param key Bound row identity.
    /// @param preview Valid response for the row.
    void Complete(const std::string& key, Result preview);

    /// @brief Cancels active rows and retires results after a catalog or host change.
    void Clear();

    /// @brief Returns the retained image limit for this view.
    /// @return Current high-water mark.
    [[nodiscard]] size_t Capacity() const { return m_capacity; }

private:
    struct Pending
    {
        Clock::time_point start;
        Clock::time_point due;
        uint32_t attempts = 0;
        bool visible = false;
        Result delivery;
    };

    std::unordered_map<std::string, Pending> m_pending;
    std::unordered_map<std::string, Result> m_ready;
    std::deque<std::string> m_creationOrder;
    size_t m_capacity = 50u;
};

/// @brief Global asset quick-search window: type to filter project assets, Enter opens the
/// selected one in the Asset Browser.
class QuickSearchPanel : public UI::Panel
{
public:
    QuickSearchPanel(const std::string& title, bool opened);
    ~QuickSearchPanel() override;

    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;
    /// @brief Refreshes search results when the asset catalog changes.
    void PrepareContent() override;
    [[nodiscard]] bool HasCurrentKeyboardFocus() const { return IsOpened() && IsFocused(); }

    /// @brief Opens the panel and focuses the search field.
    void OpenQuickSearch();

    /// @brief Sets the callback invoked after a result is chosen (focuses
    /// the Asset Browser so the selection reveal lands there).
    /// @param opener Callback receiving the chosen picker entry.
    void SetAssetOpener(std::function<void(const ObjectReferencePickerEntry&)> opener)
    {
        m_assetOpener = std::move(opener);
    }

private:
    /// @brief Releases row subscriptions when the panel is hidden.
    /// @param opened Whether the search window is visible.
    void OnOpenChanged(bool opened) override;
    void HandleKey(UI::UIEvent& event);
    void OpenEntry(const ObjectReferencePickerEntry& entry);
    void RefreshResults();

    std::string m_query;
    std::string m_lastQuery;
    uint64_t m_catalogRevision = 0;
    float m_scrollOffset = 0.0f;
    bool m_revealSelection = false;
    std::shared_ptr<uint64_t> m_iconRevision;
    QuickSearchPreviews m_previews;
    std::weak_ptr<const AssetDatabasePublishedState> m_previewCatalog;
    QuickSearchPreviews::Clock::time_point m_layoutRetry{};
    std::vector<ObjectReferencePickerEntry> m_results;
    size_t m_selectedIndex = 0u;
    std::function<void(const ObjectReferencePickerEntry&)> m_assetOpener;
};
}
