#include "UI/Controls/InspectorTable.h"

#include "UI/Core/IdentityScope.h"
#include "UI/Core/UIElement.h"
#include "UI/Documents/UIElementFactory.h"

#include <algorithm>

namespace NLS::UI
{
    namespace
    {
        // The same clamp the inspector's own layout applies, restated here because the table has to
        // resolve its columns before the caller sees them and BuildInspectorPropertiesLayout lives in
        // the editor, not in the core. The two have to agree; a test pins that they do.
        constexpr float kMinimumLabelLogicalWidth = 80.0f;
        constexpr float kMaximumLabelLogicalWidth = 220.0f;
        constexpr float kCompactLogicalWidth = 260.0f;
        constexpr float kMinimumUsableValueWidth = 24.0f;
        constexpr float kIndentPerLevel = 12.0f;

        UIElement* AddChild(UIElement& parent, std::unique_ptr<UIElement> child)
        {
            if (child == nullptr)
                return nullptr;
            auto* raw = child.get();
            parent.AddChild(std::move(child));
            return raw;
        }

        std::unique_ptr<UIElement> MakeCell(const std::string& name, const float x, const float y,
            const float width, const float height, UIElementType type = UIElementType::Panel)
        {
            auto cell = CreateElement(type, name);
            UILayoutParams layout;
            layout.mode = UILayoutMode::Absolute;
            layout.size = { width, height };
            layout.offsetMin = { x, y };
            layout.anchorMin = { 0.0f, 0.0f };
            layout.anchorMax = { 0.0f, 0.0f };
            cell->SetLayout(layout);
            UIStyle style = cell->GetStyle();
            style.backgroundColor = { 0.0f, 0.0f, 0.0f, 0.0f };
            cell->SetStyle(style);
            cell->SetInteractive(false);
            return cell;
        }

        // Which rows are revealed: a row at depth N is shown only while every row that owns it is
        // expanded. The owner of a depth-N row is the nearest preceding row at depth N-1.
        //
        // The same rule the context-menu builder applies to its submenus, restated here rather than
        // shared, because a property tree's owners are rows in the same flat list and the menu's are
        // entries -- keeping one implementation for both would tie two unrelated layouts together.
        std::vector<bool> ResolveVisibleRows(const std::vector<InspectorTableRowSpec>& rows)
        {
            std::vector<bool> visible(rows.size(), false);
            std::vector<bool> ownerExpanded;
            for (size_t index = 0u; index < rows.size(); ++index)
            {
                const auto& row = rows[index];
                const auto depth = static_cast<size_t>(row.depth);
                if (depth == 0u)
                {
                    visible[index] = true;
                    ownerExpanded.assign(1u, row.expandable && row.expanded);
                    continue;
                }
                if (ownerExpanded.size() < depth)
                    ownerExpanded.resize(depth, false);
                bool shown = true;
                for (size_t level = 0u; level < depth && level < ownerExpanded.size(); ++level)
                {
                    if (!ownerExpanded[level])
                    {
                        shown = false;
                        break;
                    }
                }
                visible[index] = shown;
                // The row becomes the owner at its own depth for the rows that follow it.
                const bool keepsOpen = row.expandable && row.expanded;
                if (ownerExpanded.size() <= depth)
                    ownerExpanded.resize(depth + 1u, false);
                ownerExpanded[depth] = keepsOpen;
                for (size_t level = depth + 1u; level < ownerExpanded.size(); ++level)
                    ownerExpanded[level] = false;
            }
            return visible;
        }
    } // namespace

    InspectorTableBuild BuildInspectorTable(
        const float surfaceWidth,
        const float uiScale,
        const float labelLogicalWidth,
        const std::vector<InspectorTableRowSpec>& rows,
        const float rowHeight)
    {
        InspectorTableBuild build;
        if (surfaceWidth <= 0.0f || rows.empty())
            return build;

        const float scale = (std::max)(uiScale, 0.01f);
        const float availableLogical = surfaceWidth / scale;

        // Column widths, resolved exactly as the inspector layout resolves them: below the compact
        // breakpoint the label goes above the value and the value takes the whole width; above it the
        // label takes its clamped share and the value takes the rest.
        build.labelWidth = availableLogical < kCompactLogicalWidth
            ? surfaceWidth
            : (std::max)(kMinimumLabelLogicalWidth, (std::min)(
                labelLogicalWidth > 0.0f ? labelLogicalWidth : availableLogical * 0.34f,
                kMaximumLabelLogicalWidth)) * scale;
        build.valueWidth = availableLogical < kCompactLogicalWidth
            ? surfaceWidth
            : (std::max)(0.0f, surfaceWidth - build.labelWidth);

        auto root = std::make_unique<UIElement>(UIElementType::Panel, "inspectorTable");
        UILayoutParams rootLayout;
        rootLayout.mode = UILayoutMode::Absolute;
        rootLayout.size = { surfaceWidth, 0.0f };
        rootLayout.offsetMin = { 0.0f, 0.0f };
        root->SetLayout(rootLayout);
        {
            UIStyle style = root->GetStyle();
            style.backgroundColor = { 0.0f, 0.0f, 0.0f, 0.0f };
            root->SetStyle(style);
        }
        root->SetInteractive(false);

        const auto visible = ResolveVisibleRows(rows);
        float cursorY = 0.0f;
        // Every row's parts are named the same way -- "##propLabel", "##propValue" -- because those
        // names describe a role rather than a row. Without a scope all of them would share one
        // identity, which is what the identity scope exists to prevent.
        for (size_t index = 0u; index < rows.size(); ++index)
        {
            if (!visible[index])
                continue;
            const auto& spec = rows[index];
            IdentityScopeGuard rowScope(static_cast<uint64_t>(index) + 1u);

            InspectorTableBuild::Row built;
            built.row = AddChild(*root, MakeCell("##propRow", 0.0f, cursorY, surfaceWidth, rowHeight));
            if (built.row == nullptr)
                return build;
            built.row->SetInteractive(false);

            const float indent = kIndentPerLevel * static_cast<float>(spec.depth) * scale;
            if (spec.spansBothColumns)
            {
                // A note spans both columns: the label column is fixed width, and a truncated note is
                // unreadable. Headers and read-only explanations are notes.
                built.labelCell = AddChild(*built.row,
                    MakeCell("##propLabel", 0.0f, 0.0f, surfaceWidth, rowHeight, UIElementType::Text));
                if (built.labelCell != nullptr)
                {
                    built.labelCell->SetText(spec.label);
                    built.labelCell->SetStyle([&]
                    {
                        UIStyle style = built.labelCell->GetStyle();
                        style.color = spec.highlighted
                            ? NLS::Maths::Color { 0.36f, 0.70f, 1.0f, 1.0f }
                            : NLS::Maths::Color { 0.62f, 0.64f, 0.68f, 1.0f };
                        return style;
                    }());
                }
            }
            else
            {
                built.labelCell = AddChild(*built.row,
                    MakeCell("##propLabel", indent, 0.0f, build.labelWidth - indent, rowHeight, UIElementType::Text));
                if (built.labelCell != nullptr)
                {
                    // An expandable row shows an arrow before its name. The arrow is part of the text
                    // rather than its own element because the text pass already renders one run, and a
                    // second element would need a second position this builder does not own.
                    std::string text;
                    if (spec.expandable)
                        text = spec.expanded ? "v " : "> ";
                    text += spec.label;
                    built.labelCell->SetText(text);
                    UIStyle style = built.labelCell->GetStyle();
                    style.color = spec.readOnly
                        ? NLS::Maths::Color { 0.48f, 0.50f, 0.54f, 1.0f }
                        : spec.highlighted ? NLS::Maths::Color { 0.36f, 0.70f, 1.0f, 1.0f }
                                           : NLS::Maths::Color { 0.82f, 0.84f, 0.88f, 1.0f };
                    built.labelCell->SetStyle(style);
                }

                built.valueCell = AddChild(*built.row,
                    MakeCell("##propValue", build.labelWidth, 0.0f, build.valueWidth, rowHeight));
            }

            build.rows.push_back(built);
            build.sourceIndexes.push_back(index);
            cursorY += rowHeight;
        }

        {
            // The table's height is the sum of the rows it built, so a caller placing it in a
            // scroll region gets a content height that matches what it drew.
            UILayoutParams layout = root->GetLayout();
            layout.size.y = cursorY;
            root->SetLayout(layout);
        }

        build.root = std::move(root);
        return build;
    }
}
