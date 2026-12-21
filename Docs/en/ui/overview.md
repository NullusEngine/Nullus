# UI Overview

Nullus UI is retained-mode: a document describes an element tree, and the runtime builds instances from it, lays them out, and produces a draw snapshot. UI can be drawn on screen or attached to objects in world space.

The retained renderer keys each batch by the element identity and its ordinal. A batch whose key and geometry are unchanged keeps its command, page range and shader/clip entries across frames; only changed batches append to the persistent pages, and the pages are compacted when discarded ranges outweigh the live set. Batch hashing and command conversion run on the engine's bounded job system when one is available, and serially otherwise. The GPU-side dynamic buffer follows the same page generation: a prepare uploads only the appended vertex/index tail while the generation and capacity are unchanged, and falls back to a full upload after a reset, compaction, or buffer reallocation.

Element mesh generation is parallel as well. `UIElement::BuildDrawSnapshot` carries a single split budget: the first subtree with at least 32 nodes paints each child subtree into its own snapshot on the job system, then appends the snapshots in paint order. The merge remaps clip indices by rectangle, moves vertex/index ranges, and rebases text-run batch anchors, so z-index ordering and text insertion points are identical to a serial walk. `UIPaintSchedule::Serial` forces the calling thread and is what measurements and determinism checks use; `Auto` is the default used by documents, panels and hosts. `UIDrawSnapshotDiagnostics::parallelPaintJobCount` reports how many child subtrees were scheduled.

`VisualPanel` caches the whole frame. When the tree is free of layout, paint and style changes, the surface and DPI are unchanged, the font atlas identity and content generation match, and no declarative transition or time-based paint (a blinking caret) is active, the previous snapshot is copied and `PanelFrameStats::snapshotReused` is set instead of re-resolving styles, re-running Yoga and re-tessellating. A clean tree also skips the style pass entirely; `stylePassCount` reports when rules were resolved, and `paintPassCount` when geometry was rebuilt. `dirtyNodeCount` counts the nodes that were stale at frame start. `MarkPaintDirtyForElement` records a descendant paint change without claiming the ancestors' own geometry changed, so leaf-only controls still invalidate the frame.

A frame arranges until the tree stops growing. A geometry callback can build content while being arranged -- a virtualised grid learns its viewport and adds its rows -- and that content has never had a box. `VisualPanel` therefore clears the dirtiness a pass is about to satisfy, arranges, and repeats while the arrange itself created more work, up to a bounded number of passes. Painting content that a callback added without this second arrange would leave it at zero size until some unrelated input forced another frame.

Text is measured from the font face's metrics, not only from glyphs the atlas has already rasterized. `MeasureTextWidth` returns a rasterized (or baked) glyph's stored advance when it has one and otherwise reads the face's metrics, which are the same numbers rasterization would store and are computed without allocating an atlas cell. A host's first frame therefore centres and wraps text correctly even though no glyph exists yet; zero is returned only when no face is registered and the glyph is not in the atlas.

A panel keeps its root between frames. Implement `BuildContent(width, height)` to create controls on first display, after resizing or when the structure changes. A null root clears the surface and the next content pass retries. Call `MarkContentDirty()` when an action changes which controls should exist. Opening, closing, focus, name, docking, lock, data mode and style sheet changes invalidate the content automatically.

Use `PrepareContent()` to service asynchronous work and observe external data before the framework decides whether to build. For example, `ObserveContent(model.Revision(), filter)` tracks the last values in call order. Supply comparable values in a stable order, preferably model versions for large collections. Adding or removing observed values also invalidates the tree. An embedded panel can expose its changes to the parent through `ObserveContent(child.SynchronizeContent())`.

Use `UpdateContent(root, width, height)` to change existing controls before painting. Updating a label or an image through its setter lets the framework handle layout and drawing. Calling `MarkContentDirty()` here requests a rebuild in the same pass. An invalidation raised inside `BuildContent` applies to the next pass.

In a virtualized list, use `parent.InsertChild(index, std::move(child))` to insert a row entering the viewport. Indices start at zero. An index equal to the child count appends the row. The parent takes ownership of the new row and existing siblings stay attached. Call `VisualTree::RefreshRegistry()` after directly modifying an attached tree. When you change rows in `Panel::UpdateContent`, the panel refreshes the registry and input targets when the layout becomes dirty.

Dirty frames also reuse per-element paint blocks. Every element caches the geometry it emits itself -- background, border, `OnPaint` content, focus ring and text runs, but not its children -- keyed by its paint version plus the inherited clip, opacity, transform, layout origin, surface rect, depth and mask stack. When a sibling changes, the unchanged elements append their cached block instead of re-tessellating; a changed element rebuilds only its own block while the descent continues. Time-based paint is not cached. Content inside a mask caches too: the block stores the inherited mask layers and re-interns them on reuse, and a changed mask shape invalidates it through the stack signature. A changed context (an animated ancestor opacity, for example) invalidates the blocks below it. `UIDrawSnapshotDiagnostics::paintBlockHitCount` and `paintBlockRebuildCount` report the split.

A container can opt into a whole-subtree block with `UIElement::SetSubtreePaintCacheEnabled`. When nothing below it changed, the cached subtree snapshot is appended and the walk does not descend at all; layout or paint changes anywhere below invalidate the block through a subtree paint version. `VisualPanel` applies an automatic policy by default (`PanelSettings::automaticSubtreeCache`): starting below the root, it enables the first disjoint containers that have at least two children and eight nodes, skips single-child chains, and never caches a subtree containing a control that can paint from wall-clock time (a text field). A time-based control added later disables its ancestors' blocks, and `UIDocumentInstance` applies the same policy to loaded roots. `subtreeBlockHitCount`, `subtreeBlockRebuildCount` and `subtreeBlockSkippedNodeCount` report subtree reuse.

## Building blocks

| Component | Purpose |
| --- | --- |
| `UIDocument` | Definition loaded from a canonical XML `.nxml` document, with its element tree and styles |
| `UIDocumentInstance` | Runtime instance holding the element tree, generation, and signal bus |
| `UIElement` | Element node with type, layout, style, text, and interaction state |
| `UIStyleSheet` | State-aware style sheet applying per-state patches |
| `UIInputRouter` | Hit testing, pointer capture, focus, and keyboard dispatch |
| `UIAnimationPlayer` | Track-based animation (currently opacity tracks) |
| `UIDataContext` | Path-addressed data binding with change subscriptions |
| `UISignalBus` | Named signals and subscriptions |
| `UILocalizationTable` | Localization table with a fallback locale |
| `UICanvasComponent` | Connects a document instance to the scene, render mode, and sorting |

## Document format

`.nxml` source files use XML and document schema version `1`. The Editor and Cook share the same reader, validation, and canonicalization path to produce a `UIDocument` Artifact. At runtime, the Runtime Manifest and `AssetLoadService` resolve that Artifact; the Player does not read the original `.nxml` file. UI node types use element tags, while attributes and grouped child elements carry the fields:

```xml
<?ui-document version="1" document-id="11111111-1111-4111-8111-111111111111"?>
<VisualElement name="HUD" node-guid="22222222-2222-4222-8222-222222222222"
               layout-mode="Overlay" layout-size="1920,1080">
  <Label name="Score" text="Score: 0" layout-size="260,40" />
</VisualElement>
```

Each node carries:

| Field | Notes |
| --- | --- |
| `node-guid` | Stable node identity; save it explicitly so moves or inserted siblings do not change the identity |
| Tag name | Element type, such as `VisualElement`, `Image`, `Label`, or `TextField` |
| `name` / `class` | Name and style class |
| `layout-*` / `<layout>` | Layout fields |
| `style-*` / `<style>` | Inline style fields |
| `text` / `password-mode` | Text and password mode |
| `render-target` | Whether a dedicated render target is needed |
| `<texture>` / `<font>` | Asset ID, SubAsset Key, and optional path references |
| `font-pixel-size` | Font size |
| Child elements | Child nodes |

If `node-guid` is omitted, loading generates a deterministic value from the document ID and node path. Save explicit IDs when an element should keep its identity after the tree changes. The Editor may use a structured in-memory model, but XML is the persisted `.nxml` format.

### Named templates and slots

Declare a template at the document level. In `Card.nxml` use `<VisualElement><VisualElement slot-name="actions" /></VisualElement>`. Put the following file in the same directory.

```xml
<NXML xmlns:ui="nullus:ui">
  <ui:Template name="Card" src="Card.nxml" />
  <ui:VisualElement>
    <ui:Instance template="Card" name="left">
      <ui:Button slot="actions" text="Save" />
    </ui:Instance>
  </ui:VisualElement>
</NXML>
```

The button is inserted into the slot inside `left`. Instances have independent slots. A child without a slot remains on the instance container. Slot names must be unique inside each template. Unknown templates and missing slots produce diagnostics. Saving normalizes named instances to `<template src="Card.nxml">` references.

## Element types

`Panel`, `Image`, `NineSlice`, `Text`, `RichText`, `Button`, `Toggle`, `Radio`, `Slider`, `ProgressBar`, `TextField`, `Dropdown`, `ScrollView`, `Scrollbar`, and `ListView`.

## Layout modes

| Mode | Notes |
| --- | --- |
| `Absolute` | Absolute coordinates |
| `Stack` | Single-direction stacking |
| `Flex` | Flexible layout |
| `Grid` | Grid layout |
| `Overlay` | Overlapping children |
| `Scroll` | Scrollable container |

Layout runs in `UpdateLayout(viewportSize, dpiScale)`. The instance caches the last layout and skips recomputation when neither the viewport nor the DPI changed, while still producing a frame-scoped snapshot.

### Inline style declarations

Use `style` on an NXML element for NSS declarations. Inline declarations override matching sheet rules, including state selectors. They can use variables defined on an ancestor. Do not include selectors or imports in this attribute.

```xml
<VisualElement style="--action-alpha: 0.75; flex-direction: row;">
  <Button name="Save" style="opacity: var(--action-alpha); width: 50%;" />
</VisualElement>
```

At a parent width of 240, the button is 120 units wide with opacity 0.75. The source writer and the binary tree codec retain the declarations.

### Relative dimensions

NSS accepts pixels, percentages and `auto` for width, height, minimum dimensions and flex basis. Maximum dimensions also accept `none` to clear a constraint. The layout engine resolves percentages against the parent. An explicit `0px` is a zero length.

```css
VisualElement { flex-direction: column; }
#card { width: 50%; max-width: 140px; height: 25%; }
#card:hover { width: 0px; }
```

For a child named `card`, a 200 by 160 parent gives a 100 by 40 child. A 400 by 240 parent gives 140 by 60 because the maximum width limits the result.

## Styling

Hover, press and focus update control state without adding visual effects by default. Define the feedback in NSS. For example, `Button.action:hover { background-color: #345678; }` changes the hover background only on buttons with the `action` class. Set `focus-ring: visible` to enable a focus outline. Color transitions and text shadows are off by default.

Use `.nss` for new style sheets. The asset importer also recognizes the `.style` extension and expects NSS rules in those files. Convert legacy JSON rules to NSS before importing them. For example, `Button { opacity: 0.75; }` sets button opacity to 75%.

Place `@import` before the first rule in a file. Quoted paths and `url()` resolve relative to the importing sheet, including inside nested imports. Imported rules precede local rules at equal specificity. Cook tracks the source hashes and embeds the merged rules, so a published application does not need the imported files.

```css
@import "tokens.nss";
@import url("components/buttons.nss");
Label { color: rgba(255, 128, 0, 0.5); }
```

Use the file loader for imports. The text-only parser has no base path. Missing files, cycles and invalid declarations fail file loading and cooking. A diagnostic includes the sheet path or a line and column. Colors accept `#RGB`, `#RGBA`, six or eight hex digits, comma-separated `rgb()` and `rgba()`, and common names such as `white`, `black` and `transparent`.

Declare shared NSS variables on `:root`. A matching descendant can override them for its own subtree. Place the following rules in a referenced `.nss` file.

After changing a class or interaction state, call `UIDocumentInstance::UpdateLayout()` with the current viewport before drawing. The instance reuses the combined style sheet, resolves changed styles before layout and replaces the cascade when the document reloads.

```css
:root { --accent: #2288cc; }
.warning { --accent: #cc4422; }
Button { background-color: var(--accent, #808080); }
```

Buttons inside a container with class `warning` use red, and their siblings outside that container use blue. Within one element, specificity wins, followed by source order across the referenced sheets. A missing or cyclic reference uses the optional fallback, which may itself contain `var()`. Without a usable fallback the affected declaration is skipped. Canonical NSS output retains variable declarations and references.

Use `box-shadow` in an NSS rule or an NXML `style` attribute. This card casts a shadow 3 logical units down, reaching 5 units below the bottom edge. Pressing the card hides its shadow.

```css
:root { --card-shadow: rgba(0, 0, 0, 0.4); }
.card {
    background-color: #535353;
    corner-radius: 8;
    box-shadow: 0 3px 2px 0 var(--card-shadow);
}
.card:active { box-shadow: none; }
```

Specify horizontal offset, vertical offset, blur radius, spread and color in that order. Lengths accept numbers with or without `px`. Positive offsets move right and down. Blur and spread default to zero. To specify spread, include the blur radius first. Blur must be nonnegative. Negative spread shrinks the shadow. Colors can reference theme variables. Each element accepts one outer shadow. Use `none` to clear it.

You can also use `style-box-shadow="0 3px 2px #00000066"` or set `UIStyle::boxShadow` in C++. Shadows follow the background corners of ordinary controls and the geometry of a populated `Shape`. They draw behind content without changing layout or hit targets. Ancestor clipping still applies.

`UIStyleSheet` supports style patches that apply per state. Available state bits are `Hovered`, `Pressed`, `Focused`, `Disabled`, `Checked`, `Selected`, and `Invalid`.

A patch can override background color, foreground color, opacity, and similar properties. The input router maintains states during interaction, and elements also store `hovered`, `checked`, `selected`, and `invalid` flags.

Selectors are compound-aware: a rule can combine an element type, a name (`#id`), any number of classes, and pseudo states, and can chain compounds with a descendant (` `) or child (`>`) combinator. `*`, `:enabled`, `:inactive`, and `:root` are supported, and `:disabled` also matches the descendants of a disabled element. Specificity follows the CSS shape: ids outweigh classes and states, which outweigh element types. When a document declares several sheets, specificity decides across the whole stack and only equal specificity falls back to the later sheet.

Each element keeps two layers: the **authored** style and layout set by its builder or property setters, and the **resolved** style and layout produced by the sheets. Rules resolve from the authored layer every pass and write only the resolved output, so a rule that stops matching reverts to the authored value instead of sticking, and changing an ancestor recomputes its descendants. The resolved layer is what paint and layout read.

Properties that inherit are copied from the parent's resolved layer only when the child did not author them: colour, font face and size, font style, `text-align`, `white-space`, `text-overflow` and its position, `line-height`, `letter-spacing`, `word-spacing`, `paragraph-spacing`, `text-indent`, and `text-transform`.

When a control has its own focus treatment, `focus-ring: none` disables the framework-drawn outline; `focus-ring: visible` restores it.

`z-index` orders sibling elements: children paint in ascending order, and hit testing walks the same order in reverse, so the element painted on top is the one that receives the pointer.

## Input and focus

Use `tabindex` on focusable elements to set the Tab and Shift+Tab order. Positive values come first in ascending order. Ties and zero use tree order. Negative values skip sequential navigation while allowing direct focus. Hidden and disabled subtrees are skipped. For example, `<ui:Button name="Apply" tabindex="1" />` comes before a button with the default index of zero. Use `focusable="false"` to exclude a control from keyboard focus.

`UIInputRouter` handles:

- `HitTest` for position-based hit testing
- `DispatchPointer` / `DispatchScroll` for pointer and wheel events
- `DispatchKey` / `DispatchTextInput` for keyboard and text input
- `Navigate` for directional focus navigation
- `CapturePointer` / `ReleasePointer` for pointer capture
- `Focus` / `ClearFocus` for focus management

Events build a parent path before dispatch, and elements manage subscriptions through `UIEventListenerHandle`.

`TextField` moves Left/Right by one UTF-8 character; without Shift, an existing selection collapses to the corresponding edge. Shift extends the selection. Hosts pass `clickCount` on pointer-down events: two selects a word and three selects the logical line. A wide character selects as one character rather than an entire unspaced CJK run. Window hosts count these presses using the system double-click timing and distance settings.

Clicking into a text field selects its value. Clicking again places the caret. Moving focus to another field ends the edit and clears the previous selection. Caret movement and selection changes repaint in the next retained frame.

In the Inspector, click the number beside X, Y or Z to type a value. Drag the axis letter horizontally to adjust just that component. The pointer wraps at the window edge so you can keep dragging. Hold Shift for finer changes and release the mouse button to stop.

On Windows, click the project search field in Launcher or the search field in the Editor's Icon Browser. With a Chinese Pinyin IME active, type `zhong`. The field previews the composition while the current search results stay in place. Select `中` to apply the search once, or cancel the composition to retain the previous query.

Windowed controls in Launcher, Editor and Game receive pointer, keyboard and text events through `UIWindowInput`. Tab and Shift+Tab move focus in either direction. A press, its release and the resulting click carry the same click count. On Windows the count uses the system double-click time and distance. Scroll handlers receive the modifier keys held when the wheel moved.

In a focused text field, use Ctrl+A to select all, Ctrl+C, Ctrl+X and Ctrl+V to copy, cut and paste, and Ctrl+Z to undo the last edit. Ctrl+Backspace and Ctrl+Delete remove a word. Text typed, pasted or committed by an IME follows the same character filter and UTF-8 byte limit. Each accepted replacement counts as one undo step. Committing or cancelling the edit ends its undo history. Masked fields block copying and cutting. Launcher, Editor and Game use `UIClipboardSystem::BindWindow` to connect the host clipboard on Windows.

Lists, trees and tables keep partially visible rows at both edges when scrolling. In nested views, the inner view uses the wheel first. At its limit, the parent can continue scrolling. Virtualized panels can use `BindVerticalScroll` to bind a panel-owned offset and `UIVisibleRows::Calculate` to obtain the visible and overscan intervals. Both intervals exclude the end index.

Use `UIInputRouter` to route input to a control tree. For sampled gestures, `PointerRouter` reports the actual press and release targets. Pass `PointerRouter::GetFocusManager()` to `KeyboardRouter` to send keys and committed text to the same focused control. A target listener can use `PreventDefault()` to reject an edit before it changes the buffer.

Set focus with `FocusManager::SetFocus` and move in tab order with `FocusNext` and `FocusPrevious`. After rebuilding the tree, call `PointerRouter::SetRoot` or, for standalone keyboard focus, `FocusManager::Validate`. Focus transfers to a unique control of the same type with the same stable identity. Controls without an identity use their nonempty name for matching.

`UITextInput` delivers composition updates, cancellations and committed text in order with key and pointer events for the focused window. Bind searches and other edits to `ValueChanged`. Only committed text changes the value. The platform's `GetCommittedText()` excludes the preview.

After painting a panel, Launcher, Editor and Game use the shared `UIImeBridge` positioning path. It reads the focused field's caret, applies the surface mapping and DPI scale, and supplies the screen position of the caret's top-left corner and the line height to `SetTextInputRect`. On Windows, candidate placement follows the caret in the receiving window's client area, including docked, floating and Play surfaces. The position stays stable while the caret blinks and clears when the field loses focus.

## Animation

`UIAnimationPlayer` uses a track model: `AddOpacityTrack` adds an opacity track for one element and returns a track handle; `Play`, `Stop`, and `Tick` drive time; `RemoveTrack` and `Clear` release tracks. It uses unscaled time by default.

Only opacity tracks exist today. A fuller property and curve animation system is planned; see the [Roadmap](../roadmap/index.md).

## Data binding and signals

- `UIDataContext` stores path-to-value mappings where the value is `bool`, `int64`, `double`, `string`, a color, or a 2D vector. `Set` raises change notifications and `Subscribe` subscribes by path.
- `UISignalBus` provides named signals: `Connect` subscribes and `Emit` broadcasts and returns the notification count.

Together they decouple UI from gameplay logic: the UI never holds script objects directly, and scripts never have to walk the element tree.

## Localization

`UILocalizationTable` is at schema version `1` and carries a locale plus a fallback locale. Lookup prefers the current locale and falls back when a key is missing.

## Native DockArea surfaces

In the Windows editor each workspace `DockArea` owns a native `WS_CHILD` window and an independent swapchain. The area's tab strip and selected pane render into that child surface, while the main window paints only the fixed chrome, separators and workspace background. Child surfaces are positioned from the dock rectangles in the parent client area and resize with splitter drags, docking changes and DPI changes. Input is registered per child window, converted from child pixels to host logical points, and then routed through the dock tree.

Parent-rendered menus and popups cannot overlap child HWNDs. The main menu therefore renders into an owned, borderless top-level popup window with its own swapchain: it is positioned from the panel's host rectangle, captures the pointer while open, and dismisses on an outside click or Escape while the workspace children stay visible. A dismissed popup only hides; its window and swapchain are kept and reused on the next opening instead of being rebuilt. Fixed top/bottom areas (menu bar, toolbar, status bar) stay in the parent; the main menu is the first dropdown on this layer, and other dropdowns, context menus and tooltips can move to it without changing the contract. Each native child surface is clipped to its DockArea parent while it is positioned, so a stale or oversized dock rectangle cannot paint over the fixed chrome. A maximized pane still hides the workspace children for that frame. Other platforms keep the single-window composition path.

## Render modes

`UICanvasComponent` provides three render modes:

| Mode | Notes |
| --- | --- |
| `ScreenOverlay` | Screen overlay without scene depth |
| `ScreenCamera` | Bound to a camera and able to participate in depth testing |
| `World` | World-space rendering |

World-space rendering has three path values: `Auto` (choose automatically), `Direct` (draw straight to the target), and `RenderTarget` (render to a texture first). Use `RenderTarget` when other materials need to sample the result.

Other rendering-related properties:

| Property | Notes |
| --- | --- |
| `sortOrder` / `sortLayer` | Sort order and layer |
| `cameraId` | Associated camera |
| `referenceResolution` | Reference resolution |
| `dpiScaleMode` | `ConstantPixelSize` / `ScaleWithScreenSize` / `ConstantPhysicalSize` |
| `dpiMatch` | Blend factor for the scaling mode |
| `pixelsPerUnit` | World-space pixel density |
| `depthTest` / `depthWrite` | Depth test and write |
| `alwaysOnTop` | Draw on top |
| `worldSize` | World-space size |
| `updatePolicy` | `EveryFrame` / `OnDemand` / `Manual` |

`updatePolicy` decides how often the document instance updates: every frame, on demand, or manually triggered. A static interface set to `OnDemand` avoids rebuilding layout and geometry every frame.

## Vector shapes

`UIVectorPath` records move, line, quadratic, cubic and close commands. `Painter2D::Render` flattens curves and tessellates the path into the draw snapshot. `VectorImage` is a retained element that paints a path authored in a view box, mapped onto its layout rect. Fill uses ear clipping per closed contour; stroke is a round-joined and round-capped band. Holes, SVG file import and cross-contour even-odd/non-zero bridging are not implemented yet.

`VectorImage`, `Mask` and `RectMask2D` are registered NXML types, so a document can use `<ui:VectorImage>`, `<ui:Mask>` and `<ui:RectMask2D>` directly. `VectorImage` stores its geometry as an SVG path string: `M`/`L`/`H`/`V`/`Q`/`T`/`C`/`S`/`A`/`Z`, absolute or relative, with implicit repeated coordinate sets (a pair after `M` continues as `L`). Arcs are converted to cubic Beziers at parse time; the writer emits the canonical absolute `M`/`L`/`Q`/`C`/`Z` form. `fill-color`/`stroke-color` accept `#RRGGBB[AA]` or `r,g,b[,a]`, plus `stroke-width`, `fill-rule`, `view-box-width`, `view-box-height` and `tolerance`. `scale-mode` selects how the view box maps into the rect: `Contain` (the default, keeping aspect ratio), `Stretch` (per-axis) or `Cover` (fill and crop to the rect). The C++ setters keep the text and parsed forms in sync, and an invalid path or colour leaves the previous geometry in place with a warning. `Mask` exposes `show-mask-graphic`, `inverted`, `mask-type` (`Sdf` or `ImageAlpha`) and `mask-image` (the template texture id); `RectMask2D` exposes `padding-left/top/right/bottom`, `corner-radius-top-left/top-right/bottom-right/bottom-left` and `softness`.

## Curve and gradient fields

`CurveField` shows a one-channel curve preview on the popup curve-editor background and reports activation through `OnOpenEditor`; the host opens the Curve Editor window (`CurveEditorWindow`, a dockable editor panel) bound to the property. `CurveEditor` is the interactive graph behind both: dragging a key moves it (clamped by its neighbours), dragging a selected key's tangent handle sets the slope (linked unless the host disables it), a double-click adds a key on the curve, Alt-click removes one, the wheel zooms, dragging empty space pans, and optional snap steps round key positions. The window adds preset curves (Linear, Ease In/Out/In-Out, Constant, Sine), pre/post wrap mode selectors, a snap toggle and numeric fields for the selected key (time, value, tangents, weights, weighted mode), reporting every edit through its changed callback so the host commits through the property system. `GradientField` paints the evaluated gradient as a dense sample bar (with linear-to-gamma conversion when the property is linear) and reports activation with the click anchor through `OnOpenEditor`, which the host uses to open the gradient editor popup. All three are factory-registered element types built from C++ options by their hosts, like `EnumField` and `ColorField`.

## Numeric, vector and tag/layer fields

`FloatField`, `IntegerField`, `DoubleField`, `LongField`, `UnsignedIntegerField` and `UnsignedLongField` are text fields in one exact numeric type: expressions evaluate through the shared parser, results clamp to the options' range, edits report through `OnValueChanged` with the typed value, and the buffer reformats to canonical spelling when focus leaves. `Vector2Field`, `Vector3Field`, `Vector4Field`, `Vector2IntField`, `Vector3IntField`, `RectField` and `RectIntField` hold one numeric editor per component with the axis letter drawn in the field's leading cell (`PropertyField::SetAxis`), and report the whole value plus the edited component index, so hosts commit with the same component mask as hand-built rows. `TagField` and `LayerField` are dropdowns over the project's tags and layer names (a current value missing from the list still displays), and `LayerMaskField` is the mask dropdown with Nothing/Everything shortcuts and one checked row per layer, reporting the new mask and the single changed bit. `ListViewElement` wraps the virtualised list controller as a retained element: only rows inside the scroll window are built, clicking selects, Ctrl-click toggles, Shift-click extends a range, and arrow keys move the active row when keyboard navigation is enabled.

## Toolbar extras and editor fields

`ToolbarSpacer` is fixed-width empty space, `ToolbarBreadcrumbs` is a push/pop segment trail whose segments report their index, and `ToolbarPopupSearchField` adds a filter-menu button beside the search text. `Box`, `RadioButton` and `PopupField` are the container, single-radio and index-reporting forms of elements that already existed. `CursorField`, `FontField` and the loadable-id fields are dropdowns reporting an index or id; `FontDefinitionField` pairs a font dropdown with a size field, `RatioField` keeps width/height locked to a ratio, `AnimationIterationCountField` pairs a count with an infinite toggle, and `BackgroundField` previews a none/colour/texture background behind a mode dropdown. The style fields cover USS-style values: `AngleField` (degrees stored, unit dropdown for display), `LengthField` (px or %), `TimeValueField` (seconds or milliseconds), `EnumToggleField` (enum as button strip), and the `ScaleField`/`RotateField`/`TranslateField` composites over vector and length editors. `NodeCanvasElement` wraps the node graph controller as a retained element, and `MultiColumnTreeView` adds a clickable column header and per-row column cells over the tree controller.

## Immediate-mode surface

`NLS::IMGUI::GUI` draws directly into a `UIDrawSnapshot` from an explicit rect, style and the current `Event` (the snapshot is explicit because the host owns the draw stream): Box, Label, Button, RepeatButton, Toggle, TextField, PasswordField (bullet-masked, real text stays in the editor), TextArea (multiline with line-aware caret movement), Horizontal/Vertical sliders and scrollbars (value-returning, thumb dragged or track-clicked), SelectionGrid and Toolbar (index-returning toggle grids), ProgressBar, draggable `Window` with `DragWindow` handles, and `Tooltip` reporting the hovered control's tooltip text this pass. `GUILayout` mirrors the subset over the layout cache (groups, Space/FlexibleSpace, controls, and `BeginScrollView`/`EndScrollView` with wheel scrolling and clipping).

## Masks

`Mask` opens a stencil scope for its children; `showMaskGraphic` controls whether its own background paints inside the mask. With `mask-type` set to `ImageAlpha`, the stencil is written from the `mask-image` texture's alpha instead of the rounded-rectangle shape: texels below half alpha are discarded during the write, so only the image's opaque region masks the children. `RectMask2D` clips children to an inset rectangle and records corner-radii and softness for the SDF form. Both controls express the same snapshot contract: `UIDrawSnapshot::maskLayers` holds the shapes, `maskStacks` holds the interned active combinations, and every batch and text run stores a `maskStackIndex`. The shaper copies the owning text run's stack onto its glyph batches, so deferred text stays inside the mask. Parallel subtree snapshots merge their layers and stacks without changing the scope of any batch.

The overlay pass consumes both forms. The innermost `Rect` layer becomes a rounded-rectangle signed-distance field in the fragment shader. `Stencil` layers drive three pipeline variants: a clear that zeroes the stencil inside a top-level mask, a write that increments the parent reference inside the mask shape, and a test that keeps content whose stencil is at least the mask's depth (or below it for an inverted mask, which keeps the area inside the mask rect but outside the rounded shape). The depth-stencil attachment is cleared once when the UI pass begins and loaded by the effect-layer and composite passes, so masks survive the offscreen effect split. When a host renders the overlay without a depth-stencil attachment, stencil layers fall back to rectangular clipping.

## Document reload

`UIDocumentInstance::Reload` rebuilds the element tree and preserves compatible per-node state keyed by `nodeGuid`. Reload increments the generation, which invalidates element handles held by scripts, matching the native object hot reload semantics. Never cache element handles across a reload.

## Script access

Scripts reach the UI through `UICanvasComponent`: `GetElementHandle(name)` resolves a handle from a name, after which text, values, checked state, and focus can be read and written. Lua never holds 64-bit handles directly; name-based access resolves them internally.

## Preview in the editor

The editor provides a `UIDocumentDesigner` panel and a document design model for opening and editing UI documents inside the editor. See [UI Designer and Editor Extensions](designer.md).

## Current boundaries

- Animation covers opacity tracks only
- Word and character wrapping are implemented by `TextLayoutEngine`; rich-text markup is limited to coloured spans, and complex-script shaping is not implemented
- There is no cross-project theming or style reuse mechanism
- UI documents share asset identity, dependencies, and the Artifact pipeline with scenes and Prefabs; they keep their own XML source format and runtime node codec

## Next steps

- [UI Designer and Editor Extensions](designer.md) edits and extends the UI inside the editor.
- [Scripting API Reference](../scripting/api.md) lists the `UICanvasComponent` members.
