# LOD and HLOD

LOD represents the same mesh at different detail levels; HLOD represents a group of objects with a proxy. Both trade detail for cost, differing in granularity.

## Static mesh LODs

Static mesh LODs are built during import and the runtime only selects a level:

| Stage | Work |
| --- | --- |
| Import | Generate per-level mesh data according to import settings and pack artifacts |
| Runtime | Select a level from view distance and screen size |

Key import fields:

| Field | Default | Notes |
| --- | --- | --- |
| `lodGroup` | `None` | LOD group preset |
| `minLOD` | `0` | Lowest level allowed |
| `autoComputeLODScreenSize` | `true` | Whether to derive per-level screen size thresholds |
| `maxLOD` | `0` | Highest level allowed, `0` means unlimited |
| `sourceModels` | One per LOD | Source kind, screen size, and mesh data per level |
| `generateHlodProxies` | `true` | Generate offline `hlod-proxy:` artifacts so `enableHLOD` reduces draws |

These fields surface as typed Inspector controls on the model importer (checkboxes for the booleans, spinners for `minLOD`/`maxLOD`), so the settings are editable without hand-editing `.meta`.

Source kind distinguishes `Imported`, `Authored`, and `Generated`. When levels come from a simplification flow, the triangle percentage and pixel error come from the LOD group preset.

Two schedules feed the target triangle counts:

- With auto-computed screen sizes the preset keeps the UE 4.26 percentage ladder (`lodPercentTriangles` chained per level).
- With authored screen thresholds the `pixelError` budget drives the target: a level that covers `s` of the viewport height can absorb `pixelError / (s * viewportHeight)` relative geometric error before the deviation is visible, and that error is inverted to a triangle ratio. The percentage ladder acts as a ceiling, so the error model only removes triangles and never adds detail.

Generated levels have two guards so real surfaces are not simplified into slivers:

- generation stops below `max(12, 5% of LOD0)` triangles;
- each level must simplify inside the error budget, otherwise it is dropped instead of falling back to index decimation.

The meshopt budget maps the preset pixel error onto a ladder from strict (0.3%) to relaxed (1%). Very regular geometry (flat plates, modular blocks) needs a wider allowance before meshopt will merge anything, so a single strict value would stop such assets from generating LODs at all. Trying strict first keeps detailed assets silhouette-accurate.

Level switches use dithered cross-fade: both levels draw during the transition and a complementary Bayer mask dissolves them per pixel, so there is no hard pop. Artist-authored (`Authored`) levels are exempt from the generation guards.

LOD group presets unify switching thresholds across meshes: every mesh in the group switches at the same distance, so neighboring objects do not pop at inconsistent rates.

## HLOD

The importer now generates `hlod-proxy:` mesh sub-assets offline, so `enableHLOD` reduces draws instead of only adding per-frame cost.

Import-time clustering is bottom-up and material-aware:

- static, non-skinned, non-animated mesh nodes are candidates; nodes with morph targets or alpha-blended materials are excluded because one merged proxy cannot reproduce them. A multi-primitive mesh contributes one candidate per primitive (keyed `node/<owner>:primitive/<i>`), so split primitives can still merge when they share a material;
- a node that accumulates at least two compatible children of the same material forms one proxy cluster and reports nothing upward, so clusters never nest;
- oversized clusters split along their widest world-space axis into spatially coherent chunks.

Each proxy mesh merges the children's geometry into the owner's local space, welds duplicate seam vertices, and simplifies with meshopt inside the configured relative error budget. A cluster that cannot simplify still keeps the merged geometry, because replacing N draws with one dense draw is a net win; a proxy that loses its silhouette is not.

The generated prefab places one inactive `__HLODProxy_*` GameObject per cluster under the owning node and records `clusterKey`, `children`, `proxySubAssetKey`, and the derived `activationScreenRelativeSize` under `largeSceneHLOD`. The runtime expands that metadata into an HLOD cluster keyed by the owning node, so suppression and editor inspectability behave as documented below.

The activation threshold is derived, not hardcoded: import solves `reduction * s * viewportHeight / 2 == pixelError` for the screen-relative size `s` at which the proxy's triangle loss stays inside the pixel budget. A proxy that dropped more detail therefore switches only farther away, and a tighter pixel budget pushes the switch farther still. Metadata written before this field existed falls back to a conservative default.

HLOD replaces a group of objects with a proxy at distance. Implementation requirements:

- Decisions stay view local and never write shared state.
- HLOD children selected in the editor must remain inspectable; being proxied must not remove them from manipulation.
- Transparent, order-dependent, skinned, and animated children do not participate in suppression until explicit proxy compatibility exists.

Those two rules define the usable range: static opaque subsets can enter early; the rest needs additional compatibility work. `GENERATE_HLOD_PROXIES` (default on) can disable offline generation for a model.

- Decisions stay view local and never write shared state.
- HLOD children selected in the editor must remain inspectable; being proxied must not remove them from manipulation.
- Transparent, order-dependent, skinned, and animated children do not participate in suppression until explicit proxy compatibility exists.

Those two rules define the usable range: static opaque subsets can enter early; the rest needs additional compatibility work.

## Relationship to visibility

The visibility pipeline narrows the candidate set first, and LOD/HLOD then decides which representation each candidate uses. The order cannot be inverted: doing LOD before culling spends work on objects that end up invisible.

## Relationship to residency

HLOD proxies and lower-level meshes are separate artifacts that participate in residency accounting and budgets. Confirm the budget model covers proxy meshes before introducing HLOD into a scene, otherwise distant views introduce a new load spike. See [Residency and Budgets](streaming.md).

## Validation focus

- LOD selection matches across serial, parallel, and full-scan modes
- No level thrashing while the camera moves quickly
- HLOD suppression never hides children the editor needs to manipulate
- Proxied objects are counted at the lower level in the residency system

## Next steps

- [Residency and Budgets](streaming.md) keeps streaming from introducing spikes.
- [Models, Meshes, and Textures](../assets/models-textures.md) covers the import-side LOD settings.
