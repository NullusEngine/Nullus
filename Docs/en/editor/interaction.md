# Viewport Controls and Shortcuts

This page covers Scene View navigation, transform gizmos, picking, undo, and playback control. Every shortcut can be rebound through `Edit > Shortcuts...`.

## Scene View navigation

The Scene View uses an editor camera that is independent of any `CameraComponent` in the scene. Moving it never modifies the game camera, and entering Play uses the scene camera for the Game View.

- Drag with the right mouse button to orbit.
- Use the scroll wheel to zoom; Scene View keeps the pointer under the zoom pivot.
- Use the middle mouse button to pan.
- Hold the right mouse button and use WASD/QE to fly; hold Shift for the speed modifier. While flying, the scroll wheel adjusts fly speed.
- Camera easing, acceleration, speed range, easing duration, acceleration speed, and speed modifier are stored in the Scene View user settings.
- Click the camera icon on the top toolbar to open `Scene Camera`. Adjust the field of view in perspective mode. Turn off `Dynamic Clipping` to edit the near and far planes. Camera Navigation controls easing, acceleration, the speed modifier, speed and its limits. Click `Reset` to restore editor camera defaults.
- Click the top toolbar's More button for display and selection commands. Open the arrow beside the draw mode sphere and choose `Wireframe` to see mesh edges. The menu groups modes by category and marks the active mode. Press Esc or click outside to close it.
- Click the sphere to switch between `Shaded` and the last debug mode, initially `Render Paths`. Selecting `Wireframe` or `Shaded Wireframe` preserves the last debug mode.
- Click the `Gizmos` icon to toggle all gizmos or its arrow to open settings. Enable `3D Icons` to adjust icon size. Enable `Fade Gizmos` to set the fade threshold. Higher values hide small, distant icons sooner.
- Search for `Camera` in `Gizmos`. Click the icon column to toggle the camera icon or the checkbox to toggle the camera guides. The checkbox beside `Built-in Components` changes only matching gizmos and preserves each icon setting.
- Choose a camera in `Cameras`. Use the magnifying glass to select it in the Inspector or the camera button to look through it. Scene View follows the camera pose and lens. Click `Exit Camera View` to restore the previous editor view. Entering 2D, removing the target camera or switching scenes also exits the view. A native touchpad swipe selects the nearest Orientation Gizmo axis; locked, 2D, modal, and active camera navigation states ignore the gesture.
- The `Cameras` overlay opens at the lower right (250×180 by default) when the scene contains a camera and `Camera View` is off. Choose a camera in its dropdown to keep previewing it while editing another object. Without a manual choice, the preview follows a selected camera or the first active scene camera. Hide or collapse the panel to stop preview rendering.

When a shot must be reproduced exactly, the editor accepts startup arguments that force the Scene View camera pose and step it forward for a fixed number of frames, which is useful for batch validation and regression comparison. See the [Editor command line](../reference/layout-cli.md#editor-command-line).

## Scene View overlays

In Scene View, press the backquote key (the default `Show Overlay Menu` shortcut) or click `...` on the Overlay Menu toolbar. Toggle a row to show or hide a tool. Hovering over a row highlights the tool in the viewport. Clear `Enable Overlays` to temporarily hide the user-controlled overlays. Turning it back on restores their individual visibility.

Press a panel header, a toolbar grip or a gap between controls to start dragging. The narrow outer strips mark empty toolbars. The longer blue targets just inside the left and right edges accept dynamic panels. The corner targets anchor a column at the top or bottom. A target brightens as the pointer enters it. A panel that cannot display its contents in a toolbar temporarily collapses to a button.

Over an existing overlay, move across its midpoint to insert before or after it. A line marks the insertion position. The two halves of the space between toolbar groups insert at the adjacent ends. Release in open space to float, or over the original placeholder to restore the starting position. A column releases its placeholder when you leave it. Press `Esc` to cancel anywhere.

Edge toolbars reserve space for the camera image. The top and bottom rows reduce its height. The left and right strips reduce its width. Moving the last tool out of a strip releases that space. Tools sharing a row or strip use its largest cross-axis size.

`Displace Window` controls the dynamic panels only. Dock `Cameras` in the right dynamic panel. With the option off, the panel overlaps the image. Turn it on and drag the inner divider to the left to narrow the image. Floating overlays and anchored columns leave the camera size unchanged.

The frame origin stays relative to the nearest viewport corner. For example, float `Cameras` near the lower right and widen the Scene View. The preview follows the right edge. If the view gets too small, the frame moves into view and returns to its offset when space becomes available.

The project stores positions in `UserSettings/scene-view-overlays.layout` and in overlay presets. Older layouts retain absolute positions until you move or resize a floating overlay.

- **Tool placement**. New layouts show the six transform tools in the `Tools` panel at the upper left. For an existing layout, drag the tools to the upper-left corner, then right-click the grip and choose `Panel`. Choose `Dock in Left Panel` for the vertical side strip. Click the first handle icon in the top toolbar to switch between `Center` and `Pivot`. Click the next icon to switch between `Local` and `Global`. The icon shows the current mode. The Rect tool locks the orientation.
- **Toolbar orientation**. Dock `Tools`, `Grid and Snap`, `Draw Modes` or `Overlay Menu` at the top or bottom for a horizontal strip, or on the outer left or right edge for a vertical strip. A toolbar dropped into an empty inner side panel starts in vertical toolbar mode. An occupied panel keeps its mode. Scroll along a short strip to reach the other buttons, including the catalog at the end of `Overlay Menu`. Floating or moving back to a corner restores the chosen layout. A panel-only overlay in a toolbar becomes a launcher. Click it to open the panel.
- **Built-in tools**. Expand `Built-in` to see the editor's tools. Use the group checkbox to show or hide them together. You can interact with the scene through the gaps between docked panels.
- **Toolbar scrolling**. When you narrow the Scene View, drag the scrollbar along the toolbar edge to reach clipped buttons. The two ends scroll independently. For example, dragging the right group's thumb to the left keeps the left group in place.
- **Dynamic panels**. Use the single arrow to switch between the expanded panel and the vertical toolbar. Use the double arrow to minimize or restore the panel. The arrow on a panel title folds or expands its contents. Drag the inner edge to adjust width, or a divider to distribute height. Enable `Displace Window` to reserve space beside the scene image.
- **Layout presets**. Enter a `Preset name`, click `Save`, then choose a preset from the dropdown to restore it. Names allow up to 64 ASCII letters, digits, spaces, hyphens, underscores and non-consecutive periods. An asterisk marks unsaved layout changes. Presets live in `UserSettings/OverlayPresets/`. Expanding a catalog group leaves the preset unchanged.
- **Cancel**. Press Esc to cancel a drag or resize, or dismiss a temporary menu.

## Grid and snapping

On the Scene View `Grid and Snap` toolbar, click an icon to toggle its function or the adjacent arrow to open its settings. Grid visibility is independent of snapping. Enabling grid snapping turns off incremental snapping and vice versa.

- **Grid Visual** lets you choose the normal axis in `Grid Plane`. For example, Y displays the XZ plane. The 2D view uses XY. Drag `Opacity` to adjust visibility. With an object selected, click `To Handle` to place the grid origin at the transform handle. Click `To Origin` to return to the world origin.
- **Grid Snapping** uses `Grid Size` for spacing. Movement along a world axis snaps to the grid. A handle angled away from the grid axes uses the move increment. Under `Align Selected`, click `All Axes` or one axis to align the selection immediately. If you select both a parent and its child, only the highest selected ancestor is aligned. Undo restores the whole selection in one step.
- **Increment Snapping** uses `Move`, `Rotate` and `Scale` to set steps relative to the start of a drag. Rotation is in degrees.

The chain buttons for `Grid Size` and `Move` work independently. When linked, editing X sets all three axes. Unlink to enter separate values. Open the three-dot menu in the upper right and choose `Reset` to restore the panel defaults. In `Grid Visual`, this resets only the plane and opacity.

For example, put the grid at the world origin and set `Grid Size` to 1 and `Move` to 0.25. Start at X = 0.1 and drag 0.6 units along world X. Grid snapping places the handle at X = 1. Increment snapping places it at X = 0.6.

## Transform gizmos

The toolbar exposes three transform modes, registered as `editor.icon.toolbar.move`, `editor.icon.toolbar.rotate`, and `editor.icon.toolbar.scale`:

| Mode | Effect |
| --- | --- |
| Move | Translate the selection |
| Rotate | Rotate the selection |
| Scale | Scale the selection |

Gizmo edits are written to the object's `TransformComponent` and recorded in the undo stack. Rotation is stored as a quaternion, so gimbal drift does not accumulate.

## Picking

- Click an object in the Scene View to select it.
- Picking uses hit proxies rather than reading back the rendered image, so selection is decoupled from render visibility.
- Clicking an entry in the Hierarchy updates the same selection state.

Picking and gizmos share one selection set, and the Inspector always shows the current selection.

## Undo and redo

| Command | Default binding |
| --- | --- |
| `edit.undo` | Ctrl+Z |
| `edit.redo` | Ctrl+Y, or Ctrl+Shift+Z |
| `edit.delete-selected-gameobject` | Delete the selection |
| `edit.delete-selected-gameobject-hierarchy` | Delete the selection and its hierarchy |

The undo service records operation names, which is why the `Edit` menu shows labels such as `Undo Move GameObject`. Undo covers scene object creation, deletion, and modification, Inspector field edits, Prefab overrides, and asset file operations.

## Playback control

| Command | Default binding |
| --- | --- |
| `editor.play` | F5 |
| `editor.stop` | Escape |

`editor.stop` is only available while running. Entering Play drives scripts through `Awake`, `OnEnable`, `Start`, and `Update`; stopping runs `OnDisable` and `OnDestroy`. Details are in [Lifecycle and Activation](../scene/lifecycle.md).

## Graphics debugging shortcuts

| Command | Default binding | Notes |
| --- | --- | --- |
| `debug.renderdoc.capture-next-frame` | F11 | Capture the next frame |
| `debug.renderdoc.open-latest-capture` | Ctrl+F11 | Open the most recent capture |

Both require RenderDoc to be available. Configuration and command line usage are in [Profiling and Graphics Debugging](../quality/profiling.md).

## Display toggles

Scene View helper drawing is controlled from its overlays: `View Options` toggles `Gizmos`, and the arrow beside it opens the gizmo list with `Bounds`, `Camera`, and `Light` icons and visibility. `Draw Modes` selects `Wireframe` or `Shaded Wireframe`. The same values appear in `Edit > Preferences > Editor > Debugging > Debug Draw`. These toggles affect the editor viewport only and do not change shipped rendering.

## Customizing shortcuts

`Edit > Shortcuts...` opens the shortcut panel, which is driven by the command registry:

- Every command has a stable ID, a display name, a category, and a context.
- You can set a binding, add alternate bindings, clear a binding, or mark a command as unassigned.
- Conflicts are validated on submit; duplicate global bindings are rejected.
- The profile is versioned and stored, with the default profile named `Default`.

## Next steps

- [Editor and Project Settings](settings.md) tunes viewport caching, rendering, and debug options.
- [Debugging and Testing](../quality/debugging.md) turns editor behavior into reproducible checks.
