#pragma once

#include "UI/Rendering/UiDrawDataSnapshot.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <array>
#include <memory>

namespace NLS::UI
{
    // Converts the retained-mode snapshot into the immutable snapshot already
    // consumed by the cross-backend UI overlay renderer. The source snapshot
    // remains untouched and can be kept by the game thread for diagnostics.
    // UV coordinates for untextured quads.
    //
    // The overlay renderer samples one font atlas for every draw, and a solid quad has to hit an opaque
    // texel in that same atlas. The shared UIFontAtlas and the atlas the renderer binds are different
    // textures, so a UV taken from one and sampled from the other lands wherever the texel happens to
    // be -- typically transparent, which makes the quad invisible while every count still adds up.
    struct UIDrawSnapshotUvOptions
    {
        // The UV of an opaque white texel in the atlas the renderer will bind. Defaults to the shared
        // UIFontAtlas, which is correct only for a renderer that binds it.
        std::array<float, 2> whitePixelUv {0.5f / 1024.0f, 0.5f / 1024.0f};

        // The texture an untextured quad names, or empty to keep the renderer's font-atlas fallback.
        //
        // An empty id is not "no texture": the renderer reads it as "the font atlas", so a solid quad
        // then samples whichever atlas the renderer happens to bind. If that atlas is not the one the
        // white UV came from, the quad samples a texel nobody reserved -- transparent in practice, and
        // the rectangle disappears while every count still adds up. Naming the atlas explicitly is what
        // keeps the UV and the texture describing each other.
        uint64_t untexturedTextureId = 0u;
        uint32_t untexturedTextureGeneration = 0u;
    };

    NLS_UI_API std::shared_ptr<UiDrawDataSnapshot> AdaptUIDrawSnapshot(
        const UIDrawSnapshot& snapshot, const UIDrawSnapshotUvOptions& uvOptions);

    NLS_UI_API std::shared_ptr<UiDrawDataSnapshot> AdaptUIDrawSnapshot(
        const UIDrawSnapshot& snapshot);

    NLS_UI_API std::shared_ptr<const UiDrawDataSnapshot> AdaptUIDrawSnapshot(
        const std::shared_ptr<const UIDrawSnapshot>& snapshot);
}
