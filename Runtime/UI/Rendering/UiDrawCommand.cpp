#include "UI/Rendering/UiDrawCommand.h"

namespace NLS::UI
{
namespace
{
    // The snapshot's emitters take std::array rather than the Maths types, so the conversions are made here once
    // instead of at every call site. Named rather than overloaded on the Maths types: a braced-init-list converts
    // to either overload, so the two would be ambiguous at every call rather than at none.
    [[nodiscard]] std::array<float, 4> ColorArray(const NLS::Maths::Color& color)
    {
        return { color.r, color.g, color.b, color.a };
    }

    [[nodiscard]] std::array<float, 2> PointArray(const NLS::Maths::Vector2& point)
    {
        return { point.x, point.y };
    }
}

UiDrawCommand UiDrawCommand::MakeFill(
    const NLS::Maths::Rect& rect,
    const NLS::Maths::Color& color,
    const uint64_t sortKey,
    const uint32_t clipIndex)
{
    UiDrawCommand command;
    command.kind = EUiDrawCommandKind::Fill;
    command.rect = rect;
    command.color = color;
    command.sortKey = sortKey;
    command.clipIndex = clipIndex;
    return command;
}

UiDrawCommand UiDrawCommand::MakeTextured(
    const NLS::Maths::Rect& rect,
    const uint64_t textureId,
    const uint32_t textureGeneration,
    const NLS::Maths::Color& color,
    const uint64_t sortKey,
    const uint32_t clipIndex)
{
    UiDrawCommand command;
    command.kind = EUiDrawCommandKind::Textured;
    command.rect = rect;
    command.color = color;
    command.textureId = textureId;
    command.textureGeneration = textureGeneration;
    command.sortKey = sortKey;
    command.clipIndex = clipIndex;
    // The whole texture by default. A caller that wants a region sets the UVs and the flag itself, because an
    // inset region and a full one are the same fields apart from the numbers.
    command.hasUv = false;
    return command;
}

UiDrawCommand UiDrawCommand::MakeTriangle(
    const std::array<NLS::Maths::Vector2, 3>& points,
    const NLS::Maths::Color& color,
    const uint64_t sortKey,
    const uint32_t clipIndex)
{
    UiDrawCommand command;
    command.kind = EUiDrawCommandKind::Triangle;
    command.points = points;
    command.color = color;
    command.sortKey = sortKey;
    command.clipIndex = clipIndex;
    return command;
}

UiDrawCommand UiDrawCommand::MakeCircle(
    const NLS::Maths::Rect& rect,
    const NLS::Maths::Color& color,
    const uint32_t segments,
    const uint64_t sortKey,
    const uint32_t clipIndex)
{
    UiDrawCommand command;
    command.kind = EUiDrawCommandKind::Circle;
    command.rect = rect;
    command.color = color;
    command.segments = segments;
    command.sortKey = sortKey;
    command.clipIndex = clipIndex;
    return command;
}

UiDrawCommand UiDrawCommand::MakeRing(
    const NLS::Maths::Rect& rect,
    const float thickness,
    const NLS::Maths::Color& color,
    const uint32_t segments,
    const uint64_t sortKey,
    const uint32_t clipIndex)
{
    UiDrawCommand command;
    command.kind = EUiDrawCommandKind::Ring;
    command.rect = rect;
    command.ringThickness = thickness;
    command.color = color;
    command.segments = segments;
    command.sortKey = sortKey;
    command.clipIndex = clipIndex;
    return command;
}

bool UiDrawCommand::IsDrawable() const
{
    switch (kind)
    {
    case EUiDrawCommandKind::Fill:
        return rect.width > 0.0f && rect.height > 0.0f;
    case EUiDrawCommandKind::Textured:
        // A textured draw with no texture is a batch that binds nothing and samples nothing. The snapshot would
        // record it and the renderer would skip it, so it is not drawable here either.
        return rect.width > 0.0f && rect.height > 0.0f && textureId != 0u;
    case EUiDrawCommandKind::Triangle:
        // A triangle with no area has no winding and rasterises to nothing.
        return !(points[0].x == points[1].x && points[0].y == points[1].y) &&
            !(points[1].x == points[2].x && points[1].y == points[2].y) &&
            !(points[0].x == points[2].x && points[0].y == points[2].y);
    case EUiDrawCommandKind::Circle:
        return rect.width > 0.0f && rect.height > 0.0f;
    case EUiDrawCommandKind::Ring:
        // ringThickness is the fraction of the outer radius the band occupies, so zero leaves no band at all and one
        // is a solid disc. Both are refused here because neither is a ring: the snapshot's own guard rejects an inner
        // radius that reaches the outer one, and a caller that wants a disc should record a Circle -- recording a ring
        // with no hole would emit the same geometry under a name that says otherwise.
        return rect.width > 0.0f && rect.height > 0.0f && ringThickness > 0.0f && ringThickness < 1.0f;
    }
    return false;
}

bool UiDrawCommand::operator==(const UiDrawCommand& other) const
{
    // The rect is compared field by field because Rect has no equality of its own; the rest compare as they are.
    const bool rectsEqual =
        rect.x == other.rect.x &&
        rect.y == other.rect.y &&
        rect.width == other.rect.width &&
        rect.height == other.rect.height;

    return kind == other.kind &&
        rectsEqual &&
        points == other.points &&
        color == other.color &&
        hasUv == other.hasUv &&
        uvMin == other.uvMin &&
        uvMax == other.uvMax &&
        textureId == other.textureId &&
        textureGeneration == other.textureGeneration &&
        ringThickness == other.ringThickness &&
        segments == other.segments &&
        clipIndex == other.clipIndex &&
        sortKey == other.sortKey;
}

bool UiDrawCommand::ApplyTo(UIDrawSnapshot& snapshot) const
{
    // Checked here rather than left to the snapshot's own guards: the snapshot reports a refused primitive by
    // recording nothing, so a caller could not tell a dropped command from an emitted one. Answering false is what
    // lets a list drop commands it should not carry.
    if (!IsDrawable())
        return false;

    switch (kind)
    {
    case EUiDrawCommandKind::Fill:
        snapshot.AddQuad(
            rect.x, rect.y, rect.x + rect.width, rect.y + rect.height,
            ColorArray(color), clipIndex, 0u, sortKey, 0u);
        return true;

    case EUiDrawCommandKind::Textured:
        snapshot.AddTexturedQuad(
            rect.x, rect.y, rect.x + rect.width, rect.y + rect.height,
            PointArray(hasUv ? uvMin : NLS::Maths::Vector2 { 0.0f, 0.0f }),
            PointArray(hasUv ? uvMax : NLS::Maths::Vector2 { 1.0f, 1.0f }),
            ColorArray(color), clipIndex, textureId, sortKey, textureGeneration);
        return true;

    case EUiDrawCommandKind::Triangle:
        snapshot.AddTriangle(
            PointArray(points[0]), PointArray(points[1]), PointArray(points[2]),
            ColorArray(color), clipIndex, sortKey);
        return true;

    case EUiDrawCommandKind::Circle:
        // Inscribed in the rect, so a caller positions a circle the same way it positions a quad. A rect that is not
        // square gets the smaller of the two radii, which keeps the result a circle rather than silently becoming an
        // ellipse -- an ellipse would need a different command, not a squashed circle.
        snapshot.AddFilledCircle(
            { rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f },
            (std::min)(rect.width, rect.height) * 0.5f,
            ColorArray(color),
            segments == 0u ? 24u : segments,
            clipIndex, sortKey);
        return true;

    case EUiDrawCommandKind::Ring:
    {
        const float radius = (std::min)(rect.width, rect.height) * 0.5f;
        // The thickness is a fraction of the outer radius, so a ring keeps its proportions whatever size the rect is
        // -- a caller animating a rect's size must not get a ring whose band thins as it grows.
        const float inner = radius * (1.0f - ringThickness);
        snapshot.AddRing(
            { rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f },
            inner, radius,
            0.0f, 6.283185307179586f,
            ColorArray(color),
            segments == 0u ? 24u : segments,
            clipIndex, sortKey);
        return true;
    }
    }

    return false;
}
} // namespace NLS::UI
