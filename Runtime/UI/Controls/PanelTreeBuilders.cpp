#include "UI/Controls/PanelTreeBuilders.h"

#include "UI/Controls/Button.h"
#include "UI/Controls/Dropdown.h"
#include "UI/Controls/DisclosureArrow.h"
#include "UI/Controls/Image.h"
#include "UI/Controls/TextField.h"
#include "UI/Documents/UIElementFactory.h"
#include "UI/Core/IdentityScope.h"
#include "UI/Layout/UIScrollRegion.h"
#include "UI/Core/UIElement.h"

#include <algorithm>


namespace NLS::UI
{
    namespace
    {
        using NLS::Maths::Color;
        using NLS::UI::UIElement;
        using NLS::UI::UIElementType;
        using NLS::UI::UILayoutParams;
        using NLS::UI::UILayoutMode;
        using NLS::UI::UIStyle;
        using NLS::UI::UIStackDirection;
        using NLS::Maths::Vector2;

        // Every element in the demo gets an explicit background so that a frame which mis-samples
        // its texel, or clips the wrong way, is visibly wrong. A transparent demo would pass a
        // screenshot check while proving nothing.
        std::unique_ptr<UIElement> MakeElement(
            const UIElementType type,
            const std::string& name,
            const NLS::Maths::Vector2 size,
            const NLS::Maths::Vector2 offset,
            const NLS::Maths::Color background)
        {
            // Through the factory. Building by tag produced an element that CARRIED the type and had none of its
            // behaviour: a TextField made that way has no buffer, so the tree's search field displayed a query it
            // could not be typed into and reported an empty editable text -- the same defect that was fixed in
            // SharedDemoTree when the factory landed, still present here because this builder had its own helper.
            auto element = CreateElement(type, name);
            UILayoutParams layout;
            // Absolute placement: the demo is a fixed arrangement, and an absolute child keeps the
            // two nodes at the positions this file chose instead of letting the stack pass decide
            // them. The surface root stays absolute as well so its own rect is the whole surface.
            layout.mode = UILayoutMode::Absolute;
            layout.size = size;
            layout.offsetMin = offset;
            layout.anchorMin = {0.0f, 0.0f};
            layout.anchorMax = {0.0f, 0.0f};
            element->SetLayout(layout);
            // Keep the interactive flag the constructor derived from the element type: SetStyle
            // replaces the whole style, so assigning a fresh one would clear it and the element
            // would no longer be hit-testable.
            UIStyle style = element->GetStyle();
            style.backgroundColor = background;
            element->SetStyle(style);
            return element;
        }

    }

    std::unique_ptr<UIElement> BuildTablePanelTree(const PanelTreeSizes& sizes,
        const std::vector<std::string>& headers, const std::vector<PanelTreeTableRow>& rows,
        const float rowHeight)
    {
        if (sizes.surfaceWidth <= 0.0f || sizes.surfaceHeight <= 0.0f || headers.empty())
            return nullptr;

        auto root = MakeElement(UIElementType::Panel, "tablePanel",
            {sizes.surfaceWidth, sizes.surfaceHeight}, {0.0f, 0.0f},
            {0.16f, 0.16f, 0.20f, 1.0f});
        if (root == nullptr)
            return nullptr;
        {
            // A table taller than its panel scrolls rather than compresses. Grid divides the height it is
            // given by the row count, so handing it the panel's height squeezes every row until the glyphs
            // overlap -- the text is there, the rows are just shorter than the font.
            UILayoutParams layout = root->GetLayout();
            layout.mode = UILayoutMode::Scroll;
            layout.clipChildren = true;
            root->SetLayout(layout);
        }

        // Grid layout places one cell per child, wrapping at the column count, so the tree is a flat
        // sequence of Text elements in row-major order. Trying to nest a container per row instead would
        // fight the grid's own row calculation.
        const auto columns = static_cast<uint32_t>(headers.size());
        const float cellWidth = std::max(1.0f, sizes.surfaceWidth / static_cast<float>(columns));
        const float headerHeight = std::max(1.0f, rowHeight);
        // How many rows the panel can show. Overflowing quads are painted even inside a scroll container,
        // because the clip is attached per element and an overflowing child's own rect stays inside the
        // container, so the scissor never cuts it. Building only the fitting rows is what keeps the table
        // readable; the caller compares rows.size() against the tree to see the rest are not shown.
        const float availableHeight = sizes.surfaceHeight - headerHeight;
        const size_t fittingRows = static_cast<size_t>(
            std::max(0.0f, availableHeight) / std::max(1.0f, rowHeight));
        const size_t visibleRows = std::min(rows.size(), fittingRows);
        // Natural height for the rows actually built, so every row keeps its height instead of being
        // squeezed by the grid's divide-by-row-count.
        const float gridHeight = headerHeight + rowHeight * static_cast<float>(visibleRows);

        auto grid = MakeElement(UIElementType::Panel, "tableGrid",
            {sizes.surfaceWidth, gridHeight}, {0.0f, 0.0f},
            {0.16f, 0.16f, 0.20f, 1.0f});
        if (grid == nullptr)
            return nullptr;
        {
            UILayoutParams layout = grid->GetLayout();
            layout.mode = UILayoutMode::Grid;
            layout.gridColumns = columns;
            layout.spacing = 1.0f;
            grid->SetLayout(layout);
        }

        // Header cells: a brighter colour so the first row reads as labels rather than as data.
        for (const auto& header : headers)
        {
            auto cell = MakeElement(UIElementType::Text, "header_" + header,
                {cellWidth, headerHeight}, {0.0f, 0.0f}, {0.28f, 0.34f, 0.48f, 1.0f});
            if (cell == nullptr)
                return nullptr;
            cell->SetText(header);
            grid->AddChild(std::move(cell));
        }

        for (size_t rowIndex = 0u; rowIndex < visibleRows; ++rowIndex)
        {
            const auto& row = rows[rowIndex];
            for (size_t column = 0u; column < headers.size(); ++column)
            {
                // A short row leaves the remaining cells present but empty, so the grid keeps its column
                // alignment instead of shifting the next row left.
                const std::string cellText = column < row.size() ? row[column] : std::string {};
                auto cell = MakeElement(UIElementType::Text, "cell", {cellWidth, rowHeight},
                    {0.0f, 0.0f}, {0.20f, 0.22f, 0.26f, 1.0f});
                if (cell == nullptr)
                    return nullptr;
                cell->SetText(cellText);
                grid->AddChild(std::move(cell));
            }
        }

        root->AddChild(std::move(grid));
        return root;
    }

    std::unique_ptr<UIElement> BuildStatusPanelTree(const PanelTreeSizes& sizes,
        const std::string& statusLine, const std::string& detailLine)
    {
        if (sizes.surfaceWidth <= 0.0f || sizes.surfaceHeight <= 0.0f)
            return nullptr;

        auto root = MakeElement(UIElementType::Panel, "statusPanel",
            {sizes.surfaceWidth, sizes.surfaceHeight}, {0.0f, 0.0f},
            {0.16f, 0.16f, 0.20f, 1.0f});
        if (root == nullptr)
            return nullptr;

        // The status line is the panel's headline; the detail line sits under it in a quieter colour.
        // Both are plain Text elements, so the migration exercises the same glyph path as any label.
        auto status = MakeElement(UIElementType::Text, "statusLine",
            {sizes.surfaceWidth - sizes.inset * 2.0f, sizes.labelHeight},
            {sizes.inset, sizes.inset}, {0.20f, 0.55f, 0.85f, 1.0f});
        if (status == nullptr)
            return nullptr;
        status->SetText(statusLine);

        auto detail = MakeElement(UIElementType::Text, "detailLine",
            // Half width would clip a long error; the panel is the thing that narrows, not the tree.
            {std::max(sizes.surfaceWidth - sizes.inset * 2.0f, sizes.buttonWidth * 4.0f),
                sizes.labelHeight},
            {sizes.inset, sizes.inset + sizes.labelHeight + sizes.gap},
            {0.22f, 0.22f, 0.26f, 1.0f});
        if (detail == nullptr)
            return nullptr;
        detail->SetText(detailLine);

        root->AddChild(std::move(status));
        root->AddChild(std::move(detail));
        return root;
    }

    std::unique_ptr<UIElement> BuildTaskListPanelTree(const PanelTreeSizes& sizes,
        const std::vector<TaskRow>& tasks,
        UIElement** outClearButton)
    {
        if (sizes.surfaceWidth <= 0.0f || sizes.surfaceHeight <= 0.0f)
            return nullptr;

        auto root = MakeElement(UIElementType::Panel, "taskListPanel",
            {sizes.surfaceWidth, sizes.surfaceHeight}, {0.0f, 0.0f},
            {0.16f, 0.16f, 0.20f, 1.0f});
        if (root == nullptr)
            return nullptr;

        // The rows scroll; the root does not.
        //
        // A scroll container stacks its children in order and Arranges each at the cursor it maintains, so the
        // rect a child was given is ignored -- a button placed at the bottom of a Scroll root lands wherever the
        // previous rows ended. Growing the list past the surface is a property of the rows, so the scroll
        // belongs to the container that holds only them, and the root is left free to place the button at the
        // bottom where it belongs.
        auto rowsHost = MakeElement(UIElementType::Panel, "taskRows",
            {sizes.surfaceWidth, sizes.surfaceHeight}, {0.0f, 0.0f},
            {0.0f, 0.0f, 0.0f, 0.0f});
        if (rowsHost == nullptr)
            return nullptr;
        {
            UILayoutParams layout = rowsHost->GetLayout();
            layout.mode = UILayoutMode::Scroll;
            layout.clipChildren = true;
            rowsHost->SetLayout(layout);
        }
        root->AddChild(std::move(rowsHost));
        // The rows host outlives the move; the pointer is stable for the rest of this builder.
        auto* rows = root->GetChildren().back().get();

        const float contentWidth = sizes.surfaceWidth - sizes.inset * 2.0f;
        // Each line box has to clear the shaper's line height, which is the font size times 1.35: at 16px
        // that is 21.6, so a 20px title box puts its descender on the state line below and the row reads as
        // overlapping text even though every run is positioned correctly.
        const float titleHeight = 24.0f;
        const float stateHeight = 24.0f;
        const float barHeight = 8.0f;
        const float rowGap = 12.0f;

        // The clear button is pinned to the bottom of the surface, so the rows have to stop above it. The
        // scroll container stacks its children in order and ignores the positions they were given, which
        // means the button cannot simply be placed at a fixed rect inside it -- the rows would run over it.
        // Building only the rows that fit above the button is what keeps them apart, and it is the same rule
        // the table uses for its own rows.
        const bool hasClearButton = outClearButton != nullptr && !tasks.empty();
        const float buttonTop = sizes.surfaceHeight - sizes.inset - sizes.buttonHeight;
        const float rowsBottom = hasClearButton ? buttonTop - rowGap : sizes.surfaceHeight;

        float cursorY = sizes.inset;
        for (const auto& task : tasks)
        {
            // Text elements carry no background here: a Text's background paints a solid quad the size of
            // the run, which is what turned each line into a coloured band sitting on its own glyphs. The
            // state colour belongs on the element's `color`, which is what the shaper tints the glyphs with.
            auto title = MakeElement(UIElementType::Text, "taskTitle",
                {contentWidth, titleHeight}, {sizes.inset, cursorY},
                {0.0f, 0.0f, 0.0f, 0.0f});
            if (title == nullptr)
                return nullptr;
            {
                UIStyle style = title->GetStyle();
                style.color = {0.86f, 0.88f, 0.92f, 1.0f};
                title->SetStyle(style);
            }
            title->SetText(task.title);
            rows->AddChild(std::move(title));
            cursorY += titleHeight;

            auto state = MakeElement(UIElementType::Text, "taskState",
                {contentWidth, stateHeight}, {sizes.inset, cursorY},
                {0.0f, 0.0f, 0.0f, 0.0f});
            if (state == nullptr)
                return nullptr;
            {
                // A failed task is red so the list reads at a glance; everything else stays quiet.
                UIStyle style = state->GetStyle();
                style.color = task.failed ? NLS::Maths::Color {0.90f, 0.35f, 0.35f, 1.0f}
                                          : NLS::Maths::Color {0.60f, 0.64f, 0.70f, 1.0f};
                state->SetStyle(style);
            }
            state->SetText(task.state);
            rows->AddChild(std::move(state));
            cursorY += stateHeight;

            if (task.progress >= 0.0f)
            {
                const float clamped = std::min(1.0f, std::max(0.0f, task.progress));
                // The track is the full row; the fill is the fraction. Two panels rather than a
                // ProgressBar element because the element type exists but nothing draws it, and inventing
                // a second drawing path for one bar would be worse than composing it from quads.
                auto track = MakeElement(UIElementType::Panel, "taskBarTrack",
                    {contentWidth, barHeight}, {sizes.inset, cursorY},
                    {0.24f, 0.26f, 0.30f, 1.0f});
                if (track == nullptr)
                    return nullptr;
                rows->AddChild(std::move(track));

                if (clamped > 0.0f)
                {
                    auto fill = MakeElement(UIElementType::Panel, "taskBarFill",
                        {contentWidth * clamped, barHeight}, {sizes.inset, cursorY},
                        {0.35f, 0.62f, 0.95f, 1.0f});
                    if (fill == nullptr)
                        return nullptr;
                    rows->AddChild(std::move(fill));
                }
                cursorY += barHeight;
            }

            cursorY += rowGap;

            // Nothing below can be seen, so building it would only add geometry the renderer has to skip.
            if (cursorY > rowsBottom)
                break;
        }

        // The clear action is only offered when there is something it could clear: a button that can never
        // do anything reads as broken rather than as inapplicable.
        if (hasClearButton)
        {
            auto clear = MakeElement(UIElementType::Button, "taskClearCompleted",
                {sizes.buttonWidth, sizes.buttonHeight},
                {sizes.inset, buttonTop}, {0.26f, 0.30f, 0.38f, 1.0f});
            if (clear == nullptr)
                return nullptr;
            clear->SetText("Clear completed");
            *outClearButton = clear.get();
            root->AddChild(std::move(clear));
        }

        return root;
    }

    std::unique_ptr<UIElement> BuildTreePanelTree(const PanelTreeSizes& sizes,
        const std::vector<TreeRowSpec>& rows,
        const std::string* searchText,
        UIElement** outSearchField)
    {
        if (sizes.surfaceWidth <= 0.0f || sizes.surfaceHeight <= 0.0f)
            return nullptr;
        // A filter with no rows is still a usable state: the user typed something that matched nothing and needs to
        // be able to delete it, which a missing surface would take away.
        if (rows.empty() && searchText == nullptr)
            return nullptr;

        auto surface = MakeElement(UIElementType::Panel, "treeSurface",
            {sizes.surfaceWidth, sizes.surfaceHeight}, {0.0f, 0.0f},
            {0.16f, 0.16f, 0.20f, 1.0f});
        if (surface == nullptr)
            return nullptr;

        // The row host is what this builder returns, as it always has: its direct children are the top-level rows.
        //
        // A search field cannot live inside it -- the host scrolls, and a filter box that scrolls away with the list
        // it filters is not a filter box. So with a filter the host and the field share an outer panel, the field
        // sits above the host, and the caller receives that outer panel. Without a filter the element count and the
        // meaning of the returned pointer are unchanged.
        std::unique_ptr<UIElement> searchField;
        float rowsTop = 0.0f;
        if (searchText != nullptr)
        {
            const float fieldHeight = std::max(22.0f, sizes.labelHeight);
            auto field = MakeElement(UIElementType::TextField, "treeSearch",
                {std::max(1.0f, sizes.surfaceWidth - sizes.inset * 2.0f), fieldHeight},
                {sizes.inset, sizes.inset}, {0.22f, 0.24f, 0.30f, 1.0f});
            if (field == nullptr)
                return nullptr;
            // A fixed identity, so a host can find the field again after the tree is rebuilt without holding a
            // pointer across frames. Every other row's identity comes from its data; this control has no data
            // behind it, so the builder names it.
            field->SetIdentity(kTreeSearchFieldIdentity);
            // Through the control's own entry point, not SetText. A TextField keeps its value in its options and its
            // buffer; SetText writes the element's drawn text, so a field told that way displays the query but has an
            // empty buffer -- typing then continues from nothing, and a reader asking what the field holds gets an
            // empty string while the box shows "al". Synchronize is the path that fills both.
            if (auto* textField = dynamic_cast<TextField*>(field.get()))
                textField->Synchronize(*searchText, TextFieldOptions{});
            else
                field->SetText(*searchText);
            if (outSearchField != nullptr)
                *outSearchField = field.get();
            rowsTop = sizes.inset + fieldHeight + sizes.gap;
            searchField = std::move(field);
        }

        const float rowsHeight = sizes.surfaceHeight - rowsTop;
        if (rowsHeight <= 0.0f)
            return nullptr;

        // `root` is the element rows are added to. Without a filter that is the surface itself, kept in scroll mode
        // as it always was, so the returned pointer's direct children are the top-level rows. With a filter the
        // surface also holds the search field, and rows go into a nested scroll host so the field stays put while the
        // rows scroll.
        UIElement* root = nullptr;
        if (searchField == nullptr)
        {
            UILayoutParams layout = surface->GetLayout();
            layout.mode = UILayoutMode::Scroll;
            layout.clipChildren = true;
            surface->SetLayout(layout);
            root = surface.get();
        }
        else
        {
            auto rowsHost = MakeElement(UIElementType::Panel, "treeRows",
                {sizes.surfaceWidth, sizes.surfaceHeight - rowsTop}, {0.0f, rowsTop},
                {0.0f, 0.0f, 0.0f, 0.0f});
            if (rowsHost == nullptr)
                return nullptr;
            {
                UILayoutParams layout = rowsHost->GetLayout();
                layout.mode = UILayoutMode::Scroll;
                layout.clipChildren = true;
                rowsHost->SetLayout(layout);
            }
            surface->AddChild(std::move(searchField));
            surface->AddChild(std::move(rowsHost));
            root = surface->GetChildren().back().get();
        }
        const float rowHeight = std::max(22.0f, sizes.labelHeight);
        const float indentPerLevel = 16.0f;

        // The rows are emitted depth-first, so the parent of a row is the last row seen at a shallower depth.
        // Keeping that stack is what turns a flat spec list into a nested tree without the caller having to
        // build the nesting itself.
        // Each open ancestor, with the absolute y its content starts at. A child's offset is relative to its
        // parent's content box, so the parent's own top has to be remembered to convert the surface-space
        // cursor into the child's local offset.
        struct OpenParent
        {
            UIElement* element = nullptr;
            float contentTop = 0.0f;
            // Whether this ancestor is expanded. A collapsed ancestor's descendants must not be built: a
            // collapsed row that still lays out its children hides them visually at best and overlaps the
            // rows below at worst, and the whole point of collapsing is to reclaim that space.
            bool expanded = false;
            uint32_t depth = 0u;
        };
        std::vector<OpenParent> openParents;
        float cursorY = sizes.inset;

        // The rows above the scroll offset are skipped and the offset row is clamped to the top, which is what
        // makes the surviving rows sit where the viewport expects them. Without this a scrolled list would
        // still start at inset and simply lose its first rows.
        const float scrollTop = std::max(0.0f, sizes.scrollY);
        const float visibleBottom = scrollTop + sizes.surfaceHeight;

        for (const auto& rowSpec : rows)
        {
            // Pop until the stack holds exactly the row's ancestors. A row at depth 2 belongs under the most
            // recent depth-1 row, which is the last entry that is one level shallower.
            while (openParents.size() > rowSpec.depth)
                openParents.pop_back();

            // A descendant of a collapsed row is not built. Skipping it here -- rather than building it and
            // relying on the collapse to hide it -- is what makes collapsing reclaim the space: the row and
            // everything under it take no height, so the rows below move up to meet it.
            if (!openParents.empty() && !openParents.back().expanded)
                continue;

            // A row entirely above the scroll offset is not built either, for the same reason a row below the
            // viewport is not: it would cost geometry the renderer has to clip away, and a scrolled list of a
            // thousand rows would pay for every row above its first screen.
            //
            // The cursor still advances for it, because that is how the surviving rows know where they sit.
            if (cursorY + rowHeight <= scrollTop)
            {
                cursorY += rowHeight;
                continue;
            }

            const float indent = indentPerLevel * static_cast<float>(rowSpec.depth);
            // The x is the row's depth indent plus the surface inset, measured from the tree's own origin.
            //
            // It used to depend on whether the row was top-level: `inset + indent` at depth 0 and a flat
            // `indentPerLevel` for anything nested. That made a grandchild land at the same x as its parent, because
            // the parent's own indent was never added in -- so the tree looked flat below the first level, which a
            // check reading scene/player/mesh positions reported as "the indent does not follow the depth".
            //
            // Depth alone decides it now, which is what the property actually is. The y stays a difference against
            // the parent's content top because rows are laid out downward from the cursor, and that difference is
            // what keeps a nested row under its own parent rather than at the surface top.
            const float ownOffsetX = indentPerLevel * static_cast<float>(rowSpec.depth) + sizes.inset;
            // The row that straddles the scroll boundary is clamped to the top rather than placed above it.
            //
            // Only rows entirely above the offset are skipped; the one crossing it is partly visible and has to be
            // kept. Subtracting the offset unclamped put it at a negative y, where the clip cuts all but its last
            // few pixels -- correct-looking, but the row is then reported at a position outside the surface, and a
            // caller checking "every built row is on screen" fails on the one row that is half on screen.
            const float placedY = std::max(0.0f, cursorY - scrollTop);
            const float ownOffsetY = openParents.empty()
                ? placedY
                : placedY - (openParents.back().contentTop - scrollTop);
            auto row = MakeElement(
                // An editing row is a text field, not a tree row: the type decides the caret, the selection and the
                // key handling, and drawing a label with a caret drawn over it would be a second text editor.
                rowSpec.editing ? UIElementType::TextField : UIElementType::TreeNode,
                "treeRow_" + rowSpec.label,
                {std::max(1.0f, sizes.surfaceWidth - sizes.inset * 2.0f - indent), rowHeight},
                {ownOffsetX, ownOffsetY}, {0.0f, 0.0f, 0.0f, 0.0f});
            if (row == nullptr)
                return nullptr;

            if (rowSpec.editing)
            {
                // The draft is the field's text, and the field is focused so typing goes into it without a second
                // click. Selecting the whole name is what makes typing replace it, which is what renaming expects.
                auto& field = static_cast<TextField&>(*row);
                field.SetText(rowSpec.editText);
                field.SetFocused(true);
                (void)field.BeginEdit(true);
                row->SetIdentity(rowSpec.identity);
                {
                    UIStyle style = row->GetStyle();
                    style.color = {0.86f, 0.90f, 1.0f, 1.0f};
                    row->SetStyle(style);
                }
                if (openParents.empty())
                    root->AddChild(std::move(row));
                else
                    openParents.back().element->AddChild(std::move(row));
                cursorY += rowHeight;
                if (cursorY > visibleBottom)
                    break;
                continue;
            }

            // A row that can expand says so with a prefix, the way every hierarchy does. A disclosure triangle
            // would be better, but the snapshot's geometry is axis-aligned quads only -- there is no triangle
            // primitive -- and adding one for a glyph-shaped decoration would change the render format for
            // every consumer. The characters the atlas already rasterizes say the same thing without that cost.
            //
            // A leaf gets no prefix: one would promise an expansion that cannot happen.
            const std::string disclosure = rowSpec.hasChildren
                ? (rowSpec.expanded ? "v " : "> ")
                : std::string {};
            row->SetText(disclosure + rowSpec.label);
            row->SetSelected(rowSpec.selected);
            row->SetExpanded(rowSpec.expanded);
            // The identity travels with the element so a host can name this row again next frame without going
            // through its text, which carries the disclosure prefix and is not unique.
            row->SetIdentity(rowSpec.identity);
            {
                UIStyle style = row->GetStyle();
                // The label colour is what the shaper tints the glyphs with; a selected row sits on a
                // highlight, so it takes a brighter colour rather than a background fill of its own.
                style.color = rowSpec.selected
                    ? NLS::Maths::Color {0.86f, 0.90f, 1.0f, 1.0f}
                    : NLS::Maths::Color {0.78f, 0.80f, 0.84f, 1.0f};
                row->SetStyle(style);
            }

            // A row with children is a container, but its layout stays Absolute: the builder already computed
            // every row's indent and position, and a Stack container would re-place its children at its own
            // cursor, discarding those positions -- the same rule that made a button inside a scroll root land
            // wherever the rows ended.
            if (rowSpec.hasChildren)
            {
                UILayoutParams layout = row->GetLayout();
                layout.mode = UILayoutMode::Absolute;
                row->SetLayout(layout);
            }

            if (openParents.empty())
                root->AddChild(std::move(row));
            else
                openParents.back().element->AddChild(std::move(row));

            // The parent is fetched back from the container it was just added to, because AddChild took
            // ownership and the raw pointer has to name the stored element, not the moved-from one.
            auto& container = openParents.empty()
                ? root->GetChildren()
                : openParents.back().element->GetChildren();
            if (rowSpec.hasChildren)
                openParents.push_back(
                    {container.back().get(), cursorY, rowSpec.expanded, rowSpec.depth});

            cursorY += rowHeight;

            // Nothing below the viewport can be seen, so building it would only add geometry the renderer has to
            // skip. The bound is the scrolled band rather than the surface, because a scrolled list's visible
            // bottom is further down than the surface's.
            if (cursorY > visibleBottom)
                break;
        }

        // With a filter the outer panel is returned, since it holds both the field and the rows; without one the
        // surface holds only the row host, so the surface is returned and its single child is that host -- which is
        // the shape callers have always received.
        return std::move(surface);
    }

    std::unique_ptr<UIElement> BuildMenuBarTree(const PanelTreeSizes& sizes,
        const std::vector<MenuEntrySpec>& entries)
    {
        if (sizes.surfaceWidth <= 0.0f || sizes.surfaceHeight <= 0.0f || entries.empty())
            return nullptr;

        auto root = MakeElement(UIElementType::Panel, "menuBarSurface",
            {sizes.surfaceWidth, sizes.surfaceHeight}, {0.0f, 0.0f},
            {0.20f, 0.21f, 0.24f, 1.0f});
        if (root == nullptr)
            return nullptr;

        const float barHeight = std::max(24.0f, sizes.labelHeight);
        const float listRowHeight = std::max(22.0f, sizes.labelHeight);

        // Top-level entries are the menu titles; entries below them belong to the title's list. Everything in
        // one title's list is handed to a single Dropdown, which already owns the open state, the painted
        // rows and the hit test -- a second list implementation would be a second source of truth about
        // which row the pointer is over.
        float cursorX = sizes.inset;
        size_t index = 0u;
        while (index < entries.size())
        {
            const auto& title = entries[index];
            if (title.depth != 0u)
            {
                // A child without a title to hang under has nothing to open, so it is skipped rather than
                // silently attached to the previous title.
                ++index;
                continue;
            }

            // Collect this title's own entries, which are the following entries at depth one.
            std::vector<std::string> listLabels;
            std::vector<int32_t> checkedIndexes;
            size_t childIndex = index + 1u;
            while (childIndex < entries.size() && entries[childIndex].depth > 0u)
            {
                const auto& child = entries[childIndex];
                listLabels.push_back(child.shortcut.empty()
                    ? child.label
                    : child.label + "\t" + child.shortcut);
                if (child.checkable && child.checked)
                    checkedIndexes.push_back(static_cast<int32_t>(listLabels.size() - 1));
                ++childIndex;
            }

            const float titleWidth = std::max(64.0f,
                static_cast<float>(title.label.size()) * 8.0f + sizes.inset * 2.0f);
            auto menuTitle = MakeElement(UIElementType::Dropdown, "menuTitle_" + title.label,
                {titleWidth, barHeight}, {cursorX, sizes.inset},
                {0.0f, 0.0f, 0.0f, 0.0f});
            auto* dropdown = dynamic_cast<Dropdown*>(menuTitle.get());
            if (dropdown == nullptr)
                return nullptr;

            menuTitle->SetText(title.label);
            if (!listLabels.empty())
                dropdown->SetDropdownItems(std::move(listLabels));
            {
                UIStyle style = menuTitle->GetStyle();
                style.color = {0.82f, 0.84f, 0.88f, 1.0f};
                menuTitle->SetStyle(style);
            }

            root->AddChild(std::move(menuTitle));
            cursorX += titleWidth + sizes.gap;
            index = childIndex;
        }

        return root;
    }

    std::unique_ptr<UIElement> BuildContextMenuTree(const PanelTreeSizes& sizes,
        const float anchorX, const float anchorY,
        const std::vector<ContextMenuEntrySpec>& entries,
        const std::vector<size_t>& expandedSubmenus,
        std::vector<size_t>* outDrawnEntries)
    {
        if (sizes.surfaceWidth <= 0.0f || sizes.surfaceHeight <= 0.0f || entries.empty())
            return nullptr;

        // Which entries are drawn at all, at any depth.
        //
        // An entry at depth N is drawn only when every entry on the chain of owners above it is expanded: "Create"
        // must be open for a group to appear, and the group must be open for its objects to appear. Deciding visibility
        // per entry rather than filtering the list keeps every index in this builder tied to the caller's list, so an
        // index means the same thing on both sides.
        std::vector<bool> visible(entries.size(), false);
        {
            // One owner per depth level, exactly as the tree builder keeps one open parent per level.
            std::vector<size_t> ownersAtDepth;
            std::vector<bool> ownerExpanded;
            for (size_t index = 0u; index < entries.size(); ++index)
            {
                const auto& entry = entries[index];
                const size_t depth = entry.depth;

                // Drop owners at this level and deeper: they belong to a branch that ended.
                if (ownersAtDepth.size() > depth)
                {
                    ownersAtDepth.resize(depth);
                    ownerExpanded.resize(depth);
                }
                // Every ancestor along the chain has to be open, not just the nearest one.
                bool chainOpen = true;
                for (size_t level = 0u; level < ownersAtDepth.size(); ++level)
                {
                    if (!ownerExpanded[level])
                    {
                        chainOpen = false;
                        break;
                    }
                }
                visible[index] = chainOpen;

                // This entry owns the next level. Whether it is open decides what follows it.
                const bool isExpanded = std::find(expandedSubmenus.begin(), expandedSubmenus.end(), index) !=
                    expandedSubmenus.end();
                if (ownersAtDepth.size() == depth)
                {
                    ownersAtDepth.push_back(index);
                    ownerExpanded.push_back(entry.submenu && isExpanded);
                }
                else
                {
                    ownersAtDepth[depth] = index;
                    ownerExpanded[depth] = entry.submenu && isExpanded;
                }
            }
        }
        bool anyVisible = false;
        for (const bool shown : visible)
            anyVisible = anyVisible || shown;
        if (!anyVisible)
            return nullptr;

        const float rowHeight = std::max(22.0f, sizes.labelHeight);
        const float padding = std::max(4.0f, sizes.inset * 0.5f);
        // A separator is a rule, not a command, so it takes a couple of pixels instead of a row's height. It still
        // advances the layout by its own height plus the gap a row leaves, which is what makes it read as a break
        // between groups rather than as a command that happens to be thin.
        const float separatorHeight = 2.0f;
        const float separatorSpacing = 6.0f;

        // The menu is as wide as its widest row, measured rather than guessed: a fixed width clips a long command and
        // wastes space on a short one. 8 pixels per character is the approximation the rest of these builders use for
        // the atlas font at this size.
        //
        // A shortcut takes its own column, so a row's width is its label plus its shortcut plus the gutter that
        // separates them. Measuring only the label is what makes a menu reserve space for text it then draws over the
        // neighbouring row.
        const float shortcutGutter = 24.0f;
        constexpr float submenuArrowGutter = 14.0f;
        const bool hasVisibleSubmenu = [&]() {
            for (size_t index = 0u; index < entries.size(); ++index)
                if (visible[index] && entries[index].submenu)
                    return true;
            return false;
        }();
        float widestLabel = 0.0f;
        float widestShortcut = 0.0f;
        for (size_t index = 0u; index < entries.size(); ++index)
        {
            if (!visible[index])
                continue;
            const auto& entry = entries[index];
            if (entry.separator)
                continue;
            const float indent = 12.0f * static_cast<float>(entry.depth);
            const float checkWidth = entry.checkable ? 14.0f : 0.0f;
            widestLabel = std::max(widestLabel,
                indent + checkWidth + static_cast<float>(entry.label.size()) * 8.0f);
            widestShortcut = std::max(widestShortcut,
                static_cast<float>(entry.shortcut.size()) * 8.0f);
        }
        const float menuWidth = std::max(120.0f,
            widestLabel + (widestShortcut > 0.0f ? shortcutGutter + widestShortcut : 0.0f) +
                padding * 4.0f + (hasVisibleSubmenu ? submenuArrowGutter : 0.0f));

        float menuHeight = padding * 2.0f;
        for (size_t index = 0u; index < entries.size(); ++index)
        {
            if (!visible[index])
                continue;
            menuHeight += entries[index].separator ? separatorHeight + separatorSpacing : rowHeight;
        }

        // Open down-right from the anchor, and flip to the other side when the menu would run past the surface.
        // A menu whose lower half is off-screen cannot be used, and clipping it would hide commands rather than show
        // them -- which is worse than opening it upward.
        const float placedX = (anchorX + menuWidth <= sizes.surfaceWidth)
            ? anchorX
            : std::max(0.0f, sizes.surfaceWidth - menuWidth);
        const float placedY = (anchorY + menuHeight <= sizes.surfaceHeight)
            ? anchorY
            : std::max(0.0f, anchorY - menuHeight);

        // The returned element is a full-surface overlay that holds the menu as its only child.
        //
        // The menu cannot be the root itself: a root is arranged to the rect its host passes in, so a root menu would
        // stretch to the whole panel instead of sitting at the click point. An overlay that covers the surface and
        // positions its child is what gives the menu its own bounds -- and it is also the element whose hit test
        // covers the area, which is what a host needs to decide a click landed outside the menu.
        auto overlay = MakeElement(UIElementType::Panel, "contextMenuOverlay",
            {sizes.surfaceWidth, sizes.surfaceHeight}, {0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f});
        if (overlay == nullptr)
            return nullptr;
        {
            UILayoutParams layout = overlay->GetLayout();
            // This is a full-surface layer, not a flow child. Absolute with a zero offset participates in its
            // parent's stack, which can push the content below it; Overlay pins it to the parent's bounds and keeps
            // the menu positioned in the same surface coordinate space.
            layout.mode = UILayoutMode::Overlay;
            // The overlay must not clip: the menu is inside it, but clipping here would also clip the drop shadow
            // the rows draw, and an overlay that clips is indistinguishable from one that does not.
            layout.clipChildren = false;
            overlay->SetLayout(layout);
        }

        auto menu = MakeElement(UIElementType::Panel, "contextMenu",
            {menuWidth, menuHeight}, {placedX, placedY}, {0.14f, 0.15f, 0.18f, 1.0f});
        if (menu == nullptr)
            return nullptr;
        // Hosts restyle the popup through these classes; the authored colours above stay as the
        // default for hosts without a context-menu rule.
        menu->AddClass("context-menu");
        {
            // The rows are placed absolutely, so the menu must not stack or stretch them: a context menu's rows line
            // up at fixed heights and a submenu's rows are indented from the same left edge.
            UILayoutParams layout = menu->GetLayout();
            layout.mode = UILayoutMode::Absolute;
            menu->SetLayout(layout);
        }

        float rowY = padding;
        for (size_t entryIndex = 0u; entryIndex < entries.size(); ++entryIndex)
        {
            if (!visible[entryIndex])
                continue;
            const auto& entry = entries[entryIndex];
            // A separator is drawn as a thin panel rather than a row: the core has no divider element, and a rule is a
            // filled quad two pixels tall, which is exactly what a panel with a solid fill already is. Building one
            // out of a new element type would add a type for a rectangle.
            if (entry.separator)
            {
                auto rule = MakeElement(UIElementType::Panel, "contextSeparator",
                    {menuWidth - padding * 4.0f, separatorHeight},
                    {padding * 2.0f, rowY + separatorSpacing * 0.5f},
                    {0.32f, 0.34f, 0.38f, 1.0f});
                if (rule == nullptr)
                    return nullptr;
                rule->AddClass("context-menu-separator");
                {
                    // A rule is not a control: leaving it interactive would let the router report hover on a line and
                    // let a click land on nothing.
                    UIStyle style = rule->GetStyle();
                    style.interactive = false;
                    style.interactiveSpecified = true;
                    rule->SetStyle(style);
                }
                menu->AddChild(std::move(rule));
                if (outDrawnEntries != nullptr)
                    outDrawnEntries->push_back(entryIndex);
                rowY += separatorHeight + separatorSpacing;
                continue;
            }

            const float indent = 12.0f * static_cast<float>(entry.depth);
            const float checkWidth = entry.checkable ? 14.0f : 0.0f;

            auto row = MakeElement(UIElementType::Button, "contextRow_" + entry.label,
                {menuWidth - padding * 2.0f, rowHeight},
                {padding + indent, rowY},
                {0.20f, 0.22f, 0.26f, 1.0f});
            if (row == nullptr)
                return nullptr;
            row->AddClass("context-menu-row");

            // What the row says: a checked toggle gets a mark, a submenu an arrow pointing right, and both sit after the
            // label so the labels of a group still line up.
            std::string text;
            if (entry.checkable)
                text = entry.checked ? "[x] " : "[ ] ";
            text += entry.label;
            // The shortcut is part of the row's text rather than a second element, because the text pass already
            // renders a run from a single string and a second element would need a second position this builder does
            // not own. It is separated by spacing wide enough that the column reads as an accelerator column.
            if (!entry.shortcut.empty())
            {
                const float labelWidth = checkWidth + static_cast<float>(entry.label.size()) * 8.0f;
                const float rowInnerWidth = menuWidth - padding * 4.0f - indent -
                    (entry.submenu ? submenuArrowGutter : 0.0f);
                const float gap = std::max(shortcutGutter,
                    rowInnerWidth - labelWidth - static_cast<float>(entry.shortcut.size()) * 8.0f);
                const int spaces = static_cast<int>(gap / 4.0f);
                text.append(static_cast<size_t>(std::max(1, spaces)), ' ');
                text += entry.shortcut;
            }
            row->SetText(text);
            {
                UIStyle style = row->GetStyle();
                style.enabled = entry.enabled;
                style.color = entry.enabled
                    ? NLS::Maths::Color {0.86f, 0.88f, 0.92f, 1.0f}
                    // A disabled row is dimmer rather than invisible: the user still needs to see that the command
                    // exists and is simply not available for this object.
                    : NLS::Maths::Color {0.48f, 0.50f, 0.54f, 1.0f};
                row->SetStyle(style);
            }
            row->SetInteractive(entry.enabled);
            if (entry.submenu)
            {
                auto arrow = std::make_unique<DisclosureArrow>(
                    "context-submenu-arrow", DisclosureArrowDirection::Right);
                arrow->SetArrowColor(row->GetStyle().color);
                UILayoutParams arrowLayout;
                arrowLayout.mode = UILayoutMode::Absolute;
                arrowLayout.size = {8.0f, 10.0f};
                arrowLayout.offsetMin = {
                    row->GetLayout().size.x - padding - arrowLayout.size.x,
                    (rowHeight - arrowLayout.size.y) * 0.5f};
                arrowLayout.anchorMin = {0.0f, 0.0f};
                arrowLayout.anchorMax = {0.0f, 0.0f};
                arrow->SetLayout(arrowLayout);
                row->AddChild(std::move(arrow));
            }

            menu->AddChild(std::move(row));
            if (outDrawnEntries != nullptr)
                outDrawnEntries->push_back(entryIndex);
            rowY += rowHeight;
        }

        // The overlay outlives the move; it is what the caller arranges, and its child is the menu at the anchor.
        overlay->AddChild(std::move(menu));
        return overlay;
    }

    std::unique_ptr<UIElement> BuildSplitPanelTree(const PanelTreeSizes& sizes,
        const std::vector<SplitRegionSpec>& regions,
        const bool horizontal)
    {
        if (sizes.surfaceWidth <= 0.0f || sizes.surfaceHeight <= 0.0f || regions.empty())
            return nullptr;

        auto root = MakeElement(UIElementType::Panel, "splitSurface",
            {sizes.surfaceWidth, sizes.surfaceHeight}, {0.0f, 0.0f},
            {0.16f, 0.16f, 0.20f, 1.0f});
        if (root == nullptr)
            return nullptr;
        {
            // The split is a stack along one axis; the regions are its children, sized by their own flex share.
            UILayoutParams layout = root->GetLayout();
            layout.mode = UILayoutMode::Flex;
            layout.direction = horizontal ? UIStackDirection::Horizontal : UIStackDirection::Vertical;
            layout.spacing = sizes.gap;
            layout.padding = {sizes.inset, sizes.inset};
            root->SetLayout(layout);
        }

        const float rowHeight = std::max(22.0f, sizes.labelHeight);
        // Interior width of a region, which is what its content has to fit inside. Using the surface width here
        // would give a fixed-width sidebar rows wider than the sidebar, and the overflow lands in its neighbour.
        const float contentWidth = horizontal
            ? sizes.surfaceWidth - sizes.inset * 2.0f
            : sizes.surfaceWidth - sizes.inset * 2.0f;

        for (const auto& region : regions)
        {
            // A region is a Panel so it can be clipped and scrolled on its own. Its extent along the split axis is
            // either a share of the leftover space or a fixed size; the cross axis fills the surface.
            const float mainExtent = region.fixedExtent > 0.0f ? region.fixedExtent : 0.0f;
            auto regionPanel = MakeElement(UIElementType::Panel, "splitRegion_" + region.label,
                horizontal
                    ? NLS::Maths::Vector2 {std::max(1.0f, mainExtent), sizes.surfaceHeight - sizes.inset * 2.0f}
                    : NLS::Maths::Vector2 {contentWidth, std::max(1.0f, mainExtent)},
                {0.0f, 0.0f}, {0.19f, 0.20f, 0.24f, 1.0f});
            if (regionPanel == nullptr)
                return nullptr;
            {
                UILayoutParams layout = regionPanel->GetLayout();
                layout.mode = UILayoutMode::Scroll;
                layout.clipChildren = true;
                layout.flexGrow = region.grow;
                // The split container decides the position; the region only states its share along the axis.
                layout.offsetMin = {0.0f, 0.0f};
                regionPanel->SetLayout(layout);
            }

            // A region's rows are sized to the region, not to the surface. The split container decides the actual
            // region width at Arrange time, so the content asks for the widest it could be and lets the region's
            // own clip bound it -- the alternative is content that overflows a fixed-width sidebar into whatever
            // sits beside it.
            const float regionContentWidth = horizontal
                ? std::max(1.0f, region.fixedExtent > 0.0f ? region.fixedExtent : sizes.surfaceWidth * 0.4f)
                : contentWidth;
            // A fixed-width region is its own bound, so content sized to it fits by construction. A growing region
            // is sized by the split at Arrange time, and content asking for less than the region is the safe
            // direction: a short row leaves space rather than an overflowing one.

            auto heading = MakeElement(UIElementType::Text, "splitHeading_" + region.label,
                {regionContentWidth, sizes.labelHeight},
                {0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f});
            if (heading == nullptr)
                return nullptr;
            heading->SetText(region.label);
            {
                UIStyle style = heading->GetStyle();
                style.color = {0.84f, 0.87f, 0.92f, 1.0f};
                heading->SetStyle(style);
            }
            regionPanel->AddChild(std::move(heading));

            for (const auto& line : region.lines)
            {
                auto row = MakeElement(UIElementType::Text, "splitLine",
                    {regionContentWidth, rowHeight},
                    {0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f});
                if (row == nullptr)
                    return nullptr;
                row->SetText(line);
                {
                    UIStyle style = row->GetStyle();
                    style.color = {0.74f, 0.76f, 0.80f, 1.0f};
                    row->SetStyle(style);
                }
                regionPanel->AddChild(std::move(row));
            }

            root->AddChild(std::move(regionPanel));
        }

        return root;
    }

    std::unique_ptr<UIElement> BuildSelectableListTree(const PanelTreeSizes& sizes,
        const std::vector<std::string>& actions,
        const std::vector<SelectableRowSpec>& rows,
        std::vector<UIElement*>* outElements,
        std::vector<UIElement*>* outActions)
    {
        if (sizes.surfaceWidth <= 0.0f || sizes.surfaceHeight <= 0.0f)
            return nullptr;

        // The surface is a scroll region rather than a plain panel: rows accumulate downwards and the surface scrolls
        // rather than compressing them. It is the same region the scroll-region builder produces, so the two places
        // that used to spell the Scroll layout by hand -- this one and the tree panel -- now agree by construction.
        NLS::Maths::Vector2 contentOffset {};
        UIScrollRegionSpec regionSpec;
        regionSpec.identity = "selectableSurface";
        regionSpec.size = { sizes.surfaceWidth, sizes.surfaceHeight };
        regionSpec.fill = UIScrollFill::None;
        regionSpec.parentExtent = { sizes.surfaceWidth, sizes.surfaceHeight };
        regionSpec.border = false;
        regionSpec.padding = { 0.0f, 0.0f };
        regionSpec.backgroundColor = { 0.16f, 0.16f, 0.20f, 1.0f };
        auto root = BuildScrollRegion(regionSpec, &contentOffset);
        if (root == nullptr)
            return nullptr;

        const float contentWidth = sizes.surfaceWidth - sizes.inset * 2.0f;
        const float rowHeight = std::max(24.0f, sizes.labelHeight);
        float cursorY = sizes.inset;

        // Actions first, because they act on the list below them and a user reads top to bottom.
        if (!actions.empty())
        {
            if (outActions != nullptr)
                outActions->reserve(actions.size());

            float actionX = sizes.inset;
            for (const auto& label : actions)
            {
                // A share of the row per button rather than a fixed width, so two buttons fill the surface and five
                // do not run past it.
                const float actionWidth = std::max(
                    sizes.buttonWidth * 0.6f,
                    (contentWidth - sizes.gap * static_cast<float>(actions.size() - 1u)) /
                        static_cast<float>(actions.size()));
                auto action = MakeElement(UIElementType::Button, "listAction_" + label,
                    {actionWidth, sizes.buttonHeight * 0.75f}, {actionX, cursorY},
                    {0.26f, 0.30f, 0.38f, 1.0f});
                if (action == nullptr)
                    return nullptr;
                action->SetText(label);
                if (outActions != nullptr)
                    outActions->push_back(action.get());
                root->AddChild(std::move(action));
                actionX += actionWidth + sizes.gap;
            }
            cursorY += sizes.buttonHeight * 0.75f + sizes.gap;
        }

        if (outElements != nullptr)
            outElements->reserve(rows.size());

        for (const auto& row : rows)
        {
            // A row is an interactive button carrying the selected state: the core has no separate Selectable, and
            // these are the two properties one has. A stylesheet keys the selected appearance off the state flag.
            auto element = MakeElement(UIElementType::Button, "listRow_" + row.label,
                {contentWidth, rowHeight}, {sizes.inset, cursorY}, {0.0f, 0.0f, 0.0f, 0.0f});
            if (element == nullptr)
                return nullptr;
            element->SetText(row.note.empty() ? row.label : row.label + "  " + row.note);
            element->SetSelected(row.selected);
            // A row identity, when the caller supplied one. Combined with the scope so a list built
            // inside another element's scope -- the entity rows in a panel that also draws sections,
            // for instance -- does not collide with the rows of a sibling list.
            if (row.identity != 0u)
                element->SetIdentity(IdentityScope::Combine(row.identity));
            {
                UIStyle style = element->GetStyle();
                style.color = row.selected
                    ? NLS::Maths::Color {0.88f, 0.92f, 1.0f, 1.0f}
                    : NLS::Maths::Color {0.76f, 0.78f, 0.82f, 1.0f};
                element->SetStyle(style);
            }
            if (outElements != nullptr)
                outElements->push_back(element.get());

            root->AddChild(std::move(element));
            cursorY += rowHeight;

            if (cursorY > sizes.surfaceHeight)
                break;
        }

        return root;
    }

    std::unique_ptr<UIElement> BuildIconButton(
        const std::string& identity,
        const NLS::Maths::Vector2& size,
        const NLS::Maths::Vector2& offset,
        const IconButtonSpec& icon,
        const bool selected,
        const bool enabled)
    {
        // Nothing to draw: a zero texture id is not a placeholder the caller can distinguish from a
        // missing icon once it is on screen, so it is refused here rather than drawn as a blank cell.
        if (icon.textureId == 0u || size.x <= 0.0f || size.y <= 0.0f)
            return nullptr;

        auto button = std::make_unique<Button>(identity);

        UILayoutParams buttonLayout;
        buttonLayout.mode = UILayoutMode::Absolute;
        buttonLayout.size = size;
        buttonLayout.offsetMin = offset;
        buttonLayout.anchorMin = { 0.0f, 0.0f };
        buttonLayout.anchorMax = { 0.0f, 0.0f };
        button->SetLayout(buttonLayout);

        // The selected fill is the button's own background, which is why the icon is a child: a Button
        // that carried the texture would draw the texture instead of this fill and the selected state
        // would show only in the tint.
        UIStyle buttonStyle = button->GetStyle();
        buttonStyle.backgroundColor = selected
            ? NLS::Maths::Color { 0.30f, 0.48f, 0.78f, 1.0f }
            : NLS::Maths::Color { 0.0f, 0.0f, 0.0f, 0.0f };
        button->SetStyle(buttonStyle);
        // The element type sets the interactive flag in the constructor, but SetStyle replaces the
        // whole style and would clear it, so it is restored explicitly.
        button->SetInteractive(enabled);

        auto iconElement = std::make_unique<Image>(identity + "##icon");

        // The icon fills the button: a tool button is a square whose whole face is the glyph, and
        // insetting it would make the hit area and the visible glyph disagree about their size.
        UILayoutParams iconLayout;
        iconLayout.mode = UILayoutMode::Absolute;
        iconLayout.offsetMin = { 0.0f, 0.0f };
        iconLayout.anchorMin = { 0.0f, 0.0f };
        iconLayout.anchorMax = { 1.0f, 1.0f };
        iconLayout.size = size;
        iconElement->SetLayout(iconLayout);

        ImageOptions options;
        options.textureId = icon.textureId;
        options.textureGeneration = std::max(1u, icon.textureGeneration);
        options.textureWidth = icon.textureWidth;
        options.textureHeight = icon.textureHeight;
        options.uvTopLeft = icon.uvMin;
        options.uvBottomRight = icon.uvMax;
        options.tint = icon.tint;
        (void)iconElement->Synchronize(options);

        button->AddChild(std::move(iconElement));
        return button;
    }


}
