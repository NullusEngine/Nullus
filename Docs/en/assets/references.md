# References, Artifacts, and Caches

The asset system answers three questions: who references what, which data the runtime reads, and when data can be rebuilt. This page covers all three.

## References

The engine has two reference kinds with the same shape but different meaning:

| Kind | Conditions | Use |
| --- | --- | --- |
| In-scene reference | Non-zero `fileID`, empty `guid`, `type = NonAssetType` | Points at an object in the same document |
| Asset reference | Non-zero `fileID`, valid asset `guid`, asset type | Points at a disk asset and its sub-assets |

`filePath` is only a hint. Resolution is by GUID plus sub-asset key, which makes renaming and moving files safe.

In a reflected C++ asset, declare a `Core::AssetReference` field with `PROPERTY()`.
The compiler discovers these fields in nested reflected objects and arrays.
An existing string field can use `PROPERTY(::NLS::meta::AssetReference())` for a
GUID or an asset path followed by an optional `#subAssetKey`. A path reference
tracks its `.meta` GUID mapping so a change in identity invalidates the consumer.

Lifecycle ownership uses a separate `$owned` relationship: a scene owns GameObjects and a GameObject owns components. Do not express ownership with an asset reference.

## Artifact manifest

Every imported source asset produces a manifest:

| Field | Notes |
| --- | --- |
| `sourceAssetId` | Source asset ID |
| `importerId` / `importerVersion` | Importer and version that produced the artifacts |
| `targetPlatform` | Platform the artifacts target |
| `primarySubAssetKey` | Primary artifact key |
| `subAssets` | Type, loader, path, content hash, and display name per artifact |
| `dependencies` | Dependency record list |

Artifact types cover `Model`, `Mesh`, `Material`, `Texture`, `Skeleton`, `Skin`, `AnimationClip`, `MorphTarget`, `Prefab`, `Scene`, `Shader`, `Audio`, `UIDocument`, `UIStyleSheet`, `Font`, and `LocalizationTable`.

When you import a mono or stereo WAV, MP3, or OGG file, the audio artifact stores 2,048 pairs of peaks per channel alongside the encoded stream. Each pair contains the maximum followed by the minimum. Older clips still play. Reimport them to generate peaks. Player builds retain only the encoded audio.

When you browse imported audio in the Project grid, the editor reads the peaks separately and draws a preview at the current display scale. On Windows, Direct3D 12 draws the waveform and reads it back asynchronously. Previews of older clips without peaks require the source audio until you reimport them.

## Dependency kinds

Dependency records are expressed as a kind plus a value, covering:

- Source file hash, source asset GUID, and path-to-GUID mapping
- Importer version, postprocessor version, and build target
- Runtime asset references by GUID and sub-asset key or local file ID
- Build artifact inputs pinned by GUID, sub-asset key, and content hash
- Raw package files
- Prefab base, nested Prefab, Prefab override target, and Prefab validation
- Runtime component capability

A compiler that embeds data from a dependency records the hash of the artifact
it read. The runtime manifest follows runtime reference records to include the
required sub-assets. The same asset can appear in both roles.

Each sub-asset also records its own artifact dependencies. For example, a Sprite
can depend on the Texture generated from the same source; a resource pack includes
that Texture and retains the Sprite-to-Texture edge. Older ArtifactDB records
without sub-asset dependency metadata are rebuilt during the next import or Cook;
the source assets and GUIDs do not need to change.

## What triggers a reimport

An artifact becomes stale when:

- The source file content hash changes
- The importer or postprocessor version changes
- Import settings change
- The build target changes
- A referenced asset GUID or Prefab base changes
- Runtime component capability is no longer satisfied

The editor reimports only the affected portion. The dependency chain is resolved through manifests rather than by scanning the whole project.

## Runtime loading

The runtime never parses source files; it loads artifacts through `AssetLoadService`. The service resolves GUID/sub-asset references from the runtime manifest, validates the native container identity/schema/dependency hash, and then dispatches the typed artifact codec. Loading passes an authorization check: only artifact paths registered as runtime-authorized can be read by the game process, and unauthorized paths are rejected and logged.

Concurrent requests for the same resource share its construction. If a request
is already in progress, a background job or a thread that disallows synchronous
waits receives `AsyncUnavailable` and can retry after completion. Cycles between
loaders report `DependencyCycle`. Textures also support asynchronous preparation
and cancellation; resource creation runs on the texture manager's owner thread.

Loading is instrumented, so type, duration, and hit behavior per load can be collected to find startup bottlenecks.

## Caches

Rebuildable intermediate data lives under the project's `Library/` directory:

| Content | Notes |
| --- | --- |
| Artifacts and indexes | Import results and the asset database |
| Thumbnails | Editor preview cache |
| IDE workspace | Project files generated for debuggers and editors |
| `Library/ScriptApi/ScriptApi.json` | Merged scripting API manifest |

`Library/` can be deleted and regenerated, so it is not committed. Only the project file, `Assets/`, and `ProjectSettings/` need to be preserved long term.

## Next steps

- [Reflection and Serialization](../architecture/reflection-serialization.md) for the full object graph and reference rules.
- [Game Runtime and Asset Manifests](../platform-build/runtime.md) for how the runtime consumes these artifacts.
