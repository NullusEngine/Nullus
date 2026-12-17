#pragma once

#include "Math/Vector2.h"
#include "UI/Controls/ControlResult.h"
#include "UI/Rendering/UITextureRegistry.h"
#include "UI/UIDef.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace NLS::UI
{

// A request for a preview of something the caller identifies.
//
// `identity` is opaque to this type: a caller puts an asset id and a sub-resource path in it, and the provider reads
// it back. `lifetime` is the part that makes the request safe -- a token the caller holds, so a result that arrives
// after the thing it describes is gone can be discarded rather than handed to a control that would then keep it
// alive.
struct PreviewRequest
{
    std::string identity;
    // Bumped when the underlying resource changes. A provider may answer from a cache keyed on it, and a control uses
    // it to know that a result it already holds is stale.
    uint64_t revision = 0u;
    // The size the caller would like, in pixels. A provider that cannot produce that size at that cost is free to
    // answer with whatever it has, which is why this is a hint rather than a contract.
    uint32_t size = 128u;
    // Expired means the thing being previewed no longer exists; a provider must return an empty image rather than
    // work it cannot make safe.
    std::weak_ptr<const void> lifetime;
};

// What a provider answered. Empty (no owner, no texture) means "nothing to show yet", which is an ordinary answer
// rather than a failure: a thumbnail is produced off the render thread and the first frames of a scroll request
// nothing.
struct PreviewImage
{
    // Echoed from the request so a control can tell a result for something else from a result for what it asked.
    std::string identity;
    // Shown when the preview cannot be produced: a missing asset, an unsupported type, a provider that failed. The
    // string is drawn in place of the image, which is why it is part of the payload rather than a separate error.
    std::string message;
    uint64_t revision = 0u;
    // Which generation of the texture the samples above came from. Stale samples drawn against a released texture
    // are the artifact this exists to refuse.
    uint64_t generation = 0u;
    UITextureHandle texture{};
    NLS::Maths::Vector2 dimensions{ 0.0f, 0.0f };
    // The sampled region, so a provider returning an atlas cell does not have to allocate a separate texture per
    // preview.
    NLS::Maths::Vector2 uv0{ 0.0f, 0.0f };
    NLS::Maths::Vector2 uv1{ 1.0f, 1.0f };
    // Whether there is anything to draw. A texture id of zero is not the only way to say "nothing": a provider may
    // have an atlas cell for a resource it decided not to preview, and this is the flag that says so.
    bool hasImage = false;
};

// The preview a control is showing, and what it was for.
//
// Held by the caller across frames, because the whole point of the deferred provider is that the answer arrives
// later than the request: a control that kept its image inside its own frame's build would get nothing back.
struct ResourcePreviewState
{
    std::optional<PreviewImage> image;
    // The identity of the request whose answer is stored above. A result for another identity is dropped rather than
    // displayed, which is how a list that scrolled stops showing the thumbnail of the row it used to be on.
    std::string identity;
    uint64_t revision = 0u;
};

// Produces a preview for a request, or nothing when it cannot yet.
using PreviewProvider = std::function<std::optional<PreviewImage>(const PreviewRequest&)>;

// Stores `image` as the current preview when it answers `request`, and reports whether it did.
//
// Exposed rather than folded into the control so a caller that resolves previews on another thread can hand the
// result over without going through the gesture machine -- and so the acceptance rule can be tested without one.
//
// A result is refused when its identity is not the request's, or when the request's lifetime token has expired.
// Both are ordinary outcomes of a deferred request, not errors: the user scrolled the list, the asset was deleted,
// and the answer to a question nobody is asking any more is not worth showing.
[[nodiscard]] NLS_UI_API bool AcceptPreviewResult(ResourcePreviewState& state,
    const PreviewRequest& request, PreviewImage image);

// A preview's interaction state machine: what it is asking for, whether the answer arrived, and whether it is worth
// repainting.
//
// The ImGui version was a drawing call. What it owned and what nothing could test is here: the request/result
// protocol around a deferred provider, which is where the interesting failures live -- showing another row's
// thumbnail, showing a released texture, repainting every frame while nothing changes.
class NLS_UI_API ResourcePreviewControl final
{
public:
    ResourcePreviewControl();
    ~ResourcePreviewControl();

    ResourcePreviewControl(const ResourcePreviewControl&) = delete;
    ResourcePreviewControl& operator=(const ResourcePreviewControl&) = delete;

    // Takes the state a caller already holds. The state outlives this object because the answer arrives across
    // frames, and a control that owned it would lose the image on every rebuild.
    void SetState(ResourcePreviewState& state);
    [[nodiscard]] ResourcePreviewState* GetState() const { return m_state; }

    // Asks `provider` for the preview of `request`, and reports whether what is shown changed.
    //
    // Returns `changed` only when the stored image differs from the one already held -- identity, revision or
    // generation. A control that reported a change for every call would make its host repaint every frame while a
    // thumbnail sat still.
    [[nodiscard]] ControlResult Resolve(const PreviewRequest& request, const PreviewProvider& provider);

    // The image currently shown, or nothing. A caller decides what to draw from it: this control deliberately has
    // no opinion about how a preview looks.
    [[nodiscard]] const PreviewImage* GetImage() const;

    // Whether there is something to draw.
    [[nodiscard]] bool HasImage() const;

    // The text to show in place of an image, or empty when there is nothing to say.
    [[nodiscard]] const std::string& GetMessage() const;

    // Drops the stored preview. Called when the thing being previewed went away, so the next frame re-requests
    // rather than showing the last one forever.
    void Invalidate();

private:
    ResourcePreviewState* m_state = nullptr;
};
} // namespace NLS::UI
