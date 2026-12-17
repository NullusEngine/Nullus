#pragma once

#include "Panels/HierarchySearch.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace NLS::Editor
{
struct HierarchyTreeItem
{
    uint64_t identity = 0u;
    uint32_t depth = 0u;
    std::string name;
    bool hasChildren = false;
    std::vector<std::string> searchTypes;
    uint64_t sceneIdentity = 0u;
    bool isSceneHeader = false;
    bool sceneExpanded = true;
};

// Hierarchy sorting kinds (TransformSorting / AlphabeticalSorting).
enum class HierarchySortMode : std::uint8_t
{
    ChildOrder,
    Alphabetical
};

struct HierarchyColumnState
{
    std::string id;
    bool visible = false;
    float width = 0.0f;
};

struct HierarchyVisibleRow
{
    std::size_t itemIndex = 0u;
    uint32_t depth = 0u;
    bool hasChildren = false;
    bool expanded = false;
};

// View state stays independent of scene objects and native window state.
struct HierarchyTreeState
{
    std::vector<uint64_t> selectedIds;
    uint64_t lastClickedId = 0u;
    std::unordered_set<uint64_t> expandedIds;
    std::string searchString;
    HierarchySearchMode searchMode = HierarchySearchMode::All;
    float scrollOffset = 0.0f;
    // Display-only order; never writes scene order.
    HierarchySortMode sortMode = HierarchySortMode::ChildOrder;
    // Column layout state. Empty means the descriptor defaults apply; entries override
    // visibility/width by id.
    std::vector<HierarchyColumnState> columns;
    // Explicit column order (ids, including "Name"). Empty means descriptor order. Persisted
    // in the view state and reorderable by drag.
    std::vector<std::string> columnOrder;
    bool stretchNameColumn = true;

    void SetSearch(std::string value)
    {
        searchString = std::move(value);
    }

    void SetSearchMode(const HierarchySearchMode mode)
    {
        searchMode = mode;
    }

    void SetExpanded(const uint64_t identity, const bool expanded)
    {
        if (expanded)
            expandedIds.insert(identity);
        else
            expandedIds.erase(identity);
    }

    [[nodiscard]] bool IsExpanded(const uint64_t identity) const
    {
        return expandedIds.find(identity) != expandedIds.end();
    }

    void ClearSelection()
    {
        selectedIds.clear();
        lastClickedId = 0u;
    }

    void SelectAll(const std::vector<uint64_t>& visibleRows)
    {
        selectedIds = visibleRows;
        lastClickedId = visibleRows.empty() ? 0u : visibleRows.front();
    }

    [[nodiscard]] std::vector<uint64_t> SelectRange(
        const std::vector<uint64_t>& visibleRows, const uint64_t anchor, const uint64_t clicked) const
    {
        const auto first = std::find(visibleRows.begin(), visibleRows.end(), anchor);
        const auto last = std::find(visibleRows.begin(), visibleRows.end(), clicked);
        if (first == visibleRows.end() || last == visibleRows.end())
            return {clicked};
        const auto begin = std::min(first, last);
        const auto end = std::max(first, last);
        return std::vector<uint64_t>(begin, end + 1);
    }

    [[nodiscard]] std::vector<HierarchyVisibleRow> ProjectRows(
        std::span<const HierarchyTreeItem> items) const
    {
        std::vector<HierarchyVisibleRow> rows;
        if (searchString.empty())
        {
            for (std::size_t index = 0; index < items.size();)
            {
                const auto& item = items[index];
                const bool expanded = item.hasChildren &&
                    (item.isSceneHeader ? item.sceneExpanded : IsExpanded(item.identity));
                rows.push_back({index++, item.depth, item.hasChildren, expanded});
                if (!expanded)
                    while (index < items.size() && items[index].depth > item.depth)
                        ++index;
            }
            return rows;
        }

        const auto terms = ParseHierarchySearchTerms(searchString, searchMode);
        const auto matches = [&](const HierarchyTreeItem& item) {
            if (item.isSceneHeader)
                return false;
            const bool matchesName = std::all_of(terms.names.begin(), terms.names.end(), [&](const auto& term) {
                return ContainsHierarchySearchText(item.name, term);
            });
            const bool matchesType = terms.types.empty() || std::any_of(terms.types.begin(), terms.types.end(), [&](const auto& term) {
                return std::any_of(item.searchTypes.begin(), item.searchTypes.end(), [&](const auto& type) {
                    return ContainsHierarchySearchText(type, term);
                });
            });
            const bool excluded =
                std::any_of(terms.excludeNames.begin(), terms.excludeNames.end(), [&](const auto& term) {
                    return ContainsHierarchySearchText(item.name, term);
                }) ||
                std::any_of(terms.excludeTypes.begin(), terms.excludeTypes.end(), [&](const auto& term) {
                    return std::any_of(item.searchTypes.begin(), item.searchTypes.end(), [&](const auto& type) {
                        return ContainsHierarchySearchText(type, term);
                    });
                });
            return matchesName && matchesType && !excluded;
        };
        const bool hasSceneHeaders = std::any_of(items.begin(), items.end(), [](const auto& item) {
            return item.isSceneHeader;
        });
        if (!hasSceneHeaders)
        {
            for (std::size_t index = 0; index < items.size(); ++index)
                if (matches(items[index]))
                    rows.push_back({index, 0u, false, false});
            std::stable_sort(rows.begin(), rows.end(), [&](const auto& left, const auto& right) {
                return CompareHierarchyNamesNaturally(items[left.itemIndex].name, items[right.itemIndex].name) < 0;
            });
            return rows;
        }

        for (std::size_t headerIndex = 0; headerIndex < items.size(); ++headerIndex)
        {
            if (!items[headerIndex].isSceneHeader)
                continue;
            std::vector<HierarchyVisibleRow> sectionRows;
            for (std::size_t index = headerIndex + 1u;
                 index < items.size() && !items[index].isSceneHeader; ++index)
            {
                if (matches(items[index]))
                    sectionRows.push_back({index, 0u, false, false});
            }
            std::stable_sort(sectionRows.begin(), sectionRows.end(), [&](const auto& left, const auto& right) {
                return CompareHierarchyNamesNaturally(items[left.itemIndex].name, items[right.itemIndex].name) < 0;
            });
            if (!sectionRows.empty())
            {
                rows.push_back({headerIndex, 0u, false, false});
                rows.insert(rows.end(), sectionRows.begin(), sectionRows.end());
            }
        }
        return rows;
    }

    [[nodiscard]] uint64_t OffsetIdentity(const std::vector<uint64_t>& visibleRows, const int offset) const
    {
        if (visibleRows.empty() || offset == 0)
            return 0u;
        const auto current = std::find(visibleRows.begin(), visibleRows.end(), lastClickedId);
        const auto index = current == visibleRows.end() ? -1 : static_cast<int64_t>(current - visibleRows.begin());
        const auto next = std::clamp(index + offset, int64_t{0}, static_cast<int64_t>(visibleRows.size() - 1u));
        return visibleRows[static_cast<std::size_t>(next)];
    }

    bool MoveSelection(const std::vector<uint64_t>& visibleRows, const int offset)
    {
        const auto next = OffsetIdentity(visibleRows, offset);
        if (next == 0u)
            return false;
        lastClickedId = next;
        selectedIds = {next};
        return true;
    }
};
}
