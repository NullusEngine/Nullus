# Editor Workspace

The editor follows the system scale of the display containing the main window. At 150% scaling on Windows, a 24-point tab strip occupies 36 screen pixels. To change the size of menus, text, icons and panels, adjust **Scale** under **Settings > System > Display** in Windows. This leaves the Game view’s fixed resolution setting unchanged.

The editor and Launcher use Inter (`Assets/Editor/Fonts/inter/inter-regular.ttf`, SIL Open Font License 1.1) throughout. Panel headers, component titles and overridden shortcut names use synthetic bold; characters Inter does not cover, such as CJK, fall back to the system CJK font.

The editor is the main working surface. It shares the engine code with the game runtime, so the Scene View renders through the same pipeline rather than a separate preview implementation.

![Nullus Editor: Sponza scene, hierarchy, inspector, transform gizmo, and Asset Browser](../../Screenshots/editor.png)

## Work area layout

On Windows, minimizing the main window in Edit mode reduces CPU use. The editor waits for window messages with a 16 ms timeout. System scheduling can extend the wait. This wait is disabled during playback, while a floating window is open, or while dragging a tab.

| Area | Purpose |
| --- | --- |
| Menu bar | File, Edit, Assets, GameObject, Window, Tools, Help |
| Toolbar | Icon controls for View/Move/Rotate/Scale/Rect/Transform, Pivot/Center, Local/Global, and Play/Pause/Step |
| Status bar | Active project, run state, and messages |
| Scene View | Editing viewport with gizmos, grid, and debug drawing |
| Game View | Runtime output |
| Hierarchy | Object tree of the current scene |
| Inspector | Property editing for the selection |
| Asset Browser | Browse, search, drag, and preview project assets |
| Asset View | Preview panel for material spheres, models, and Prefabs |
| Console | Logs and script diagnostics |
| Profiler | Performance analysis |
| Project Settings | Project-level configuration |
| UI Document Designer | Visual editing of UI documents |

Panels dock, float, and reorder. The `Window` menu toggles panels individually, and its `Layout` submenu provides five presets: `Default`, `Tall`, `Wide`, `2 by 3`, and `4 Split`.

## Menus

In `Window`, move between available commands to see the highlight follow the pointer: the hovered enabled row fills with the menu highlight colour and its label and shortcut turn white. Disabled commands stay dim and never take the highlight. Opening or closing `Analysis` keeps the parent column and its text at the same size.

Each top-level category opens its dropdown in its own popup window that stays allocated between openings, so reopening a menu does not rebuild the window or its render surface.

In `Window`, hover over `Layout` or click its row to open the presets beside the menu. A triangle marks each submenu. Move across the edge into the next column to select a command. If space runs out on the right, the submenu opens on the left. Use the Right Arrow key to enter a submenu and the Left Arrow key or `Esc` to go back one level.

### File

- `New Scene` (Ctrl+N), `Save Scene` (Ctrl+S), `Save Scene As...` (Ctrl+Shift+S)
- `Build`: `Build game`, `Build game and run`, `Temporary build`, `Build Profiles...`
- `Exit` (Alt+F4)

Closing the main window or choosing `File > Exit` prompts you to save any changes to scenes or the Prefab Stage. Choose `Cancel` to keep working. Once you confirm the exit, the main window disappears before the panels close.

### Edit

- `Undo` / `Redo`, where the label includes the current action such as `Undo Move GameObject`
- `Duplicate`, `Delete`, `Select All`, `Frame Selected`
- `Preferences...` opens the Preferences panel, `Project Settings...` opens project settings, and `Shortcuts...` opens the shortcut panel

### Global Toolbar

The second top row global Toolbar contains View/Move/Rotate/Scale/Rect/Transform, Pivot/Center, Local/Global, and Play/Pause/Step. Scene View's own overlays keep the transform group out of the viewport: `View Options` owns 2D, Camera View, Lighting, Effects, Visibility, Gizmos, and Options, while `Draw Modes`, `Grid and Snap`, `Search`, and `Transform Tools` are separate overlays. The two layers do not draw the same transform tool group twice.

### Assets

`Import New Asset...` opens the import dialog. `Compile shaders` and `Save materials` run the asset compile paths.

### GameObject

`Create Empty`, `Create Empty Child`, `3D Object`, `2D Object`, `Light`, and `Camera` create objects in the active scene. Primitives are grouped under `3D Object`, and `Sprite` is under `2D Object`.

### Window

`Analysis` lists the Profiler and Frame Debugger, the remaining rows toggle individual panels, and `Layout` provides the presets and saved custom layouts.

### Tools

`RenderDoc` provides `Enabled`, `Auto Open Replay UI`, `Open Capture Folder`, `Capture Next Frame` (F11), and `Open Latest Capture` (Ctrl+F11). `Tracy Profiler` provides `Open Tracy Profiler` and `Open Capture Folder`. When either tool is unavailable, its row reports that instead of opening a submenu.

### Help

`GitHub`, `Bug Report`, and `Feature Request` open the corresponding pages.

## Panel details

### Scene View

Drag a colored rotation ring to rotate around its axis, or drag the outer ring to rotate around the viewing direction. When a ring appears edge-on, drag along the visible line. The gizmo stays visible while you hold the right mouse button to look around. Release the button to resume editing.

Click an object in the scene and check that the Inspector shows it. You can still pick the object at its visible position after moving the editor window or opening a side panel. Choose `Rotate` in `Transform Tools` to show rotation rings around the selection. Switch to `Scale` to show cubes at the ends of the axes. Clicking an orientation axis in the upper right changes the view while keeping the selection.

- Hold the middle mouse button and drag to pan. Middle-click an object to center the view on the surface under the pointer without changing the selection. The `View` tool (`Q`) also pans with the left button. Hold `Alt` and drag with the left button to orbit the view pivot, or with the right button to zoom. Scroll to zoom and press `F` to frame the selection. In 2D, the wheel zooms towards the pointer. `Alt` reverses the wheel anchor. Switching between 2D and 3D keeps the current pan and zoom, and restores the previous 3D orientation and projection.
- In a 3D perspective view, hold the right mouse button to look around and use `W`, `A`, `S`, `D`, `Q`, and `E` to fly. Hold `Shift` to fly faster. In an orthographic view, right drag orbits the pivot. The rotation lock keeps the camera direction fixed and lets right drag pan.
- Drag a cone or plane to move, a ring to rotate, or a box to scale. The central scale box changes all three axes together. The `Transform` tool combines the controls. `Pivot` / `Center` sets the point of manipulation, and `Local` / `Global` sets the axes. Use `Snap` or hold `Ctrl` for increments. With the move tool, hold `V` to pick a vertex or pivot on the selection and drag it onto a destination vertex. `Shift+V` toggles vertex snapping. Releasing the mouse commits one undo step, and `Esc` cancels the drag.
- Click an axis in the upper-right orientation control to face it. `Shift`-click or middle-click an axis to use orthographic projection. The center cube and the view label transition between perspective and orthographic projection while keeping the pivot and its apparent scale fixed. `Shift`-click or middle-click the cube for an angled perspective view, and double-click it to frame the selection. Right-click the control for the named views.
- Scene View toolbars and overlays are managed by the overlay canvas. Drag a toolbar from its top strip to dock it on another edge or leave it floating. Empty dock areas show a ghost drop zone, and insertion indicators match the dragged overlay's size. Dropping onto another overlay inserts the dragged overlay beside it in the same container section. A dynamic panel is one full-height container per side; drag its inner edge to resize the shared width. Its action strip holds two mode toggles: the toolbar toggle shows the panel as a vertical toolbar and also reads as checked while minimized, and the minimize toggle folds it to the narrowest width; clearing either toggle expands the panel back. In panel mode each member's bottom edge is a height dragger: growing a chunk takes space from the chunks below it, shrinking hands it back, and the edge stops at a 44px minimum; chunk heights are saved with the layout. The chunk column is one scrolling list under a pinned action strip: the wheel scrolls it in panel mode, and toolbar mode shows a native vertical scroller. Toolbar sections that overflow the viewport get a native scroller at the trailing edge; wheel, thumb drag, and the stored offset stay in sync. Dock strips are Flex containers whose Before/After sections are separated by a spacer; toolbar sections are real ScrollViews. Overlay frames are children of their section, so containers clip their content. When a drop cannot dock, a floating ghost preview appears. Right-click an overlay for `Hide`, `Collapse`, `Fold`, or `Reset Size`. The overlay toolbar docked on the left edge lists one toggle per overlay; the trailing `...` opens the grouped overlay list. The list has an `Enable Overlays` switch, a `Displace Window` switch that makes dynamic panels shrink the rendered view instead of covering it, and a preset dropdown that shows the applied preset and marks unsaved edits with `*`. Each group header has a mixed-state checkbox that shows or hides the whole group, and clicking the group name or disclosure arrow folds the group; group foldout state is saved separately from the overlay layout. Each overlay row is a real toggle with a visibility checkbox and the overlay's icon; rows can be focused and flipped with Space. Hovering a row highlights the matching overlay, and hovering a group header highlights every overlay in the group. Transient overlays appear after the groups and open as a popup at the pointer instead of docking. Type a name and press `Save` to store the current layout as a preset; `Delete` removes the applied one. Press `` ` `` (backquote) to open the list at the pointer. `Search` is hidden by default: enable it from the list and type to filter the viewport by object name; `Show All` clears the filter. Placement, visibility, collapsed state, sizes, the enable/displace switches, and presets are saved with the Scene View layout.

### Hierarchy

Right-click an empty area near the right edge of a docked Hierarchy and point to `Create...`. The submenu can extend over Scene View. You can select `Create Empty` in that column. Near the edge of the editor window, the menu shifts up or opens to the left to keep commands visible. Click outside to dismiss it.

Hierarchy shows all loaded editor scenes, or the Prefab Stage scene while a Stage is open. Each scene header shows its name, unsaved marker, and scene icon; it can be collapsed. The header menu activates, saves, saves as, or removes a scene, and can add a `.scene` file. Object rows use reflected component icons, dim inactive objects, show Prefab/Override markers, and provide a per-scene visibility toggle.

Search flattens matches from collapsed object branches and keeps results grouped by scene. The field mode selector switches among `All`, `Name`, and `Type`: `All` supports `t:Camera` component filtering and quoted phrases; `Name` treats tokens as literal name text; `Type` treats each token as an object/component type filter. Name terms must all match, and results use natural numeric ordering. Select a result to see its path at the bottom of the panel.

Click an object to select it in the Inspector. `Ctrl` toggles an item and `Shift` selects a range of visible rows. Navigate with the arrow, `Home`, `End`, and page keys. Double-click an object to frame it in Scene View. Use `F2` or `Rename` in the context menu to edit its name, then press `Enter` to commit or `Esc` to cancel.

Drag one or more selected objects. The middle of a row places them under that object. The top and bottom edges insert them before or after it at the same level. Drop on the scene header or in empty space to append them to the scene roots. The entire group moves in a single undoable operation. Hovering a collapsed row for 0.7 seconds while dragging expands it, dragging near the top or bottom edge auto-scrolls, and cancelling a drag restores the expansion state from before the drag.

The toolbar `+` button opens the full Create menu (the same tree as the object context menu's `Create...`), and newly created objects are framed and put into rename when the `HierarchyWindow.RenameNewObjects` preference is on. Right-clicking an object offers Cut/Copy/Paste and Paste Special (as Child, keeping local or world transform), selection commands (Select All, Deselect All, Invert Selection, Select Children), Find References In Scene, the Scene Visibility submenu, Set/Clear as Default Parent (new objects created from the toolbar, the background menu, or a paste land under it), and a Prefab submenu for instances (Open in Context, Select Asset, Select Root, Unpack, Unpack Completely). Right-clicking empty space opens the background menu with Paste, Create, Select All, and Expand/Collapse All. `Ctrl+X/C/V` cut, copy, and paste; `F` frames the selection; `Alt`+arrow keys and `Alt`-clicking a foldout expand or collapse recursively. Cut objects are dimmed until pasted or `Esc` clears the cut mark.

Each row also has a picking hand toggle next to the visibility eye (both show a mixed state when descendants differ; `Alt`-click affects only the object itself), and scene headers carry the same two toggles for the whole scene plus a sticky copy while their section is scrolled. A scrollbar mirrors the scroll offset. The window can be locked from the tab strip so it stops following the global selection. Search supports exclusion terms (`-name`, `-t:Type`), shows a result count, reports `Path: ...` or `N objects selected` in the status line, and feeds its name terms to the Scene View search filter. The `Filter` toolbar button opens a query-builder bar with one editable block per filter (kind dropdown plus value field, add/remove blocks) that rewrites the search text. Dragging a column header cell reorders columns (dragging its right border resizes instead), and `Window/Hierarchy (New Window)` opens additional Hierarchy windows that share the last-interacted frame-and-rename routing. In the default (new) column layout a column header offers Visibility, Picking, Active, Tag, and Layer columns (Tag/Layer cells edit inline with undo; right-clicking the header toggles columns, stretches the Name column, or resets the layout); switch `HierarchyWindow.UseLegacyHierarchy` on for the single-column legacy layout. While a Prefab Stage is open, a stage header with a Back button and the stage name appears under the toolbar, and each stage keeps its own expanded, scroll, search, and column state. Expanded, scroll, and column state is restored (search text and sort mode are not) from the per-user preferences on reopen.

### Inspector

An assigned primary 2D texture, including a normal map, shows the same file icon in its Inspector reference field as in the Project list. Mixed values omit the individual icon. Open a texture reference and choose **Assets**. Opening and searching the list filters the catalog. The picker loads resources needed for assignment when you select an entry. If an import changes the catalog, select the entry again in the refreshed list. Visible main textures display their imported file icons as the images arrive. A type icon remains visible for assets without a usable file icon. Searching or switching pages returns the list to the top.

The Inspector handles GameObjects, components, and asset targets. The GameObject header edits Active, Name, Static, Tag, Layer, and available Prefab Apply/Revert actions; component sections fold, enable/disable, reset, copy/paste, reorder, and remove components. Reflected properties support mixed multi-selection, nested structs and arrays, enums/flags, Character, numeric and vector/Rect/Bounds/Matrix values, Color with a preview and editable RGBA channels, LayerMask/RenderingLayerMask, Hash128/GUID/EntityId, AnimationCurve/Gradient, and object or scene asset IDs with selection and clear actions; object references also support Ping. The Color popup provides HSV/RGBA sliders, hex input, a Windows screen eyedropper, and saveable swatch presets. A Gradient appears as a one-row preview and opens an editor for Blend, Fixed, and Perceptual Blend modes, color keys, alpha keys, and HDR colors. Its Gamma/Linear color space comes from field metadata and is stored with the Gradient value. Rendering Layer names can be edited under Project Settings > Rendering and are saved in the project's `UserSettings/editor-settings.json`. `SerializeReference` properties draw valid JSON as editable nested object fields and primitive values, with array elements that can be added or removed; invalid JSON falls back to a validated multiline editor. The runtime type name remains text-editable and the value can be cleared, but a concrete-type picker is not implemented yet. Custom `ComponentEditor` and `PropertyDrawer` registrations can replace the default drawing.

Fields honor reflection metadata such as `Header`, `Space`, `Tooltip`, `ReadOnly`, and `HideInInspector`; Prefab override fields show a marker and expose a per-property Revert action. A read-only field is drawn with the disabled fill and muted text and its label is dimmed, so it cannot be mistaken for an editable value; its value can still be selected and copied.

Select a GameObject in the Hierarchy. Its icon, active toggle, name, Static, Tag and Layer scroll with the components. A multi-selection shows the object count beside the name. Use the lock in the Inspector tab to keep the current selection. The tab menu offers `Data Mode` (Normal, Debug or Debug Internal) and `Search Properties`. Close the search field with `×` to clear the filter.

![A Camera in the Inspector with its object header, Transform axes, Camera properties and Add Component button](../../Screenshots/inspector.png)

Click the icon beside the object name and type a keyword to filter registered icons. For example, search for `prefab` and select its icon. Both the Inspector and Hierarchy show the new icon. Save the scene or prefab to keep the choice when you reopen it. With several objects selected, the change applies to all of them. Undo restores each previous icon. Choose `None` to return to automatic component icons.

Use the `Static` checkbox beside the name to set or clear the three supported flags. A dash means that only some flags are set or the selected objects differ. Open the arrow to choose `Nothing`, `Everything`, `Contribute GI`, `Batching Static` or `Reflection Probe Static`. For example, turn on `Batching Static` for two objects. Both receive the flag and keep their individual lighting settings. Editing these flags preserves any legacy bits in the scene or prefab.

If a selected object has children, choose `Change Children` to include all descendants or `Selected Only` to limit the change to your selection. `Cancel` discards the pending change. Undo restores each object's previous flags in one step. Press Escape or click outside to dismiss the menu.

Scenes and prefabs store the individual Static settings in `staticEditorFlags`. Older `isStatic` values load as all three flags for true and none for false. Objects with neither field have no flags. In C++, `GameObject::GetStaticEditorFlags()` reads the stored mask and `SetStaticEditorFlags()` replaces it. `GetIsStatic()` checks whether any supported flag is set, and `SetIsStatic(bool)` changes the three supported flags together. The flags record editing choices. They do not start a bake or build batches.

The Transform section shows local Position, Rotation in degrees and Scale. The X, Y and Z letters sit inside the leading cell of each number field: type a value, or press and drag the axis letter to change that coordinate. Hold Shift for finer steps. The chain button to the right of the Scale label toggles proportional scaling: while it is on, editing one axis scales the other two by the same ratio. The toggle is saved with the object and supports Undo. For example, select two objects with positions (1, 2, 3) and (1, 8, 3). Only Y shows a mixed value. Changing X to 5 keeps the two Y values. Right-click a label or value to copy the property, paste a matching value, copy its path or reset a field that has a known default.

Click a component's arrow, icon or name to expand or collapse it. Drag the title to reorder components. Right-click the title or use the three-dot button for component commands and available Prefab actions. The enable toggle sits to the right of the menu. You can still edit a disabled component's properties.

Component headers are 24 points tall. Property rows are 18 points tall with a 2-point gap. Nested labels indent by 18 points and keep the value column aligned where space permits. The X, Y and Z letters sit in the leading cell inside each number field and use red, green and blue. Hover over the X in Position to see a horizontal double arrow without clicking. It stays visible while hovering or dragging. Move into the number box to see the text cursor. Fixed property names and axis letters keep their colors and backgrounds and show no focus outline when clicked.

In Camera, click the Clear Color swatch to open the color picker or edit the R, G and B channels directly. Open Visible Layers to see which layers are checked. Select a layer to toggle it, or choose Nothing or Everything to clear or select all layers. Scroll the gradient editor to reach color and alpha keys that extend beyond the window.

Click an enum value or its arrow to open the list. It opens above the field when there is more room there and the list does not fit below. Scroll over a long list to see more choices. Press Esc to close it without changing the value. For example, choosing `Solid Color` under Camera > Clear Mode sets `SOLID_COLOR` and supports Undo.

Components added on a prefab instance use a blue titlebar and an accent-tinted name; source components removed from the instance render as a `Component (Removed)` row with a `Revert` action; overridden properties show a blue label and a left override margin; the GameObject header's `Prefab` row shows the source prefab name and provides an `Overrides` menu that lists each override with Apply/Revert plus Apply/Revert All at the bottom, `Select` to reveal the source asset in the Asset Browser, and `Open` to enter Prefab Mode. An asset Inspector header shows the asset type icon. Scroll to the end of the components and click the centered `Add Component` button. The picker groups entries by category and shows a flat list when you search. Array elements reorder by dragging their foldout row, with an insertion line while dragging; click, Ctrl-click, and Shift-click select multiple elements, a multi-selection drags as one block, and the row context menu offers Insert Above/Insert Below, Duplicate, Move Up/Move Down, and Delete, with multi-element duplicate and delete. Debug shows internal names and provides an exit button. Clicking an object reference opens a searchable picker with `Assets` / `Scene` pages when both sources apply; rows carry type icons and list the current value, `None (Type)`, matching assets, and scene objects, with a Ping action kept on the field. Dragging an asset from the Asset Browser or a scene object from the Hierarchy onto an object field highlights the drop target and assigns it; lock the Inspector first when dropping onto another object's field.

### Window layouts

#### Default docking for a panel

Right-click a panel tab or open the three-dot menu on its tab strip and choose `Default Dock`. The editor saves this preference by panel identity for the current user across projects. The panel stays in place until you close it and reopen it from `Window`.

- `Panel Default` removes the override and uses the panel's declared placement.
- `Center` uses the central document group. `Left`, `Right`, `Top`, and `Bottom` reuse a group on that side or create a split at the workspace edge.
- `Floating` opens a separate window. Without a saved rectangle, the window initially appears centered in the editor.
- `Tab With` selects a panel to join. For example, choose `Tab With > Asset Browser` to open Console in the Asset Browser tab strip. If the target is absent from the workspace, the panel uses its declared dock.

Restoring a saved layout takes precedence for existing tab groups and floating windows. `Add Tab` always uses the group where you invoked it. Fixed toolbars, the status bar, and transient windows excluded from layout persistence do not offer this menu.

Panel authors can set `dock`, `dockWith`, and `floatingSize` in `UI::PanelSpec`. Use a stable panel identity for `dockWith`. For example, Console specifies `"asset-browser"` and uses `UI::EPanelDock::Bottom` as its fallback. Floating sizes use logical points. Each unspecified axis defaults to 40% of the workspace extent, subject to panel size limits.

Click a tab to switch panels. To move a panel, hold its tab and drag until the preview appears, then release it at the destination. To resize adjacent panels, drag their shared divider and release over either panel. Right-click a tab for its menu or right-click a control inside the panel for that control’s actions.

When you drag a divider in the main window on Windows with DX12, panels and their input regions follow the divider. Text can look slightly softer during the drag while the editor reuses the previous render resolution. The panels return to the new window resolution once resizing stops.

During a series of small changes to the Scene View size, the scene image fills the viewport while its render resolution updates in steps. The image may stretch briefly. Once the size has been stable for about 120 milliseconds, the next frame uses the target resolution. A single resize or a large size change takes effect immediately.

Double-click a workspace tab to maximize its panel. Double-click again or choose `Restore` from the tab menu to return to the previous split. While a panel is maximized, tabs from other windows cannot dock in the hidden columns or rows. The last panel in the main workspace cannot be dragged away or closed. Fixed top and bottom bars do not count as panels.

Choose `Add Tab > Inspector` or `Add Tab > Hierarchy` from the destination group's tab menu. If the primary panel is open, the new tab gets its own number, such as `Inspector (2)`. The `Window` menu also offers `Inspector (New Window)` and `Hierarchy (New Window)`. To compare objects, select the first object and lock one Inspector, then select the second object. The unlocked Inspector follows the new selection. Component shortcuts apply to the focused Inspector. Saving and reloading the layout restores numbered tabs to their groups.

When you drag an asset or a Hierarchy object onto a reference field, only the active tab in the frontmost window under the pointer receives the drop. For example, drag an object from `Hierarchy (2)` and hover over the `Inspector (2)` tab until it opens. Drop the object onto a compatible field. The insertion marker in the Hierarchy disappears and the field displays the object.

You can drag a tab slightly beyond a floating window's edge to split the entire window. A drop along the existing split axis shrinks the nearest pane first. The next pane shrinks only when the first reaches its minimum size. For example, drag two panels into the same floating window. Drag one tab to the right edge of the content area, release it, and adjust the divider. Choose `Window > Layout > Save Custom Layout` and reload the layout from `Window > Layout > Custom Layouts`. The floating window restores its two columns, their proportions, and the tab order and selection in each group.

Nullus uses a serializable SplitView tree and tab stacks: dropping a tab on another leaf's tab strip inserts it as a tab, dropping on the leaf's left, right, top, or bottom edge creates a split, dropping on the window root edge splits the whole workspace, and dropping on a pane centre or outside the workspace floats the pane. Dragging a splitter resizes the adjacent panes in pixels, subject to the panes' minimum and maximum sizes, and layout positions align to the device pixel grid. Tabs show unsaved markers, truncated titles, hover and focus states, overflow scroll buttons, a trailing window menu button, and middle-click close. Selecting a tab scrolls it into view, and closing the selected tab restores the previously selected one. Double-click the 24-point tab strip to toggle pane maximization. During a tab drag, the top 39 points of the pane accept tabs. Drop on an existing tab to use its original index or in the 15 points below the strip to append the tab. Split drop zones start 39 points from the top. Press `Escape` during a drag to cancel it and clear the preview. When you close the focused tab, focus returns to the newly selected pane in that group. Closing an extra Hierarchy or Inspector tab releases that instance. Loading a layout recreates the instances it needs with their saved numbers. The tab menu uses the shared `GenericMenu` control with enabled/disabled rows, checkmarks, separators, submenus, keyboard navigation, and scrolling. On panels that support locking, click the open or closed padlock in the tab strip to toggle the lock. On panels with multiple data modes, click the stacked layers icon to cycle through them. The Inspector's Normal/Debug/Debug Internal modes use this state model. Hosts can add buttons at the right of the tab strip, and tabs carry an icon channel. During a drag every dock window is queried for a drop target, so cross-window drags share the same preview; panels receive `OnTabDragging` / `OnAddedAsTab` / `OnBeforeRemovedAsTab` / `OnTabDetached` / `OnTabNewWindow`, a panel can veto a user close through `CanClose` and opt out of maximizing through `CanMaximize`, `OnDisplayWindowMenu` and `windowActions` extend the window menu and tab-strip buttons (each action carries a width, priority, optional `menuPath` and `validate` handler), a modal popup suppresses tab interaction, an OS file drop over a tab selects it (floating windows forward the import through the editor pipeline), and an external drag hovering a tab selects it after 0.25 s. Asset Browser drags travel through the editor-level drag service, can be dropped on the Scene View, the Hierarchy (creating the matching object), or an Inspector object-reference field (assigned through the field's staged commit), and participate in the dock tab hover delay. Floating-window dock tabs, Hierarchy, Inspector, and Scene View take part too; coordinates are mapped from the floating window's client area. Several floating panels can share one floating window's tab strip; the window grouping and rectangle are saved with the panel state. Native floating windows are borderless and draw that same dock tree as their title bar, so tabs, scroll arrows, extra buttons, the window menu, and self-drawn minimize/maximize/close buttons stay clickable while the empty strip and its double-click move or maximize the window; they show the unsaved marker in their title. The `Window > Layout` menu provides Default, Tall, Wide, 2 by 3, and 4 Split presets, and saves the current Dock tree to `UserSettings/editor.docktree`. `Save Custom Layout` writes a reloadable Custom layout; saved layouts can be loaded or deleted from the menu. Layouts no longer use ImGui `.ini` files.

To dock a floating pane again, drag its **tab** to the left edge of the main workspace. Release when the full-height split preview appears. Dragging the empty part of the floating title bar moves the window. On Windows, the editor fits a restored floating dock to the nearest monitor’s work area. If a saved tab is unavailable, other tabs keep their selection by identity where possible.

### Asset Browser

The Project window organizes source assets and their sub-assets by folder. It supports search, categories, icons, drag and drop, object reference pickers and previews. Asset import can complete before a thumbnail is available. The browser requests previews for visible entries within a frame budget. A failed preview leaves the imported asset usable. Unsaved material edits update the preview in memory. Saving produces a cached preview. Previews for an asset and its sub-assets share a `.info` file beside the main artifact. Requests without an artifact use `Library/AssetThumbnails/packs`.

When you start dragging an FBX, glTF or GLB model from the Project window, the editor prepares the first model’s meshes, materials and textures as you move the pointer. The Scene View preview reuses the prepared resources and continues any pending loads. A cyan wireframe marks the drop point in the Scene View. Large models appear in sections as their meshes load. Some surfaces may look gray until their textures are ready. You can release the mouse button to place the instance while loading continues. Before releasing, press Esc or move outside the Scene View to cancel the preview. Dragging the same model again reuses resources still in memory. You can move and undo each instance independently.

Open a folder containing FBX models, glTF models or Prefabs in the Project window. You can preview them without adding them to a scene first. When the editor can resolve the complete asset, it loads meshes, materials and textures in batches even for assets with more than 64 draws. The GPU renders the complete thumbnail with a transparent background. You can continue browsing while it loads. If the graph exceeds the preview limits or dependencies are incomplete, the window keeps the previous preview or type icon until a scene supplies the required resources.

Expand a model to see its individual meshes. The editor loads the requested mesh asynchronously and renders its thumbnail offscreen on the GPU. The Project window keeps the previous preview or icon while waiting for resources or the renderer. After saving a thumbnail to disk, the Project window continues to show the matching GPU image while it is resident. It can reload the image from disk after eviction or an editor restart. Each mesh thumbnail centers the mesh bounds and uses a level view. A white preview material shows lighting and highlights from vertex normals. A translucent black wireframe follows the visible mesh edges. At 150% display scaling, a 128 × 128 mesh preview renders to a 192 × 192 HDR target. The GPU scales it to 128 × 128 before readback. Changing the display scale requests a preview for the new resolution. The default 3D prefab preview centers the combined bounds of its renderers and looks down from 20 degrees above the horizontal. Mesh and 3D prefab previews each use two directional lights with different directions and intensities. Material spheres use one directional light and brighter ambient light by default. The same material can look different across these views.

Choose `Two Column Layout` or `One Column Layout` from the ⋮ menu on the tab strip. The editor remembers your choice. Use `+` on the left of the toolbar to create assets. Use the right side to search or filter by type and label. A clear button appears inside the search box when you enter a query.

In two-column mode, the left pane contains the folder tree, favorites and saved searches. The right pane shows the current path above the folder contents. Drag the divider to resize the tree. The search box stays in place. For example, open `Assets/Models` and click `Assets` in the path to go up one level. Click `...` to access intermediate folders when the path is too long. In one-column mode, files and folders share a tree rooted at `Assets`. Click a row to select it. Double-click a folder or click its arrow to expand or collapse it.

During a search, the scope bar replaces the path. Choose `All`, `In Packages`, `In Assets` or `Selected Folder`. The last option includes subfolders. Narrow panes show a dropdown with the same options. Changing scope alone does not start a search. The search box accepts free text plus structured conditions: `t:`/`type:` type, `l:`/`label:` labels, `a:` scope (`assets`/`packages`/`selected`/`all`), and `i:` import issues (`warnings`, `errors`, `all`), `b:` asset-pack name, and `glob:` path patterns (for example `glob:"**/*.mat"`; `**` crosses directories while `*`/`?` stay within a segment), and `ref:` reverse-reference search (`ref:"Assets/Textures/Hero.png"` or a GUID, listing sources that directly reference that asset); `key:value` and `key=value` are equivalent, quoted spans stay together, multiple values in one dimension union while dimensions intersect, and unrecognized tokens remain name text. Clearing a search returns to the folder browsed before searching, or to the parent folder of a result selected during the search. While Locked, external selection changes do not move the window.

The Project window uses the `Alpha Is Transparency` import setting for static thumbnails of 2D textures. When enabled, the thumbnail retains the alpha channel. Before resizing a source image, the editor extends colors from visible pixels into nearby fully transparent areas to reduce color fringes. The extension reaches at most 31 source pixels. Pixels beyond that range keep their original color. When disabled, the thumbnail displays only RGB. For example, an icon with red pixels under a fully transparent background shows a red background when this setting is off.

For default color textures with both `sRGB Texture` and `Mipmaps Enabled` selected, the Project window averages color in linear space and converts it back to sRGB when both dimensions can be halved together to reach the preview size. For example, each pixel in a 128×128 preview of a 256×256 source comes from four adjacent source pixels.

The bottom slider and Ctrl+wheel adjust the icon display size: 16 is the list row height and 32-96 are grid icon sizes (slider values 20-31 normalize to 32); wheel steps cross the 16/32 boundary in one jump. Static previews are always generated into a 128x128 target box regardless of display zoom: plain textures fit by the smaller axis ratio or keep their source size (each axis at least 2), sprite sub-assets use only their own rect with integer upscaling for small sprites, material spheres keep authored roughness and other surface parameters, and audio shows an orange per-channel waveform. Labels are written under the canonical meta key with legacy-spelling compatibility on read, and saved searches carry stable ids migrated from the legacy format. In the ⋮ menu on the tab strip, use `Hide Package` to hide or restore an individual package and `Show Hidden Packages` to view hidden packages. Press `Ctrl+K` or use the Window menu to open Quick Search. Type to filter up to 64 results. Enter `t:Audio Hit` to find audio with Hit in the name or path. Its waveform appears next to the name when ready. Distinct sub-assets with the same name in one file appear as separate results. Primary textures first show their imported file icons. In normal search results, primary 2D textures with source files up to and including 16 MiB use the texture object when available and request it asynchronously when needed. Larger sources and audio use static previews. After a result stays in view for about 0.2 seconds, Quick Search requests a full preview, prioritizing the selected row. The preview replaces the icon when ready. Rows stop retrying when they leave the viewport. Closing the window releases search subscriptions. Use the arrow keys to move the selection and scroll it into view. Press Enter to open the selection or Esc to close the window. In a Git project, cards show a VCS status badge (M/A/D/R/?) at the top-right corner.

Use the arrow keys to move the selection. Hold Shift to extend or shrink it. In the single column tree, Left and Right collapse and expand folders and source assets. Page Up and Page Down keep the current column when possible. Changing the panel width or preview size keeps the first visible entry in view where possible. Revealing a child from the Inspector expands its source and scrolls to the child.

Combine filters in the search field. For example, `l:"Day time" b:"UI icons"` filters by both label and asset pack. Clearing the field removes the active filters. Saved searches retain their scope. All searches both project assets and visible packages.

In the grid, click the circular arrow beside a source asset to expand or collapse its children. Each row of child previews shares a rounded strip with a soft shadow. Names appear below the strip. A notch on the right and a point on the left of the next row mark a group that continues across rows. Generated HLOD proxies follow the other children of a model. A type icon appears beside the name when a preview is ready, except for textures. Selection highlights the preview and name separately. List view uses indentation to show the hierarchy.

The bottom bar shows the selected asset's file path (never the sub-asset key) with a folder icon per ancestor and the asset's own icon on the last segment; it only splits into one row per path segment while searching.

### Console

Collects build diagnostics, asset import errors, script logs, and runtime errors. The logging surface is documented in the [Scripting API Reference](../scripting/api.md).

### Profiler

Live data requires the matching build switches. See [Profiling and Graphics Debugging](../quality/profiling.md) for enabling them and reading the numbers.

### Icon Browser

`Window > Icon Browser` is a development window: search by id/tag/alias, preview size tiers, interaction states and Dark/Light icon themes, filter Missing/Unused, inspect texture generation and load diagnostics, and hot reload with `Reload editor icons`. The manifest under `Tools/Icons` is build-time only.

## Panels and script extensions

Project editor scripts can register custom Inspectors, tool windows, and menu items; the results appear under the `Window` and `Tools` menus. See [Editor Script Extensions](../architecture/editor-extensions.md).

## Next steps

- [Viewport Controls and Shortcuts](interaction.md) turns the common actions into muscle memory.
- [Editor and Project Settings](settings.md) configures rendering, caches, and user preferences.
