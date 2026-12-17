#pragma once

#include "UI/UIDef.h"
#include "UI/Layout/UICommon.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace NLS::UI
{
class UIElement;

    // How a property row's two cells are composed.
    //
    // The inspector's rows are not a plain table. A label column holds the property's name, its
    // indentation for a nested property, and a disclosure arrow when the row has children; a value
    // column holds whatever the property's drawer produced, which may itself be several fields. The
    // generic table builder places one text cell per column, which is right for a table of
    // numbers and wrong for this: it would have to grow a second, divergent notion of a row.
    //
    // So this builds the row rather than the cell. The caller supplies what each row is; the builder
    // places the label, indents it, draws the arrow, and hands back the value cell for the caller to
    // fill -- because the value is not a string and only the caller knows which element the drawer
    // produced for it.
    struct InspectorTableRowSpec
    {
        std::string label;
        // Which group this row belongs to underneath, by the row's position in the flat list. Rows at
        // depth zero are top-level; a row at depth N is drawn only while every row that owns it is
        // open, which is the same rule the context-menu builder applies to submenus.
        uint32_t depth = 0u;
        // Whether this row has children at all. A leaf gets no arrow: an arrow that reveals nothing is
        // a control that cannot work, and the user reads it as broken rather than as empty.
        bool expandable = false;
        bool expanded = false;
        // Whether a row without a value is a note rather than an empty cell -- a header for a group,
        // or a read-only explanation. The difference matters because the label column is fixed width:
        // a note that is truncated to the label column is unreadable, so a note spans both columns.
        bool spansBothColumns = false;
        bool readOnly = false;
        // A prefab override is shown in a distinct colour, which is what tells a user this value came
        // from a prefab rather than from the scene object.
        bool highlighted = false;
    };

    // The core-drawn property table, with the value cells left for the caller to fill.
    struct InspectorTableBuild
    {
        // The table's own element, to be added to the panel's tree.
        std::unique_ptr<UIElement> root;
        // One entry per row that was built, in the order the specs were given. A row that is not
        // revealed by its owners' expansion state is absent, so a caller filling value cells iterates
        // exactly the rows it can see.
        struct Row
        {
            UIElement* row = nullptr;
            UIElement* labelCell = nullptr;
            UIElement* valueCell = nullptr;
        };
        std::vector<Row> rows;
        // Indices into the spec list of the rows that were built, so a caller can pair a built row with
        // the property it came from without recomputing the visibility rule.
        std::vector<size_t> sourceIndexes;
        // The label and value column widths in pixels, which a caller needs to size whatever it puts
        // in the value cells.
        float labelWidth = 0.0f;
        float valueWidth = 0.0f;
    };

    // Builds the property table.
    //
    // `labelLogicalWidth` is the label column's requested width in logical units; the builder clamps it
    // and scales it, which is the same arithmetic BuildInspectorPropertiesLayout performs for the ImGui
    // table this replaces. Passing zero asks for the default share.
    //
    // Returns a build with a null root when the surface has no extent or there are no rows.
    NLS_UI_API InspectorTableBuild BuildInspectorTable(
        const float surfaceWidth,
        const float uiScale,
        const float labelLogicalWidth,
        const std::vector<InspectorTableRowSpec>& rows,
        const float rowHeight);
}
