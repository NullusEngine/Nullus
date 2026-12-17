#pragma once

#include "UI/UIDef.h"
// NLS::Maths::Vector2 and NLS::Maths::Color name the sizes and colours in the specs below, so the header
// needs their definitions and not just a forward declaration.
#include "UI/Layout/UICommon.h"

#include <memory>
#include <string>
#include <vector>

namespace NLS::UI
{
    class UIElement;
}

namespace NLS::UI
{
    // The surface the tree is laid out against, and how far its content has been scrolled.
    //
    // A host passes its own window's extent: a panel its content region, a full-screen tree its
    // surface size. Everything inside the tree is shared.
    struct PanelTreeSizes
    {
        float surfaceWidth = 320.0f;
        float surfaceHeight = 200.0f;
        // How far the content has been scrolled down, in surface units.
        //
        // A list that only builds the rows which fit on one screen can never show the rest of itself: the rows
        // below the fold are exactly the ones it skipped. Giving the builder the scroll offset is what lets it
        // build the window of rows that is actually on screen instead of the window that would be on screen at
        // offset zero.
        //
        // This is the same idea as a clipper, expressed where the rows are built rather than where they are
        // drawn: nothing past the visible band is ever created, so the cost of a list follows its height and
        // not its length.
        float scrollY = 0.0f;
        // Logical padding around the demo content, so the tree is not flush against the surface.
        float inset = 16.0f;
        float labelHeight = 28.0f;
        float buttonWidth = 140.0f;
        float buttonHeight = 40.0f;
        float toggleWidth = 120.0f;
        float toggleHeight = 32.0f;
        float sliderWidth = 200.0f;
        float sliderHeight = 28.0f;
        float fieldWidth = 136.0f;
        float fieldHeight = 28.0f;
        float scrollWidth = 136.0f;
        float scrollHeight = 40.0f;
        float dropdownWidth = 136.0f;
        float dropdownHeight = 28.0f;
        float gap = 12.0f;
    };

    // A row of a simple panel-builder table: one string cell per column. The
    // data-model TableRow used by TableView carries stable row identity and stays
    // a separate type.
    using PanelTreeTableRow = std::vector<std::string>;

    // A table of labelled columns with one text cell per column.
    //
    // Grid layout already computes the row and column rectangles, so the tree only has to place one Text
    // element per cell. That is what lets an editor table migrate without the core growing a table
    // layout of its own.
    //
    // Returns null when the surface has no extent or the column count is zero.
    [[nodiscard]] NLS_UI_API std::unique_ptr<NLS::UI::UIElement> BuildTablePanelTree(
        const PanelTreeSizes& sizes,
        const std::vector<std::string>& headers,
        const std::vector<PanelTreeTableRow>& rows,
        float rowHeight);

    // A panel that shows one status line above one detail line.
    //
    // This is what an editor panel needs from the core before it can be migrated: a tree built from that
    // panel's own content rather than from a fixed demo arrangement. Living here, beside the demo builder,
    // means a migrated panel and a host check construct their trees the same way.
    //
    // Returns null when the surface has no extent.
    [[nodiscard]] NLS_UI_API std::unique_ptr<NLS::UI::UIElement> BuildStatusPanelTree(
        const PanelTreeSizes& sizes,
        const std::string& statusLine,
        const std::string& detailLine);

    // One background task as the list needs it: a title, a state line and an optional fraction done.
    struct TaskRow
    {
        std::string title;
        std::string state;
        // Negative means the task reports no progress, which is different from zero percent done: a task
        // that has not started and one that is stalled both look like 0, and only the former can say so.
        float progress = -1.0f;
        bool failed = false;
    };

    // A list of task rows, each with a title line, a state line and a progress bar when the task reports
    // progress, plus a clear button pinned to the bottom.
    //
    // The core has no ProgressBar element -- the type exists but nothing draws it -- so the bar is two
    // panels: a track the width of the row and a fill sized to the fraction. That is the same shape the
    // runtime's own progress bars resolve to once they are drawn as quads, and it keeps this builder free of
    // a new element kind.
    //
    // The clear button is built last and its element is reported through `outClearButton`, so a host can
    // compare it against a PointerOutcome's hovered element and act on the click. Walking the tree to find it
    // would tie the host to the tree's shape. The button is only built when there are rows, because an action
    // that can never apply reads as broken rather than as inapplicable.
    //
    // Returns null when the surface has no extent.
    [[nodiscard]] NLS_UI_API std::unique_ptr<NLS::UI::UIElement> BuildTaskListPanelTree(
        const PanelTreeSizes& sizes,
        const std::vector<TaskRow>& tasks,
        NLS::UI::UIElement** outClearButton = nullptr);

    // One row of a tree: a label, whether it has children, and whether it starts expanded.
    struct TreeRowSpec
    {
        std::string label;
        // How many levels below the top-level rows this one sits. Zero is a root row; one is a child of the
        // previous row at depth zero. A caller that walks its own hierarchy emits rows depth-first and fills
        // this in, so the builder never has to guess the nesting.
        uint32_t depth = 0u;
        // A row with children draws an arrow and can be expanded; a leaf cannot.
        bool hasChildren = false;
        bool expanded = false;
        // Selected rows are drawn with the selected state, which a stylesheet can key on.
        bool selected = false;
        // A caller-defined identity for this row, carried on the built element and read back through
        // GetIdentity().
        //
        // A host that keeps per-row state across rebuilds needs to say which row it means, and the label cannot
        // do that: it is not unique in a scene, it changes when an object is renamed, and the built element's own
        // text carries a disclosure prefix that the spec never had. The identity is opaque here because the
        // builder has no idea what a caller considers identity -- a scene uses an object handle, a file list uses
        // a path.
        uint64_t identity = 0u;
        // When set, this row is being edited and renders as a text field holding `editText` rather than as a label.
        //
        // Editing is a property of the row, not of the tree: the builder draws it, the host owns the draft. The
        // alternative -- the host building a field of its own next to the tree -- would put two elements on the
        // same line and leave whichever one the layout happened to place second.
        bool editing = false;
        std::string editText;
    };

    // A tree of rows, one per nesting level.
    //
    // Each row is a TreeNode element whose children are the rows beneath it, so expanding a row reveals the
    // subtree rather than a flat list that grows. The rows are specified depth-first: `depth` says how far
    // below the previous row this one sits, which is how a caller that walks its own hierarchy emits them.
    //
    // The identity the tree builder gives its search field.
    //
    // Fixed rather than caller-supplied because the field is part of the tree shape, not of a caller's data. A host
    // that needs the field's text after a rebuild looks it up by this identity instead of holding a pointer that
    // the next rebuild would free.
    inline constexpr uint64_t kTreeSearchFieldIdentity = 0x7472'6565'7365'6172ull;

    // Returns null when the surface has no extent or the spec list is empty.
    //
    // When `searchText` is not null a search field is built above the rows and reported through `outSearchField`, so
    // a host can compare a routed click against it. The field is outside the scroll container on purpose: a filter
    // box that scrolls away with the list it filters is not a filter box.
    [[nodiscard]] NLS_UI_API std::unique_ptr<NLS::UI::UIElement> BuildTreePanelTree(
        const PanelTreeSizes& sizes,
        const std::vector<TreeRowSpec>& rows,
        const std::string* searchText = nullptr,
        NLS::UI::UIElement** outSearchField = nullptr);

    // One row of a context menu: its label, and whether it is a command or a submenu that grows sideways.
    struct ContextMenuEntrySpec
    {
        std::string label;
        // A submenu opens to the right of the row that owns it. Its entries live in the same flat list after it,
        // nested by `depth`, the way BuildMenuBarTree's lists are.
        bool submenu = false;
        uint32_t depth = 0u;
        // A disabled entry is drawn greyed and cannot be clicked. This is how a command that does not apply to the
        // clicked object -- Duplicate on nothing, Delete on a read-only object -- is shown rather than hidden.
        bool enabled = true;
        // A separator is a rule between groups rather than a command: it has no label and cannot be clicked.
        //
        // A flag on the entry rather than its own list kind, because a menu's groups are a property of the ordering its
        // caller chose, and giving the builder a second list to walk would make the two disagree about depth.
        bool separator = false;
        // Shown right-aligned, the way a menu shows the accelerator of a command. Empty when the command has none.
        std::string shortcut;
        // Whether the entry is a toggle, and whether it is currently on. A checked entry shows a mark before its label.
        bool checkable = false;
        bool checked = false;
    };

    // A context menu anchored at a point, drawn on top of whatever the surface already holds.
    //
    // The core still has no popup layer, but it does not need one for this: children are painted in order and hit
    // tested in reverse, so the last child of a surface is on top of the others and receives the pointer first. The
    // menu is therefore returned as a plain element, and a host attaches it to its own surface as the final child --
    // which is also what makes it overlap the tree without a second stacking system.
    //
    // The menu opens downward and to the right of `anchorX, anchorY`, and flips to the other side when it would run
    // past the surface: a menu whose lower half is off-screen cannot be used, and clipping it would leave a menu with
    // missing commands.
    //
    // Returns null when the surface has no extent or the entry list is empty.
    //
    // `expandedSubmenu` is the index of the entry whose submenu is open, or a value past the end when none is. The
    // builder does not own that state: a menu is rebuilt whenever the caller's state changes, the way the tree is, so
    // holding the open submenu in the builder would mean two owners of one decision. Entries below `depth` zero are
    // drawn only when their owning entry is the expanded one -- otherwise they would be painted as extra rows inside
    // the parent menu rather than as a submenu.
    // `expandedSubmenus` holds the entries whose submenus are open, and the builder draws the children of those and of
    // nothing else.
    //
    // The builder does not own this state: a menu is rebuilt whenever the caller's state changes, the way the tree is,
    // so holding the open set in the builder would mean two owners of one decision. A set rather than a single index
    // because a menu can nest: "Create" opens a group, and the group opens its objects, and both have to be open at
    // once for the third level to be visible.
    // Additionally reports the entry index of every row it actually drew, in the order it drew them.
    //
    // A caller that has to bind a command to each row would otherwise have to re-derive which entries are visible,
    // and two copies of that rule are two things that can disagree: a closed submenu's rows are absent, so matching
    // rows to entries by position binds a command to the wrong row. The builder already decided, so it reports.
    [[nodiscard]] NLS_UI_API std::unique_ptr<NLS::UI::UIElement> BuildContextMenuTree(
        const PanelTreeSizes& sizes,
        float anchorX,
        float anchorY,
        const std::vector<ContextMenuEntrySpec>& entries,
        const std::vector<size_t>& expandedSubmenus = {},
        std::vector<size_t>* outDrawnEntries = nullptr);

    // One entry in a menu: either a command the user can invoke or a submenu that opens further entries.
    struct MenuEntrySpec
    {
        std::string label;
        // The shortcut shown right-aligned. Empty when the entry has none.
        std::string shortcut;
        // Whether the entry is a toggle, and whether it is currently on.
        bool checkable = false;
        bool checked = false;
        bool enabled = true;
        // Whether this entry opens a submenu. A submenu's own entries live in the same flat list after it,
        // nested by `depth`.
        bool submenu = false;
        uint32_t depth = 0u;
    };

    // A menu bar row whose lists open on click.
    //
    // The core has no popup layer, and a menu that paints its entries inside the bar would cover the panel
    // it belongs to. Entries are therefore laid out as a dropdown: the open list is drawn under the bar and
    // clipped to the surface, which is what makes a menu usable before a real overlay stack exists.
    //
    // The first entry of each top-level list is emitted at depth 0 and its children at depth 1, mirroring
    // BuildTreePanelTree's nesting rule so a caller emits both the same way.
    //
    // Returns null when the surface has no extent or the entry list is empty.
    [[nodiscard]] NLS_UI_API std::unique_ptr<NLS::UI::UIElement> BuildMenuBarTree(
        const PanelTreeSizes& sizes,
        const std::vector<MenuEntrySpec>& entries);

    // One region of a split panel.
    struct SplitRegionSpec
    {
        std::string label;
        // Share of the leftover space. Zero means "take only what its content needs", which is how a fixed-width
        // sidebar and a growing main area coexist.
        float grow = 0.0f;
        // A fixed extent along the split axis, used when grow is zero.
        float fixedExtent = 0.0f;
        std::vector<std::string> lines;
    };

    // A panel divided into regions along one axis, each region its own scrolling column.
    //
    // This is what an editor panel with a sidebar and a content area needs, and it is the shape ImGui spells with
    // BeginChild: several independent regions inside one window, each clipped and scrolled separately. The core
    // expresses it with nested containers and a split axis rather than a child-scope API, because a region that
    // is a normal element composes with everything else -- a region can be a table, a tree or a list without a
    // second layout system deciding its bounds.
    //
    // Returns null when the surface has no extent or there are no regions.
    [[nodiscard]] NLS_UI_API std::unique_ptr<NLS::UI::UIElement> BuildSplitPanelTree(
        const PanelTreeSizes& sizes,
        const std::vector<SplitRegionSpec>& regions,
        bool horizontal);

    // One selectable row of a list: a label, whether it is the chosen one, and a trailing note.
    struct SelectableRowSpec
    {        std::string label;
        bool selected = false;
        // A quiet suffix such as "(default)". Empty when the row has none.
        std::string note;
        // What a click on this row reports. Zero means "no identity of its own", which is what a
        // list that only needs the clicked element pointer wants. A host that keeps its selection
        // across frames -- because the rows are rebuilt every frame and the pointer changes -- sets
        // this, and reads it back from the element rather than counting rows.
        uint64_t identity = 0u;
    };

    // A list of selectable rows with an optional row of actions above them.
    //
    // This is the shape a settings panel uses for its profile list: rows that can be clicked one at a time, a
    // note on the row that is the default, and a couple of buttons that act on the list. The core has no
    // Selectable element, so a row is an interactive Button carrying the selected state -- the same two
    // properties a Selectable is.
    //
    // `actions` may be empty, in which case no action row is built. The built elements are reported through
    // `outElements` in the same order as `rows`, so a host can compare a routed click against them without
    // walking the tree.
    //
    // Returns null when the surface has no extent.
    [[nodiscard]] NLS_UI_API std::unique_ptr<NLS::UI::UIElement> BuildSelectableListTree(
        const PanelTreeSizes& sizes,
        const std::vector<std::string>& actions,
        const std::vector<SelectableRowSpec>& rows,
        std::vector<NLS::UI::UIElement*>* outElements = nullptr,
        std::vector<NLS::UI::UIElement*>* outActions = nullptr);

    // What an icon button draws, and what it should look like while doing it.
    //
    // The texture id and its sub-rect come from whoever resolved the icon: an icon service knows which
    // atlas page holds it and which cell it occupies, and the core only has to draw that cell. This is
    // the hand-off that lets a tool button live in the core instead of in the host's own image widget.
    struct IconButtonSpec
    {
        uint64_t textureId = 0u;
        uint32_t textureGeneration = 0u;
        uint32_t textureWidth = 0u;
        uint32_t textureHeight = 0u;
        // The drawn cell, in normalised UV. The default is the whole texture, for a one-image-per-file
        // icon, so a caller that has no atlas to index does not have to compute a UV pair.
        NLS::Maths::Vector2 uvMin { 0.0f, 0.0f };
        NLS::Maths::Vector2 uvMax { 1.0f, 1.0f };
        // Tint multiplied over the icon. White leaves a colour icon untouched and is what a monochrome
        // icon expects when its state colour has already been applied.
        NLS::Maths::Color tint { 1.0f, 1.0f, 1.0f, 1.0f };
    };

    // A square button that draws an icon, addressed by the identity a routed click reports.
    //
    // The icon is a child Image rather than the button's own texture: an element draws its texture only
    // when it is an Image or a NineSlice, so a Button carrying a texture would draw its background and
    // nothing else. Making the icon a child also keeps the button's own background free for the selected
    // and hovered fills.
    //
    // `identity` is what the router reports when the button is clicked; it must be unique within the
    // tree. Returns null when there is nothing to draw: a zero texture id would produce a button with no
    // icon, which is indistinguishable from a broken icon and better reported by the caller.
    [[nodiscard]] NLS_UI_API std::unique_ptr<NLS::UI::UIElement> BuildIconButton(
        const std::string& identity,
        const NLS::Maths::Vector2& size,
        const NLS::Maths::Vector2& offset,
        const IconButtonSpec& icon,
        bool selected,
        bool enabled);
}
