# Models, Meshes, and Textures

This page covers the two most common asset kinds in the content pipeline: models (with meshes and LODs) and textures (with mips and compression). Both keep import settings separate from artifacts, so changing settings regenerates artifacts.

## Model import

Model import supports glTF, FBX, OBJ, and related formats. One import produces several sub-assets.

| Sub-asset type | Notes |
| --- | --- |
| `Mesh` | Mesh geometry |
| `Material` | Material asset converted from the model's material |
| `Texture` | Textures embedded in or referenced by the model |
| `Prefab` | Prefab generated from the scene hierarchy, marked generated read-only |

After import, the relationships between model, meshes, materials, and textures are recorded in the asset database and the artifact manifest, and resolved at runtime through asset IDs.

### Reading model sources

Keep the model and its external dependencies in the project with their relative paths intact. Text glTF and binary GLB use the same reader. Meshes, materials, skeletons and animations come from one document. Missing geometry buffers, invalid indices and malformed GLB chunks fail the import. Fix the source or dependency and reimport the model.

For FBX, choose Autodesk or Assimp. An explicitly selected reader reports an error when unavailable. Automatic selection tries Assimp when the Autodesk backend is unavailable. OBJ imports track material files and relative texture paths.

The editor prepares external textures before building the model. Reimport if the model or import settings change during that step. The project stores model indices and shared data chunks in `Library/ModelCache` with an 8 GiB default budget. The least recently used indices are evicted first. Distance fields exclude blended sections according to each instance’s imported material bindings.

Import the model before opening its animation preview. The animation workbench reads published skeleton, skin, mesh and clip artifacts. Reimport changed sources and reopen the preview to see the updated animation.

### Static meshes with multiple materials

Expand an imported FBX or glTF model in the Asset Browser to browse meshes by source geometry. Drag the model into a scene, select the original mesh node, and replace a material in the MeshRenderer's Materials array. A mesh with two material sections has one MeshFilter and one MeshRenderer. Each SubMesh specifies a triangle index range and a material slot. Sections follow source order, including repeated materials and empty slots. A renderer with one section always uses slot 0. With the Autodesk FBX reader, nodes sharing the same source mesh can use different materials. Each node keeps its own material bindings and references the same geometry.

The Assimp FBX reader groups static sections with unambiguous bindings on the same node. In files without animations, bones, cameras, or lights, it folds unbranched pivot chains into the corresponding node when translation, rotation, and scale can represent the combined transform. Skinned and morph meshes that require independent deformation streams keep separate primitive bindings. Enabling HLOD also generates proxy meshes.

## Material conversion

Materials carried by a model are converted into engine materials. The conversion maps the external description onto the StandardPBR parameter set, produces a `.mat` asset, and wires textures into the matching slots. The result is an independent asset that can be edited on its own.

## Static mesh LODs

Static meshes support multiple LOD levels. Import settings include:

| Field | Default | Meaning |
| --- | --- | --- |
| `lodGroup` | `None` | LOD group preset name |
| `minLOD` | `0` | Lowest level allowed at runtime |
| `autoComputeLODScreenSize` | `true` | Whether to derive per-level screen size thresholds |
| `sourceModels` | One per LOD | Source kind, screen size, and mesh data per level |

Each LOD source model carries a source kind: `Imported` (from the source file), `Authored` (built inside the engine), or `Generated` (produced by the simplification flow).

LOD group presets expose a name, a level count, a triangle percentage, and a pixel error. Sharing a preset keeps level transitions consistent across many meshes instead of each mesh tuning its own thresholds.

Mesh simplification happens during import. The runtime only selects a level; see [Graphics Backends and Large-Scene Features](../rendering/backends.md).

## Texture import settings

Windows builds with DirectXTex can import single 2D DDS textures in BC1 (DXT1), BC3 (DXT5) and BC5 (ATI2) UNORM formats. When dragging a model and its DDS textures into the Asset Browser, preserve the relative paths used by the model. The importer reads the highest resolution image and regenerates mips according to the texture settings. For BC5 normal maps, it reconstructs the positive Z component from X and Y. DDS arrays, volume textures and cubemaps are unsupported.

Defaults for the texture import snapshot:

| Field | Default | Notes |
| --- | --- | --- |
| `textureType` | `default` | Semantic type |
| `srgbTexture` | `true` | Whether this is a color texture |
| `alphaIsTransparency` | `false` | Whether alpha means transparency |
| `mipmapEnabled` | `true` | Whether to generate mips |
| `maxTextureSize` | `2048` | Maximum edge length |
| `resizePolicy` | `keep` | Resize policy |
| `compressionIntent` | `quick` | BC7 speed preset; set `default` for the higher-quality mode |
| `explicitFormat` | empty | Explicit format override |
| `platformOverrides` | empty | Per-platform overrides |

Color textures and linear data textures must not be mixed up: color textures use an sRGB view, while data textures such as normals and occlusion should disable sRGB, otherwise results skew bright or washed out.

A platform override entry can set maximum size, format, compression quality, resize policy, and mip generation independently, which is how you lower the specification for a specific platform without touching the source settings.

## Mips and compression

The offline artifacts currently support RGBA8, RGBA16F, BC1, BC3, BC5, and BC7:

- The Windows editor's `directxtex-bc` encoder has unit-level coverage for BC1, BC3, BC5, and BC7 artifact payloads.
- Artifacts preserve target platform, build identity, encoder ID and version, array layers, and cube face ordering metadata.
- Loading a compressed artifact at runtime requires backend format capability. Missing capability fails closed and logs an unsupported compressed texture artifact warning instead of silently degrading.

When importing a 2D texture, the editor saves a 16 × 16 file icon before platform compression. In list view, the Project window reads this icon in the background. In grid view, the icon can appear while the full preview is loading. For example, switch from the list to the grid after importing a PNG to see the larger preview replace its icon. If the imported artifact is older or its icon fails verification, the window uses the type icon. Reimport the texture to rebuild the file icon.

Editor extensions can call `AssetThumbnailService::GetMiniThumbnail(request)` on the editor thread for a resident 2D texture. A 301 × 159 texture returns its original view even if the request specifies 16 pixels. The result keeps that version alive until released. If the texture is unavailable, the call returns the type icon without queuing a full preview. Release the result before shutting down the texture manager.

On Windows with Direct3D 12, the Project window uses GPU filtering to resize large source images for static previews of 64 to 128 pixels. Decoding and PNG encoding run on workers. While the GPU copies the image back, the Project window can continue to process input. If all readback slots are in use, the editor keeps the rendered image and retries the copy. Images that already fit the requested size and matching mip levels skip the resize.

Expand a sprite texture in the Project window to see a separate preview for each sprite. The preview keeps the original frame and transparent padding. At a requested size of 128 pixels, a 41 × 27 sprite appears as 82 × 54 pixels. If a sprite record is missing or belongs to another source, reimport the texture to restore its preview.

For an imported 2D image decoded as RGBA8, the texture artifact also contains a 16 × 16 file icon sampled before compression. The icon can be read independently of the texture mip data. Reimport older images to add it. The Player build omits this editor icon.

For a 2D texture with several mip levels, the Project window can read an individual level of the imported artifact. The reader checks the directory and the selected level. For example, an artifact with a 2048-pixel base level and a complete mip chain can supply a 128-pixel preview directly. The editor verifies the entire payload of an older artifact without a mip index. Reimport the texture to rebuild the index.

Material sphere and Prefab thumbnails can share a preview texture. For a 2048 × 2048 texture with an indexed, complete mip chain, the editor can start at 512 × 512 and keep the smaller levels for GPU filtering when the object appears small. The editor binds the preview texture only to a copy of the material. The scene keeps its original texture resolution.

Standalone images and model textures use different source decoders, but `TextureFormatResolver` makes the shared decisions for format, color space, mips, size limits, and platform overrides. Cook reads the image and writes the artifact from that result; it no longer chooses a compression format independently. On Windows, normals default to BC5, masks and opaque color to BC1, color with transparency to BC7, and UI to RGBA8. Standalone images default to a 2048-pixel maximum edge. New textures use the `quick` compression intent by default; it changes BC7 encoding speed and quality only. Set `compressionIntent` explicitly to `default` when higher BC7 quality is required. A platform override can still select compression quality for its target platform.

BC6H, ASTC4x4, and ETC2 RGBA8 are currently descriptor and registry extension points only. Vulkan, ASTC, ETC2, BC6H, cubemap runtime loading, and streaming mips each need their own encoder or backend evidence before support can be claimed.

## Texture runtime behavior

- Mip generation happens during import; the runtime selects a level based on sampling.
- Compressed bytes are copied by block row, with format and sRGB view selection applied before upload.
- Unit tests do not replace a real backend capture: claiming a format works at runtime requires an actual load on that platform.

## Next steps

- [References, Artifacts, and Caches](references.md) explains how artifacts are tracked and loaded.
- [Materials and ShaderLab](../rendering/materials.md) covers how materials consume these textures.
