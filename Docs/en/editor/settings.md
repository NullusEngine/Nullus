# Editor and Project Settings

Settings live in three layers: the project file (startup options), project settings (version controlled with the project), and user settings (machine-local preferences).

## The three layers

| Layer | Location | Typical content | Committed |
| --- | --- | --- | --- |
| Project file | `<Project>/<Name>.nullus` | Resolution, graphics backend, thread mode, debug switches | Yes |
| Project settings | `<Project>/ProjectSettings/` | Tags and layers, project-level editor settings | Yes |
| User settings | `editor-settings.json` in the per-user state directory (Windows default `%APPDATA%/Nullus/`, override `NULLUS_EDITOR_STATE_DIR`) | Editor preferences (Preferences): theme, viewports, Console, rendering | No (outside project) |

`Edit > Preferences...` opens the Preferences panel (two panes, category tree, draggable splitter, toolbar search, apply-on-change with immediate persistence, header Reset to Defaults on modified pages). Splitter position, current page and search text persist in per-user EditorPrefs under `SettingsWindow_*` keys. Settings pages are auto-discovered from the `SettingsProvider` type Tag on each settings struct (`id|categoryPath|displayName|scope`); registration scans the reflection database and each struct provides its shared instance through a reflected `SingletonVariant` static function (no central factory table). Group IDs include `editor.general`, `editor.large-scene`, `editor.rendering`, `editor.runtime`, `editor.view`, `editor.debug-draw`, and `editor.scene-tools`. Draw Mode, Display and Size Mode are real reflected-enum dropdowns (legacy integer values remain compatible). A field whose value differs from its default shows a Reset button on its row (per-field restore), and search matches highlight the field label.

Scene View user settings include camera easing and acceleration controls, a 0.01–2.0 speed range, a 0.1–2.0 second easing duration, acceleration speed, a Shift speed modifier, dynamic clipping, and camera near/far planes. Existing version 2 settings are migrated when the editor loads them; custom camera speeds keep their relative position in the new range.

## Project file

`<Name>.nullus` uses a simple `key=value` text format written by the Launcher and read by the editor and game. Startup options cannot change while running.

```ini
gravity=-9.810000
executable_name=Game
x_resolution=1280
y_resolution=720
fullscreen=false
start_scene=
vsync=false
multi_sampling=true
samples=4
graphics_backend=DX12
dev_build=true
last_opened_scene=New Scene.scene
csharp_debugging=true
lua_panda_debugging=true
lua_panda_port=8818
stop_on_entry=false
enable_threaded_rendering=true
renderdoc_startup_capture_frames=0
```

| Key | Meaning |
| --- | --- |
| `gravity` | Global gravity acceleration |
| `executable_name` | Game executable name |
| `x_resolution` / `y_resolution` | Startup resolution |
| `fullscreen` | Fullscreen mode |
| `start_scene` | Startup scene; falls back to `last_opened_scene` when empty |
| `vsync` | Vertical synchronization, shared with the game runtime |
| `multi_sampling` / `samples` | Multisample toggle and sample count |
| `graphics_backend` | Preferred graphics backend |
| `dev_build` | Whether to run as a development build |
| `last_opened_scene` | Scene the editor opened last |
| `csharp_debugging` | Enables C# debugging support |
| `lua_panda_debugging` / `lua_panda_port` | LuaPanda toggle and port |
| `stop_on_entry` | Whether to pause at entry |
| `enable_threaded_rendering` | Threaded rendering toggle |
| `renderdoc_startup_capture_frames` | Frame number for an automatic startup capture; `0` disables it |

Missing keys keep their defaults. Code distinguishes an explicitly written value from an unmigrated legacy project through `has*` flags, so adding keys does not break existing projects.

## Project settings

`Edit > Project Settings...` opens the Project Settings window with a category sidebar (Player / Graphics / Debugging / Tags / Layers) and a whole-page Inspector on the right. Player, Graphics and Debugging are separate serialized settings objects (the former project-file keys: gravity, resolution, fullscreen, vsync, graphics backend, threaded rendering, debugging toggles) sharing the same discovery and rendering pipeline as user preferences. Project settings have a single source of truth in `ProjectSettings/editor-settings.json`: legacy project-file keys are migrated into it once and stripped from the project file; the Launcher and standalone Game read the JSON directly (falling back to the old INI keys only when the JSON is absent). Startup keys are marked `(restart)`. The Tags & Layers pages edit tag names and user layers 8-31, persisted to `ProjectSettings/tag-layer-settings.json`; `Untagged` and builtin layers 0-7 are fixed and duplicate tag names are rejected.

Project settings live under `ProjectSettings/` and are committed with the project. They currently cover:

- **Tags and layers**: the value source for a GameObject's `tag` and `layer`.
- **Project-level editor settings**: edit behavior that should match across a team.

Writes go through a serialized backend, and the setting objects are themselves serializable objects described by reflection.

## User settings

The `editor-settings.json` in the per-user state directory stores machine-local preferences grouped by setting object:

```json
{
  "objects": {
    "editor.large-scene": {
      "fields": {
        "enableHZBOcclusion": true
      }
    }
  }
}
```

Toggling a setting writes this file back immediately (apply-on-change, so crashes do not lose edits). This layer lives outside the project and is never committed. A few window-state values (splitter position, current page) live in the sibling `editor-prefs.json` (EditorPrefs).

## Rendering-related settings

- The HZB occlusion switch under `editor.large-scene` supports large-scene A/B validation; see [Visibility and Occlusion](../large-scenes/visibility-occlusion.md).
- The Scene View static cache is off by default so a benchmark cannot skip submission and inflate the frame rate when nothing changed.
- Candidate render paths and visibility strategies are exposed as options in project settings, with conservative defaults.

## Shortcut settings

`Edit > Shortcuts...` opens the Shortcut Manager (profile dropdown with Import/Export, dual-mode search by command name or binding prefix, full keyboard + mouse visualization with a four-state legend, category tree including Binding Conflicts and Main Menu, and a Command/Context/Type/Shortcut table). Binding conflicts offer Reassign / Create Conflict / Cancel after recording.

Shortcut configuration is stored per user as named profiles. Each profile is a single `<name>.shortcut` file under the mode directory `shortcuts/<mode>/` (mode from the `ShortcutManagement_ModeId` EditorPrefs key, default `default`); the file contains `id`, `parentId` and its own overrides, and the active profile is remembered in EditorPrefs. `Default` is the read-only empty profile: the first edit on it auto-creates a `Default copy` and switches to it. Profiles support parent inheritance (choose a Parent when creating/renaming): switching merges the ancestor chain and a child file only persists its own deltas; a profile with dependents cannot be deleted and cyclic parents are rejected; a missing parent on import degrades to no parent with a diagnostic. Drag any command's binding row onto a key or mouse button in the keyboard/mouse visualization to bind it (drag conflicts use the same Reassign/Create Conflict/Cancel flow). At runtime, when one activation matches several commands, a Binding Conflict window offers Perform (run once) or Rebind (clear the key from the other candidates, then run); continuous (Clutch) activations raise the same window on their rising edge but can only be rebound. Unresolved entries stored in a profile file are retained and surfaced at the top of the panel.

## Next steps

- [Project Layout and Command Line](../reference/layout-cli.md#project-file) for the full key list and directory conventions.
- [Build Options](../reference/build-options.md) for compile-time switches.
