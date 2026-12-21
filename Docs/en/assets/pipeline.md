# Asset Browser and Import

The content pipeline turns source files on disk into runtime data that is both usable and traceable back to its origin. The Asset Browser is the interface to that pipeline, and the asset database is its implementation.

## Asset layers

| Layer | Content | Location |
| --- | --- | --- |
| Source asset | Files and scripts provided by the user: models, textures, materials, scenes, Prefabs, C#/Lua scripts | `Assets/` |
| Import metadata | Identity, version, and import settings per source asset | Asset database |
| Artifact | Runtime data produced by import, carrying platform and encoder information | Content storage |
| Manifest | Describes which artifacts and dependencies one asset produced | Stored with the artifacts |

Source assets are identified by GUID rather than path, so moving or renaming a file keeps references intact. The path is only a hint and a display string.

Reflected C++ assets derive from `Core::Asset` and enter the asset type registry after their module's reflection is registered. A simple type can use the default descriptor. To provide a stable type ID and source extension, mark a no-argument static function returning `AssetTypeDescriptor`:

```cpp
STRUCT(InventoryAsset) : Core::Asset
{
    GENERATED_BODY()
    PROPERTY() int capacity = 32;

    FUNCTION(Tag("AssetTypeDescriptor"))
    static Core::AssetTypeDescriptor DescribeInventory()
    {
        Core::AssetTypeDescriptor descriptor;
        descriptor.stableId = "game.inventory:inventory";
        descriptor.sourceExtensions = {".inventory"};
        return descriptor;
    }
};
```

The type chooses the function name. `Tag` is general reflection metadata; put multiple labels in one property, for example `Tag("AssetTypeDescriptor", "Category=game")`. The default type ID is derived from the C++ type name and changes when the type is renamed, so published types should declare a fixed ID. Registration reads the static descriptor; loading or editing creates asset instances later.

Reflected asset-reference fields are collected while the compiler reads the
canonical asset definition. Scene and Prefab object graphs, material references,
and UI resource references publish the same dependency records in their
artifacts. Packaging computes the dependency closure from the cooked manifests.

Use `AssetDatabase::CreateAsset` with a registered source extension and matching object type. The editor registers the new source and runs its importer. A valid existing sidecar retains its GUID. For example, dropping a texture onto a renderer can create a native `.mat` source and assign its imported primary object (`material:main`). The editor and `NullusMaterialCompile` accept both native containers and supported text material definitions.

`ExtractAsset` verifies the selected sub-asset and imports its contents into an unused writable destination in the same catalog. The destination must accept the payload as source data. Publication adds the new primary object and removes the original sub-asset together. A failed import or commit preserves the original object and cleans up unchanged files created by the operation.

Material `.mat` source files are saved as asset definitions with a type, asset
identity, and schema version. `MaterialAsset` uses reflection for its version,
shader, parent, and parameter texture references; parameter variants, sparse overrides, and
samplers use material-specific encoding. The editor reads supported legacy
materials and saves them in the new definition format while preserving their
`.meta` identity. Imported model material subassets compile to the same
structured Material Artifact. At runtime the manifest resolves and decodes the
definition before constructing the material resource; source `.mat` files are
not needed in the published package.
Material definition schema 3 migrates texture references stored as strings in
older schemas into typed references when they are read.
Published materials resolve 2D textures and cubemaps through the runtime
Manifest. Cubemap artifacts contain six faces for each mip level and share
the loaded resource with other users of the same asset reference.
Saving an existing material to a new path creates a new GUID. Saving to a path
whose existing `.meta` identity conflicts with the material fails.
Use a Player template built with the same artifact metadata support as Cook.

Editor import and headless Cook use the same `AssetCompiler` and the same
`AssetTypeRegistry` capability declaration. A type is either compiled through
that shared path or is explicitly marked as an editor/build-only producer; the
Editor no longer maintains a second implementation for shared artifact types.

Input Actions and Input Profile assets use typed configuration fields. Supported
older input files remain readable, including the earlier schema 1 wrapper;
their compiled artifacts contain the configuration rather than a JSON string.
Input-specific validation and optional chord handling remain in the Input code.
Published Input and Physics resources are resolved from the runtime manifest
and artifact package, so their source files are not required in the player.
UI font and texture references require a valid asset GUID. Their path is used
for display and location. Runtime font data comes from the published artifact;
UI textures are loaded asynchronously by GUID and subasset identity, appear
when ready, and share the texture with other users of the same artifact.

## Asset Browser

The Asset Browser provides:

- Hierarchical browsing of folders, source assets, and generated sub-assets (expanding a model reveals its Prefab/mesh/material sub-assets, distinguished by a group background in grid view and indentation in list view, with the expanded state persisted)
- Name search and type categories
- A toolbar type filter, breadcrumb navigation, and a bottom-bar icon-size slider (16–96; 64 and below is the list view, and `Ctrl`+scroll zooms too); the content area has a draggable scrollbar and entries highlight on hover; a folder's right-click menu adds or removes it from Favorites, shown at the top of the folder tree and persisted; while searching, the toolbar bookmark button stores the current folder+query+type as a named filter under `Saved Searches` in the tree (click to apply, right-click to remove), also persisted
- A `+` toolbar button opens the create menu for folders, C#/Lua scripts, UI documents, particle systems, shaders, and materials; right-clicking an entry (or a folder in the tree) opens the same editor popup menu used elsewhere: open, preview, Create, Import New Asset, rename, Labels, Copy, Duplicate, Delete, Reimport, Favorites, Show in Explorer, and Properties; right-clicking empty space or a folder in the tree offers Create, Import New Asset, Paste, Refresh, and Show in Explorer; saved searches offer Rename and Remove
- Keyboard navigation: arrow keys, `Home`/`End`, and `PageUp`/`PageDown` move the selection, `Shift`+arrows extend it, `Enter` opens, `F2` or a slow second click on the selected entry's name renames it (a fast double-click still opens), `Esc` closes the menu, and `Ctrl+A` selects all; the toolbar `Lock` toggle stops the browser from following external selection changes, and the splitter between the folder tree and the content area can be dragged
- Type icons and asynchronous thumbnails; folder-tree rows (with folder icons) and grid entries use a flat style with hover/selection highlighting, and grid names are centered under the icon
- Drag and drop: drag the selected entries (a multi-selection moves together) onto a folder inside the browser to move them, holding `Ctrl` copies instead (folders: empty ones only), with the target folder highlighted (generated sub-assets cannot be moved between folders); drop operating-system files onto the panel to import them into the current folder; cross-panel drag: drag an entry (including generated sub-assets) onto the Scene View or Hierarchy and release to create the object (the Scene View shows a preview proxy while dragging); dropping onto an Inspector object-reference field assigns it after a per-type compatibility check (the field highlights while hovering; component properties, custom-editor fields, and header auxiliary fields are covered, the Material Editor's Shader and Parent fields, its texture sampler parameters, and the Sprite Editor's texture path also accept drops (the VFX editors currently expose no reference fields); a multi-selection also travels together across panels)
- Object reference pickers
- Preview in the Asset View panel

For example, drag `Assets/Prefabs/Cube 3.prefab` onto the `Assets` row in the folder tree to move it to `Assets/Cube 3.prefab`. Hovering checks the destination. Releasing the mouse moves the Prefab and its `.meta` together, preserving the asset ID and preview. References by ID remain valid. A plain path stored in a string does not follow the move. Dropping back into the source folder is disabled even with `Ctrl`, and the cursor shows a prohibited symbol.

When you create a Prefab by dragging a scene object into a folder or move an existing Prefab, the grid updates as soon as the file operation succeeds. Existing thumbnails stay visible while the browser imports the changes.

On Windows, the pointer shows a dotted outline when moving an object and a plus sign when copying. Dragging a scene object into the Asset Browser to create and connect a Prefab shows a link arrow. A prohibited symbol indicates an invalid destination.

To import an external folder, open the destination in the Asset Browser and drag the folder from your file manager onto the panel. **Import Folder** copies the directory in the background and preserves relative paths such as `Bistro_v5_2/Textures`. The folder appears as a unit and the editor queues import for supported assets. A name collision adds a numeric suffix. Copied assets receive new IDs. Undo removes the imported folder if its contents are unchanged.

On Windows, a progress window opens while the editor scans the folder. It shows the number of files copied and the total, then the verification and publication stages, followed by the asset being imported. The copy count excludes `.meta` files. Only supported sources enter the asset import queue.

If you move a folder into `Assets` outside the editor, the editor needs permission to create `.meta` files in each directory. If the log reports `asset-meta-write-failed`, move the affected folder outside `Assets` and drag it back into a writable destination through the Asset Browser.

Thumbnails are generated per type: textures, material spheres, model previews, Prefab previews, and a generic icon. A generation failure records a reason and falls back to the type icon instead of leaving a blank entry.

Material spheres, meshes, models, Prefabs, cubemap spheres and audio waveforms have transparent thumbnail backgrounds. The grid, subasset group or selection color shows through the empty areas. For regular textures, the transparency import setting controls whether the preview uses the texture’s own alpha channel.

Material spheres and Prefabs use the engine’s default scene rendering path. The main model in an FBX or glTF file uses the Prefab preview. The preview camera uses separate lighting and omits the scene skybox, particles and debug overlays. Expand a model to see its mesh subassets rendered with a forward wire overlay and its materials on spheres. When a preview effect or its settings change, or a referenced shader is reimported, the browser refreshes affected visible items asynchronously. Offscreen items update on demand when they return to the viewport. A background job periodically checks built-in HLSL files and their includes.

A rendering module can own a `ScenePreviewEffectRegistration`. Use `ScenePreviewEffect.views` and `renderer` to select the preview kinds and rendering path. Use `configure` to set view options and `shaderSources` to return the built-in shader paths used by the effect. Call `Update` when settings change, encode all image-affecting values in `configuration` and increment `version` for algorithm changes. For example, deferred decals declared for `ScenePreviewKind::Prefab` leave material spheres and mesh wire overlays unchanged.

When you browse an imported FBX or glTF model in the grid, the editor loads the meshes and materials for its preview over multiple frames. You can preview the model without placing it in the scene. For large models, the type icon may appear first. The preview replaces it automatically when ready. Expand the model and scroll to its material subassets to see each material on a sphere.

A preview request is scheduled when a previewable object appears in the Project grid. Expand a model to request previews of its visible children. List rows prefer existing icons. Native asset producers can set `AssetObjectRecord::thumbnail` to a shared `AssetThumbnailComposedImage` with packed RGBA8 pixels for `AssetDatabase::CreateAsset` or `AssetDatabase::AddObjectToAsset`. A supplied image enters the browser cache after publication. Omitting it leaves preview generation to the browser.

## Import flow

On normal startup, the editor checks the shared compiler revision and reflection encoding version and reimports stale artifacts as needed. You can keep the existing `Library` directory. Running `Editor.exe --editor-prewarm-assets D:\Projects\MyGame\MyGame.nullus` **forces a reimport of all startup assets**, prints `Asset prewarm completed` and the import counts on success, then exits. Use this command only to rebuild artifacts.

### Publish cooked assets

When the editor imports an asset, it commits the asset and its imported dependencies together in the same `ArtifactDB`. If a source file or its `.meta` changes before commit, or the write fails, the database retains the previously committed records.

`NullusBuild` uses `ImportedAssetDB::SaveUpsertsIfUnchanged` to commit the source and target records written by a cook in one transaction in `Library/ArtifactDB`. For example, cooking a model with embedded textures publishes the model and newly generated textures together. Records for other platforms stay intact.

The cook checks the database revision and its inputs before commit. If it reports `cook-database-conflict`, wait for other writers to finish and retry. For `cook-stale-result`, save the source files, `.meta` files and dependencies before running the cook again. Both errors leave the last committed manifests in place.

Run `NullusBuild assets --project MyGame.nullus --filter Main.scene` to inspect published scene records for each platform. The platform and status counts cover the entire database. `--filter` limits only the source paths shown in the details.

### Read serialized artifacts

Keep `Assets/Engine/Shaders` in the Player template. The renderer loads installed engine HLSL through the `:Shaders/` alias, including `:Shaders/SwapchainOutput.hlsl`. Project shaders still require published artifacts. `--package-self-test` checks the content packages and startup references. Launch the Player and inspect a rendered frame to verify presentation.

Runtime manifest v1 uses a source GUID and a sub-asset key. Runtime manifest v2 uses a portable file name and a nonzero local ID. For example, `ObjectIdentifier::Packaged("levels/first", 1)` and `ObjectIdentifier::Packaged("levels/second", 1)` identify separate objects. A project path under `Assets/`, `Packages/` or `Library/` cannot serve as a packaged file name. Existing GUID references keep their paths as hints.

`RuntimeAssetDatabase` selects `PathNamePersistentManager` for v2. The manifest lists the storage hash and dependencies of each object. Each root has a `preloadData` list ending with the root itself. Asset packs select the same objects by reference. A missing dependency, duplicate identity, mismatched storage hash or incomplete preload list makes the manifest invalid.

Use `ReadSerializedFile` for a whole artifact or `SerializedFileFileStream::ReadPrefix` to inspect metadata without loading the payload. Version 2 keeps a 64-byte header and adds the type table, object index and external file list before the payload. Each object identifies its type and a byte range relative to the payload. `metadata.FindObject(localId)` returns its index entry. External file slots start at one. Slot zero refers to the current file.

For example, `stream.ReadObject(ArtifactType::Mesh, 1u, localId, maxBytes)` checks the file type, schema, index and requested object's checksum. It returns no value for a missing object or a range larger than `maxBytes`. Whole-file readers also check the payload hash. Version 1 files still load as unindexed payloads. Rewriting them produces a version 2 file.

New scene and prefab artifacts store their object index only in `SerializedFile`. Read the bytes for a file-local ID with `stream.ReadObject(ArtifactType::Prefab, 1u, localId)`, then decode them with `ObjectGraphBinaryCache::ReadRecord`. Full graph loads still accept legacy v3 graphs with inline indexes. Recooking an artifact or rebuilding a cache writes a v2 graph without an inline index. Existing artifacts remain usable.

The build collector can transfer a cooked selection with `BuildDependencyCollector::SerializeForPlayer`. It reads the stored bytes and checks each content hash. Scene and prefab roots use file-local ID 1. Other graph records get consecutive numbers and local references are remapped together. Each referenced file is listed in the serialized file's externals. Structured fields retain their binary layout and use the packaged file path for asset references. Native physics data, compressed texture blocks and encoded audio retain their payload bytes. Identical files use a single content-addressed storage location across pack selections.

New player builds write a v2 `Data/User/RuntimeAssetManifest.json`. The builder resolves the configured start scene during cooking. `Game.ini` stores `start_scene_file` and `start_scene_local_id`. Both scene and ECS startup require a matching published root. A missing or stale cooked scene stops packaging. Existing v1 packages continue to use `start_scene_asset` and `start_scene_subasset`.

Run the packaged executable with `--package-self-test` to verify mounted archives, startup references and serialized data without opening a game window. On Windows, ZIP inspection uses the system `tar.exe` to extract a temporary copy and runs the same package checks. The player template excludes `Assets/Engine/Library` and its generated shader cache.

In a v2 player, resource reads use the serialized type table. The host installs the runtime database and resource lifetime registry. `database.PlayerFiles()->Load<T>(reference, ownerToken, error)` requires this active publication and returns a resource handle. Passing a UI document reference to a texture load fails with a type error. Scene, ECS, UI and Sprite references resolve from the mounted content, including when the original project is unavailable. Sprite payloads with a packaged texture path use version 5. Development Sprite payloads remain readable.

Packaging transfers object references, reflected fields and overrides in scenes and prefabs. Particle programs retain only the active renderer’s material, texture and mesh references. Packaged programs use version 8 with file paths and local IDs. Source documents and version 7 development programs continue to use GUIDs. ECS uses sub-asset keys to distinguish meshes and materials from the same source and records the transferred files’ content hashes in the resource table.

Close the editor, set `play_mode_preload_references=true` in `<ProjectName>.nullus` at the project root, then reopen the project and enter Play. Before creating the sandbox, the editor reads scene references and their dependencies from a single published manifest, checks identities and content hashes, and binds references synchronously. A missing, stale or ambiguous reference stops Play and leaves the Edit scene intact. Fix the reference or reimport its source, then retry. The default is `false`, which defers resolution. Standalone players ignore this setting.

The ShaderLab importer compiles `.shader` files. The editor keeps `.hlsl` and `.glsl` files available as shader inputs and skips them as standalone ShaderLab assets during pre-import. A model preview can open the validated prefab graph while renderer resources are pending. Placing the model in a scene also checks mesh, material and texture artifacts. Reimport the model to repair missing dependencies. If startup validation finds a damaged generated material, it reimports the model and reuses valid external textures.

### Choose a project for editor imports

On Windows, the editor uses child Editor processes for native compilers that request isolation, including the model importer. Workers read the committed catalog and receive pending manifests from the current batch. Only the editor publishes changes after checking the source and metadata revisions. If the connection breaks, the editor retries once with a new worker. After two disconnections, the editor reports `assetdatabase-import-worker-crashed` and preserves the last successful artifact. A first import with no prior artifact leaves a default asset in the editor with the source GUID and no loadable product. Reimport the source to retry. Cancellation discards the worker without creating a default asset.

Set `NLS_IMPORT_WORKER_COUNT` to choose one to four processes. `NLS_IMPORT_WORKER_EXE` selects a matching Editor executable by absolute path. Set `NLS_MODEL_IMPORT_WORKER=0` to import in process. Other platforms use in-process imports. `NLS_ASSET_IMPORT_WORKERS` separately controls the number of parallel import tasks within a batch.

Move a source together with its `.meta` file whenever possible. During a full refresh, if a source moved alone, the catalog can recover the GUID and import settings from the old `.meta` when the source content matches one new file of the same extension in the same writable mount. The old GUID must agree with the previous catalog. Ambiguous copies receive separate identities. A targeted refresh does not search for orphaned metadata.

Editor batch imports classify the entire request before splitting it into groups of up to eight sources. Registered runtime code runs before postprocessed assets. Within each phase, the importer’s `getImportOrder` callback can override its default queue order without changing selection priority. A registration that declares loader and codec IDs must match a route on the asset type.

The editor checks the source catalog generation before classification and after each phase. If the catalog changed, it refreshes and reclassifies the request. Repeated changes stop the pass with `assetdatabase-import-snapshot-changed`. Retry once source changes have settled.

The editor, importer settings and `NullusMaterialCompile` share the persistent catalog in `Library/SourceAssetDB`. If the catalog cannot open, check the reported directory and its write permissions. A failed open leaves source metadata unchanged.

Use `AssetDatabase::RefreshSources(roots, paths)` to refresh only the physical files in `paths`. The result includes unchanged records from the catalog. Check `ok` before using `FindById` or `FindByPath`. An empty path list scans every mount. Moving a source together with its `.meta` preserves its GUID.

In editor C++ code, include `Assets/AssetDatabase.h` and use the functions on the main thread. `AssetDatabase::Initialize(roots)` selects the default project only after a successful refresh. To inspect a second project, pass its mounts explicitly to each call. An explicit empty list fails. Omitting the mounts selects the default project.

```cpp
using namespace NLS::Editor;
const auto roots = MakeProjectEditorAssetRoots(projectRoot);
if (AssetDatabase::Refresh(roots))
{
    const auto manifest = AssetDatabase::GetArtifactManifestForAssetPath("Assets/Textures/Icon.png", roots);
}
```

With an existing published texture, the lookup returns its manifest from the specified project. The default project's selection stays unchanged. Mount order, source and library paths, mount paths, read-only flags, identity namespaces and access mode distinguish databases. Runtime mode rejects editor imports.

Use the same mounts for `PrepareAssetImport`, `CommitPreparedAssetImport` and `AbortPreparedAssetImport`. Finish nested imports in reverse order. Only the outermost commit publishes. Prepare again after a failed flush. `Shutdown()` releases all projects and invalidates pending handles.

Pair each `StartAssetEditing(roots)` with `StopAssetEditing(roots)`. Nested edits queue each source once, retain forced reimports and publish only after the outermost stop. Pending previews are registered only after a successful commit. If another writer replaces the catalog during an edit, refresh and retry the affected imports.

Use `AssetDatabase::GetPublishedState(roots)` to retain a read-only view for background work. Pass `*view` to `AssetDatabase::GUIDToAssetPath(*view, guid)` or `AssetDatabase::LoadAllAssetsAtPath(*view, path)` after checking that `view` is valid. A later refresh can change the live path without changing the retained view. The view holds catalog and manifest data only. Check that an artifact file still exists before consuming it.

Call `AssetDatabase::Close(roots)` to release an inactive project. It returns `false` while an editing or publication batch is open. Finish that batch before closing the project. A new targeted refresh after closing starts with only the requested sources.

### Import objects on demand

Editor hosts can call `NLS::Editor::AssetDatabase::SetImportMode(NLS::Editor::AssetDatabase::ImportMode::OnDemand, roots)` before scheduling a project refresh. The setting belongs to those mounts. The default is `ImportMode::Eager`. In on-demand mode, preimport selects sources with live objects or resources. Reserving an instance ID alone does not load the asset. Explicit forced prewarming still processes the selected candidates.

With `using namespace NLS::Editor::AssetDatabase;`, call `LoadMainAssetAtPath("Assets/Icon.png", roots)` to import a missing or stale icon. Sub-asset, prefab and artifact-path lookups also resolve the source. Directory queries and reads through an immutable publication do not start imports. An open editing or publication batch exposes the last committed objects. After the batch closes, query again to resolve missing objects.

### Select an importer

Native compilers declare a `NLS::Core::RegisteredImporter` beside the compiler implementation. Include `Assets/ImporterRegistry.h` and call `ImporterRegistry::DeclareBuiltin` during module initialization. Once reflection is available, `ImporterRegistry::Instance()` checks the descriptor and the primary artifact route. A compiler for a type with multiple routes must identify its primary artifact. Use `RegisterImporter(entry, &error)` for an immediate registration with diagnostics.

Call `SelectImporter(descriptor, source)` with the source filename. Selection tries lower `selectionPriority` values first and preserves registration order for ties. The optional extension, prefix and suffix filters ignore case. A rejected `canImport` callback lets the next candidate run. A generic structured compiler is eligible only for descriptors with a generic serializer. A scripted importer uses priority `-1`. Conflicting scripted selectors are rejected. Scripted and plugin importers must run in process.

Use `getImportOrder` to change scheduling order without changing selection. Set `cacheable` to `false` to force the compiler to run. Platform-dependent importers include the requested build target in freshness checks. The manifest still identifies the output platform. For example, when the output key is `win64`, switching from DX12 to Vulkan invalidates the texture encoding selected for DX12.

Return references from `getHashOfImportedAssetDependencyHints` to track optional imported inputs. Supply a source path relative to the project for a dependency that may not have an artifact yet. The compiler records an available artifact's content hash or the source file hash when that artifact is absent. It merges the records with `CanonicalAssetResult::dependencies` and rejects unresolved inputs.

### Import a model or texture

Prerequisites: an open project and a source format listed in [Models, Meshes, and Textures](models-textures.md).

1. Select the destination in the Asset Browser and use `Show in explorer` to open its disk location, or open the project's `Assets/` directly.
2. Copy the model and its texture dependencies there, preserving relative directories used by the model. When copying from another project, copy source assets rather than its `Library/`.
3. Return to the editor and wait for watcher refresh and import. Read failure diagnostics in the Console; a large model's thumbnail can appear later than its asset entry.
4. Expand the model's generated Prefab/mesh/material sub-assets and drag the Prefab into the Hierarchy. Textures can be dragged onto compatible material reference fields.
5. Saving changes to the external source triggers incremental import. To force a rebuild, right-click the source asset and choose `Reimport`. Do not overwrite generated sub-assets as independent source files.

Expected result: the browser shows the source and applicable sub-assets, the model instance is selectable in the scene, and the Console has no import errors.

`Import Here...` and creating a scene from the Asset Browser are currently unavailable. Import by copying into `Assets/`; create folders, scripts, UI documents, particle systems, shaders, and materials through the toolbar `+` menu, and create and save scenes through `File`. Rename or move existing assets through editor operations and preserve their `.meta` identity data; moving only the source file can change reference identity.

```text
source file changes
  -> asset watcher marks it dirty
  -> importer runs with the asset's import settings
  -> artifacts are generated and a manifest is written
  -> the asset database publishes a new version
  -> the editor refreshes references and previews
```

Import settings are stored per asset. Changing them regenerates artifacts rather than modifying them in place.
The file watcher includes assets with a shared compiler in preimport, including
Input and Physics assets. A valid published artifact can be reused when its
inputs and dependencies have not changed.
If source files, import settings, or build dependencies change before commit,
the editor keeps the previous published artifact. Watcher-triggered preimport
replans and retries once; if conflicts continue, inspect the Console diagnostic
and retry.
For an asset in a read-only mount without a `.meta` file, the editor builds with
the mount's stable identity and default metadata without writing into the mount.
Independent distance-field builds also recheck their settings before publication;
legacy distance-field source migration additionally checks the model source.

Scene and Prefab source documents remain editable authoring files. Cook writes
their ObjectGraph payloads into `Scene`/`Prefab` artifacts, and packaged runtime
loads those artifacts through the runtime manifest. The player does not need
the loose Scene or Prefab source files. ECS Scene/Prefab uses its separate
WorldArchive codec under the same artifact and manifest contract.

The editor exposes a headless prewarm entry point to finish importing before a timing run or a release:

```powershell
Tools/Performance/Warm-NullusProjectAssets.ps1 -ProjectPath .\TestProject\TestProject.nullus
```

The script fully imports startup source assets and verifies available disk space. Its one-time migration cost is excluded from startup acceptance timing.

## Startup import, workers, and cache maintenance

At startup, the editor first scans project asset sources and shows the checked/total count. Changed assets are then imported synchronously by default with progress shown before the editor and its scene become usable, so a scene never opens with not-yet-imported objects. Set `NLS_STARTUP_IMPORT_BACKGROUND=1` to opt into the degraded background mode instead: the editor window opens while imports continue, assets become usable as they finish, entering Play still waits for the import to complete, and closing the editor cancels pending import work. Entering Play also waits for any pending C# script compilation to finish, instead of starting with a stale assembly.

Per-asset import failures never block startup. A failed source whose file and importer are unchanged is recorded as a negative-cache entry and is not retried until it changes; the Console reports it on every launch until then.

The editor checks startup assets against registered importers, including the importer for `.scene` files. When you edit a scene while the editor is closed, the editor reimports it at the next launch. The model importer publishes the model and its generated textures together. When a texture artifact changes, the editor reimports models that reference its old content hash before restoring the scene. You can keep the `Library` folder and existing Prefab instances.

The startup cache checks each source file, its `.meta` import settings, importer version, build target and dependency content. The editor rebuilds older versions of `Library/Editor/StartupAssetPreimport.stamp` as version 13 on the first launch. If another process changes ArtifactDB, the editor rechecks the manifests and reuses artifacts that are still valid.

The Project window displays thumbnails as you browse, hover, or scroll. Drag a model or Prefab into the Scene view to prepare a preview of that asset. Moving the pointer positions the preview. Leaving the view or cancelling the drag removes it. Dropping the preview keeps the same instance in the scene as one undoable creation. You can also drop before the preview is ready. The editor then completes placement through the asset creation workflow.

Edit-time drag-and-drop is asynchronous the same way: dropping a not-yet-imported model or prefab into the Hierarchy or Scene view schedules the import on a background job instead of blocking the UI, and the object appears (still as a single undoable creation) once the import commits. Drops whose artifacts are already current are created immediately; Undo/Redo of a completed drop never re-imports.

Set `NLS_ARTIFACT_CACHE_DIR` to a shared directory to reuse content-addressed artifacts across projects and machines: committed artifacts are copied into the cache, and later cooks that produce identical content copy them back instead of rewriting. Radiance HDR textures (`.hdr`) import to `RGBA16F` artifacts.

To reclaim space from artifacts that are no longer referenced by any manifest (for example after repeated reimports with different settings), run a dry-run first and then collect:

```powershell
Editor.exe .\TestProject --editor-collect-artifacts-gc-dry-run
Editor.exe .\TestProject --editor-collect-artifacts-gc
```

Collection only deletes files older than 24 hours (`NLS_ARTIFACT_GC_MIN_AGE_HOURS` overrides the age), so artifacts from a running editor are never collected underneath it. Per-import timing and outcomes are recorded in `Library/Editor/import-activity.jsonl`.

The legacy `.ui` extension is retired: UI documents use `.nxml`, and `.ui` source files are no longer planned for import.

## Import setting storage

Texture and static mesh import settings are stored as explicit, serializable snapshots:

- Textures: type, color space, alpha, mip, maximum size, resize policy, compression intent, and per-platform overrides.
- Static meshes: LOD group, minimum LOD, automatic LOD screen size, plus per-level source kind, screen size, and mesh data.

Defaults and their effects are in [Models, Meshes, and Textures](models-textures.md).

## Scripts and scene assets

C# and Lua scripts are assets in the same pipeline:

- Saving a C# script triggers an incremental build and, on success, a hot reload.
- The script manifest exposes serializable fields to the editor and to serialization.
- Scenes and Prefabs are assets that other assets can reference.

See [Scripting Overview](../scripting/overview.md).

## Editor script extensions

Project files under `Assets/**/Editor/**/*.cs` compile into a separate editor assembly that is only loaded in the editor process, where they can register custom Inspectors and tool windows. See [Editor Script Extensions](../architecture/editor-extensions.md).

## Next steps

- [Models, Meshes, and Textures](models-textures.md) covers concrete import settings and build behavior.
- [References, Artifacts, and Caches](references.md) covers dependency tracking and runtime data storage.
