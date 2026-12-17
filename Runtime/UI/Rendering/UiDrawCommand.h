#pragma once

#include "UI/Layout/UICommon.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/UIDef.h"

#include <array>
#include <cstdint>
#include <string>

namespace NLS::UI
{
// What one draw command produces.
//
// Distinguishing a plain fill from a textured one and from a triangle fan is not cosmetic: a fill needs no texture
// and a batch that names one would bind a texture for nothing, while a fan cannot be drawn as one quad. The shape
// decides which of UIDrawSnapshot's emitters a command becomes.
enum class EUiDrawCommandKind : uint8_t
{
    Fill,      // A solid-coloured rectangle.
    Textured,  // A rectangle sampling a region of a texture.
    Triangle,  // One arbitrary triangle, for geometry that is not axis-aligned.
    Circle,    // A filled circle, drawn as a fan.
    Ring       // An annulus, for arcs and outlines.
};

// One draw operation, as a value.
//
// The snapshot already knows how to emit geometry -- AddQuad, AddTriangle, AddFilledCircle and the rest -- but it
// knows it as a method call, which means a draw can only be produced by the code that has a snapshot in hand. A
// command is the same information as data, and that changes what callers can do with it: a command list can be
// recorded once and replayed, filtered by which element asked for it, reordered before it reaches the snapshot, or
// built by code that was never given a snapshot at all.
//
// It exists because the emission API could not answer a question that kept coming up: what does this element
// actually draw? Reaching that answer meant drawing into a throwaway snapshot and reading the batches back out,
// which is the snapshot's internal layout rather than the intent.
//
// The clip and sort key are carried on the command rather than passed beside it, because they are part of what one
// draw means: a quad with the same geometry and a different clip is a different command, and a caller that forgot
// to pass the clip would get geometry that paints outside its element.
struct NLS_UI_API UiDrawCommand
{
    EUiDrawCommandKind kind = EUiDrawCommandKind::Fill;

    // The rectangle a Fill, Textured, Circle or Ring is described by. A Circle is inscribed in it and a Ring is
    // inscribed between its inset and its bounds, so a caller positions them the same way it positions a quad.
    NLS::Maths::Rect rect{};
    // The three points of a Triangle. Ignored by the other kinds.
    std::array<NLS::Maths::Vector2, 3> points{};

    NLS::Maths::Color color{ 1.0f, 1.0f, 1.0f, 1.0f };

    // The sampled region, for Textured. A separate flag rather than a sentinel UV pair, because 0,0 to 1,1 is a
    // legal region and would be indistinguishable from "the whole texture".
    bool hasUv = false;
    NLS::Maths::Vector2 uvMin{ 0.0f, 0.0f };
    NLS::Maths::Vector2 uvMax{ 1.0f, 1.0f };
    uint64_t textureId = 0u;
    uint32_t textureGeneration = 0u;

    // How far the Ring's inner edge sits from its outer bounds, as a fraction in [0, 1). A ring of thickness 1 is a
    // circle, and a caller that wanted a circle should use Circle rather than a ring with a zero hole.
    float ringThickness = 0.5f;
    // How many segments a Circle or Ring is drawn with. Zero asks for the snapshot's own default.
    uint32_t segments = 0u;

    // Where this command is clipped, and where it sorts.
    uint32_t clipIndex = UIClipIndexNone;
    uint64_t sortKey = 0u;

    // Builders, so a caller records a command without repeating struct assignments.
    [[nodiscard]] static UiDrawCommand MakeFill(
        const NLS::Maths::Rect& rect,
        const NLS::Maths::Color& color,
        uint64_t sortKey = 0u,
        uint32_t clipIndex = UIClipIndexNone);

    [[nodiscard]] static UiDrawCommand MakeTextured(
        const NLS::Maths::Rect& rect,
        uint64_t textureId,
        uint32_t textureGeneration,
        const NLS::Maths::Color& color = NLS::Maths::Color{ 1.0f, 1.0f, 1.0f, 1.0f },
        uint64_t sortKey = 0u,
        uint32_t clipIndex = UIClipIndexNone);

    [[nodiscard]] static UiDrawCommand MakeTriangle(
        const std::array<NLS::Maths::Vector2, 3>& points,
        const NLS::Maths::Color& color,
        uint64_t sortKey = 0u,
        uint32_t clipIndex = UIClipIndexNone);

    [[nodiscard]] static UiDrawCommand MakeCircle(
        const NLS::Maths::Rect& rect,
        const NLS::Maths::Color& color,
        uint32_t segments = 0u,
        uint64_t sortKey = 0u,
        uint32_t clipIndex = UIClipIndexNone);

    [[nodiscard]] static UiDrawCommand MakeRing(
        const NLS::Maths::Rect& rect,
        float thickness,
        const NLS::Maths::Color& color,
        uint32_t segments = 0u,
        uint64_t sortKey = 0u,
        uint32_t clipIndex = UIClipIndexNone);

    // Emits this command into `snapshot`, which is what makes a recorded list drawable.
    //
    // Returns false when the command would draw nothing -- a rect with no area, a texture with no id. Reporting it
    // rather than silently emitting an empty batch is what lets a caller drop such commands from a list instead of
    // carrying them every frame.
    [[nodiscard]] bool ApplyTo(UIDrawSnapshot& snapshot) const;

    // Whether this command has anything to draw at all. Same test ApplyTo makes, exposed for list filtering.
    [[nodiscard]] bool IsDrawable() const;

    // Whether two commands describe the same draw. Equality is what lets a recorded list be diffed against the
    // previous frame's, which is the reason a command is a value type rather than a set of calls.
    //
    // Written out rather than defaulted because NLS::Maths::Rect has no equality operator -- the engine's rectangles
    // are four floats and nothing else -- so a defaulted comparison would be deleted and every caller comparing two
    // commands would fail to compile. Comparing the rect by its fields is the whole of what defaulting would have
    // done for it anyway.
    [[nodiscard]] bool operator==(const UiDrawCommand& other) const;
    [[nodiscard]] bool operator!=(const UiDrawCommand& other) const { return !(*this == other); }
};
} // namespace NLS::UI
