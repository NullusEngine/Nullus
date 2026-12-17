# Distance Fields

The first distance-field implementation supports static triangle meshes, rigid transforms, Mesh Distance Fields, Global Distance Fields, and Scene View diagnostics on Windows DX12. Particle collision, distance-field shadows/AO, skeletal deformation, Morph Targets, material vertex displacement, and terrain are not integrated.

## Enable and import

Generation is off by default. To enable it for models that inherit project settings, add this line to the project’s `.nullus` file.

```ini
generate_mesh_distance_fields=true
```

Source-adjacent `.meta` settings control model import:

| Setting | Default | Meaning |
| --- | --- | --- |
| `DISTANCE_FIELD_GENERATION` | `inherit` | Inherit the project, force `enabled`, or force `disabled` |
| `DISTANCE_FIELD_RESOLUTION_SCALE` | `1` | Resolution scale from `0.125` to `4` |
| `DISTANCE_FIELD_TWO_SIDED` | `false` | Surface distance for open thin geometry without a negative interior |

For imported models, open **Options** (…) on the Scene View toolbar and choose **Build Fields**. This builds missing or outdated fields for eligible models in the current scene. Switching draw modes does not start a build. Use **Background Tasks** to check progress or cancel.

**Build Fields** reads published LOD0 geometry without reimporting materials, textures, rendering LODs or Prefabs. Legacy assets migrate their build metadata once. Unapplied import settings remain pending.

Editor and command-line Cook share the CPU build service. Opaque and Masked triangles participate fully; Transparent triangles are excluded. Open/nonmanifold geometry reports diagnostics. Failed, cancelled or superseded work preserves valid published artifacts.

`MeshDistanceFieldSource` records geometry digests, logical groups and participation rules. Logical coarse fields become usable before detail work; single-section joint fields share their computation. Interactive import commits geometry and its mandatory mip together, then queues detail completion. `Library/DistanceFieldCache` stores each mip by builder version, geometry, effective settings and backend. A bounded process cache reuses acceleration structures; unchanged builds perform no distance queries.

The offline kernel uses an available Embree 4 SDK, otherwise its built-in SAH BVH. Configure `NLS_EMBREE_ROOT` with `include`, `lib`, and `bin`; the standard Windows SDK also needs oneTBB's `tbb12.dll` and `tbb12.lib`. Runtime manifests deploy build-tool dependencies and licenses. Set `NLS_EMBREE_NEEDS_TBB=OFF` for an internal-tasking SDK. Persistent workers, bounded point queries, exact sign early termination and shared brick-boundary samples preserve the distance quality contract. All three mips remain independently computed.

MeshRenderer's **Affect Distance Field** controls participation. **Mostly Static Distance Field** selects the static cache; movement, mesh changes, and disabling still invalidate pages covering old bounds.

## Storage and runtime

Model fields use software indirection, physical `8³` bricks, and seven valid intervals per axis. Three mips are built separately with R8 UNORM and per-mip decode ranges; positive and negative saturated regions have distinct constant markers. The main artifact contains metadata and the lowest mip, while two higher mips load independently. Publication commits mesh and field payloads together, and runtime packages include those dependencies.

Material sections of one logical mesh share field generation. Complete, identically transformed section instances can share the union field; individually moving, disabling, or deleting sections makes remaining instances use their own fields.

Devices share a model atlas and a global physical-page pool, each budgeted at 128 MiB. Model upload is limited to 8 MiB per frame using DX12-aligned byte accounting. Lowest mips take priority; budget pressure degrades residency or reports allocation failure. Each view owns its page table and clipmaps, separating Scene, Game, and previews.

The global field uses four clipmaps with radii 16, 64, 256, and 1024 scene units, each with 20³ pages and 140³ valid intervals. It prefers R16F when the required UAV operations exist, otherwise uses R32F with fewer pages. Paging, binning, allocation, and composition execute on the graphics queue. Stationary views without resource changes do not recompose clean pages; invalid fine pages may fall back to valid coarser levels.

Nonuniform scale and mirroring use a conservative distance bound based on the minimum singular value. Singular/nonfinite transforms are excluded. Vulkan and Metal currently report distance fields as unsupported.

## Debugging and sampling

On Windows DX12, open the **Draw Modes** dropdown in Scene View and choose a preview under **Distance Fields**.

- **Mesh Distance Field** shows the distance field surfaces of individual models.
- **Global Distance Field** shows the surface of the combined global field.

The preview replaces scene materials with shaded surfaces against a dark background. If the view reports missing data, check generation settings and **Affect Distance Field** on the instances, then run **Build Fields**.

Choose **Shaded** to restore materials. Distance field modes apply only to Scene View in the current session. The view can reuse the rendered image while the camera, scene, debug settings and field resources remain unchanged.

`DistanceFieldGpuResources` exposes GPU resources. `DistanceFieldSampling.hlsli` returns world-space distance, gradient, voxel scale, and validity; consumers must check validity.

## Validation

With the same 112 Sponza field objects at 1280×720 on an RTX 5070 Laptop GPU with the DX12 debug layer, the mean GPU time over 20 settled frames fell from 33.3 ms to 2.56 ms for mesh-field visualization. These timings cover distance-field GPU passes, not the full Editor frame. Stationary image reuse separately avoids repeated rendering. Surface silhouette intersection-over-union was 99.94% before versus after optimization.

Build `NullusUnitTests` and run it with `--gtest_filter="DistanceField*.*"`.
The suites cover builder accuracy, sparse data, volume uploads, reflection, scene updates, DX12 composition, Editor/Cook agreement, cache invalidation, failed publication retention, and `.npak` reads without loose artifacts.

Interactive checks include settings/reimport, view switching, object movement/deletion, camera scrolling, view close/reopen, and correct mouse ownership. Test targets do not establish a completed interactive or cross-platform acceptance run.
