#pragma once

#include "Reflection/Macros.h"

#include "UI/Controls/ControlResult.h"
#include "UI/Core/UIElement.h"

// After UIElement.h, deliberately: that header includes its own generated header, which defines CURRENT_FILE_ID and
// leaves it defined. A GENERATED_BODY() reached before this include expands to UIElement's body instead of
// this class's, and the compiler reports it as an unknown override specifier at the constructor.
#include "Controls/Image.generated.h"
#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"

#include <cstdint>

namespace NLS::UI
{
// What an image draws and how it is fitted into its box.
ENUM(NLS_UI_API EImageFit)
{
    // The image takes exactly the box it is given, distorting if the aspect ratios differ. What an icon or a
    // nine-slice panel wants: the caller already sized the box to the thing it is showing.
    Stretch,
    // The image keeps its aspect ratio and fits entirely inside the box, letterboxing one axis. What a preview
    // thumbnail wants, where showing a cropped sprite would misrepresent the asset.
    Contain,
    // The image keeps its aspect ratio and fills the box, cropping the longer axis. What a background or a
    // portrait frame wants, where a gap would be worse than a crop.
    Cover
};

// What an image is told to show, separate from what it is doing.
struct ImageOptions
{
    // The registered texture and the generation it was registered at. The generation is carried because a
    // texture id can be reused after a reload, and an element that held only the id would keep drawing the
    // previous image with no way to tell -- the same reason every other control carries a revision.
    uint64_t textureId = 0u;
    uint32_t textureGeneration = 0u;
    // The texture's own pixel size. Used to compute the fitted rectangle under Contain and Cover; under
    // Stretch it is reported but not needed.
    uint32_t textureWidth = 0u;
    uint32_t textureHeight = 0u;

    // The region of the texture to draw, in normalised UV space. The default is the whole texture; a caller
    // showing one cell of an icon atlas sets a sub-rect.
    //
    // UV rather than pixels because a texture's pixel size is the uploader's business and changes with a
    // display scale, so a caller that knows its atlas cell rects in pixels converts once, where it knows the
    // page size.
    NLS::Maths::Vector2 uvTopLeft { 0.0f, 0.0f };
    NLS::Maths::Vector2 uvBottomRight { 1.0f, 1.0f };
    bool hasTextureUv = false;

    // How the image fits its box. A nine-slice is a fit of its own: it scales the edges and stretches the middle,
    // which neither Stretch nor Contain describes.
    EImageFit fit = EImageFit::Stretch;

    // A nine-slice's insets, in source pixels. Zero means "not a nine-slice" and the image draws as one quad, which
    // is why this is a pair of insets rather than a separate boolean: an inset of zero on all sides IS a one-quad
    // image.
    UIInsets nineSlice{};

    // Tints the image, multiplied against its own pixels. White leaves it unchanged. Used for a dimmed icon in a
    // disabled row and for a colour-coded asset type.
    NLS::Maths::Color tint { 1.0f, 1.0f, 1.0f, 1.0f };
};

// The rectangle an image occupies inside its box, given the fit mode.
//
// Separated from the element so a test can check the fitting arithmetic without building a tree. The result is
// in the box's own coordinates.
[[nodiscard]] NLS_UI_API NLS::Maths::Rect FitImageRect(
    NLS::Maths::Vector2 boxSize,
    NLS::Maths::Vector2 textureSize,
    EImageFit fit);

// An image: an element that draws a texture, optionally as a nine-slice or a fitted aspect.
//
// ---- What this used to be ---------------------------------------------------
//
// A controller class with no element, beside a UIElement whose ElementVisualData payload carried the texture id, the
// UV sub-rect and the nine-slice insets -- shared with Shape, which put its primitives in the same block. Every
// element in a tree therefore carried storage for a texture it would never draw, and the drawing itself lived in one
// branch of UIElement::BuildDrawSnapshotInternal guarded by `m_type == UIElementType::Image`.
//
// ---- What it is now ---------------------------------------------------------
//
// A UIElement subclass that owns ImageOptions and draws its own content. The nine-slice arithmetic moved here rather
// than staying in the base, which is what makes it possible to have a second kind of textured element without
// touching UIElement.cpp.
//
// ---- It does not own the texture -------------------------------------------------
//
// It names a texture the host registered, and releasing it is the host's because the host is what knows when the last
// reference went away. An element that freed a texture would free one another element was still drawing.
CLASS(NLS_UI_API Image final, ElementType("Image", "NineSlice")) : public UIElement
{
public:
    // Metaparser registration; expands to nothing in a normal build.
    GENERATED_BODY()

    FUNCTION()
    static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
    {
        return new Image(std::move(name), nodeGuid);
    }

    Image(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
    ~Image() = default;

    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;

    // Takes the host's current values. Safe to call every frame: it reports what changed and does nothing otherwise,
    // so a host does not have to track whether the asset was reloaded.
    [[nodiscard]] ControlResult Synchronize(const ImageOptions& options);

    [[nodiscard]] const ImageOptions& GetOptions() const { return m_options; }

    // The texture id as a document sees it, and the void-returning writer the property binds. Synchronize reports what
    // changed because a host calling it every frame needs to know; a serialized write has nobody to tell. Both go
    // through the same option assignment, so a document write marks the same dirty flags.
    [[nodiscard]] uint64_t GetTextureId() const { return m_options.textureId; }
    void SetTextureId(uint64_t textureId);


    [[nodiscard]] bool HasTexture() const { return m_options.textureId != 0u; }

    void SetTextureUv(const NLS::Maths::Vector2& topLeft, const NLS::Maths::Vector2& bottomRight);
    void ClearTextureUv();
    [[nodiscard]] bool HasTextureUv() const;
    [[nodiscard]] const NLS::Maths::Vector2& GetTextureUvMin() const { return m_options.uvTopLeft; }
    [[nodiscard]] const NLS::Maths::Vector2& GetTextureUvMax() const { return m_options.uvBottomRight; }

    // The rectangle the image occupies inside a box of `boxSize`, in the box's own coordinates.
    [[nodiscard]] NLS::Maths::Rect GetFittedRect(NLS::Maths::Vector2 boxSize) const;

    // The alignment of the fitted rectangle within the box, as the offsets a layout needs. Under Contain this is the
    // letterbox margin; under Stretch and Cover it is zero.
    [[nodiscard]] NLS::Maths::Vector2 GetLetterboxOffset(NLS::Maths::Vector2 boxSize) const;

    // The aspect ratio the texture has, or zero when its size is unknown. Reported rather than inferred so a host
    // reserving a box before the texture loads can use the ratio it expects.
    [[nodiscard]] float GetAspectRatio() const;

    // Whether this image is a nine-slice: it has nonzero insets and a known texture size, which are the two things
    // the slicing arithmetic needs.
    [[nodiscard]] bool IsNineSlice() const;

protected:
    // An image's intrinsic size is its texture's pixel size, so a caller that did not fix a box still gets the
    // asset's own proportions rather than zero.
    [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const override;

    // The texture, as one quad, a UV sub-rect, or nine sliced quads.
    void OnPaint(UiPaintContext& context) const override;


private:
    // Draws the nine slices: nine quads whose edges keep their source size and whose middle stretches.
    void PaintNineSlice(UiPaintContext& context, const NLS::Maths::Rect& surfaceRect) const;

    // The reflected view of the texture. ImageOptions is a struct the parser does not descend into, so the property
    // is declared over the member with accessors reaching the field inside it -- the same shape Toggle uses, and for
    // the same reason: one storage, no mirrored copy to drift. Only the texture id is exposed; the generation and the
    // pixel size are resolved by the host that registered the texture, not by a document.
    PROPERTY(DisplayName("Texture"), Getter(GetTextureId), Setter(SetTextureId))
    ImageOptions m_options{};

};
} // namespace NLS::UI
