#include "UI/Controls/ResourcePreviewControl.h"

#include <memory>

namespace NLS::UI
{
bool AcceptPreviewResult(ResourcePreviewState& state, const PreviewRequest& request, PreviewImage image)
{
    // The lifetime token expiring means the thing being previewed no longer exists. Answering it would store a
    // texture that is about to be released, which is the dangling-preview artifact this check exists to prevent.
    //
    // An EMPTY token is not an expired one. std::weak_ptr's expired() is true for a default-constructed one, so
    // testing expired() alone would refuse every request whose caller stated no lifetime -- which is the ordinary
    // case for a preview of something the caller owns for as long as the control lives.
    //
    // The two are distinguished by whether the weak_ptr owns a control block at all, which is what owner_before
    // compares: an empty one shares its (absent) control block with a default-constructed weak_ptr, and one that was
    // ever assigned shares it with something else. use_count cannot make the distinction, because a token whose last
    // owner went away reports zero just as an empty one does -- and that is precisely the case that must be refused.
    static const std::weak_ptr<const void> kEmptyLifetime{};

    const bool lifetimeStated =
        !request.lifetime.owner_before(kEmptyLifetime) && !kEmptyLifetime.owner_before(request.lifetime);

    if (!lifetimeStated && request.lifetime.expired())
        return false;

    // A result for another identity is the answer to a question nobody is asking any more -- the list scrolled, the
    // property changed. Storing it would show the previous row's thumbnail under the current row's name.
    if (!request.identity.empty() && image.identity != request.identity)
        return false;

    state.image = std::move(image);
    state.identity = request.identity;
    state.revision = request.revision;
    return true;
}

ResourcePreviewControl::ResourcePreviewControl() = default;
ResourcePreviewControl::~ResourcePreviewControl() = default;

void ResourcePreviewControl::SetState(ResourcePreviewState& state)
{
    m_state = &state;
}

ControlResult ResourcePreviewControl::Resolve(const PreviewRequest& request, const PreviewProvider& provider)
{
    ControlResult result{};

    if (m_state == nullptr)
        return result;

    // Asked every call, because the whole point of a deferred provider is that the answer arrives later: a preview
    // that only asked once would stay blank until something else triggered a rebuild.
    if (provider)
    {
        if (auto answered = provider(request))
        {
            // The previous image is kept so a change can be told from a no-op. A control that reported a change for
            // every call would make its host repaint every frame while a thumbnail sat still.
            const PreviewImage* previous = GetImage();

            const bool sameAsPrevious = previous != nullptr &&
                previous->identity == answered->identity &&
                previous->revision == answered->revision &&
                previous->generation == answered->generation &&
                previous->hasImage == answered->hasImage &&
                previous->texture.value == answered->texture.value &&
                previous->texture.generation == answered->texture.generation &&
                previous->message == answered->message;

            if (AcceptPreviewResult(*m_state, request, std::move(*answered)))
            {
                result.active = true;

                if (!sameAsPrevious)
                    result.changed = true;
                return result;
            }

            // Refused: the result belonged to something else or to a lifetime that ended. Not a change, and not a
            // failure the caller has to react to -- it has already moved on.
            return result;
        }
    }

    // No answer yet. The stored image stays, which is what lets a list keep showing the thumbnail it already has
    // while a refresh is in flight rather than flashing blank.
    result.active = true;

    // A revision bump with no new image still means what is shown is stale, so it is reported as a change. Without
    // this, a caller that bumped the revision and got no new image would not repaint and would keep showing the old
    // thumbnail indefinitely.
    if (m_state->image.has_value() && m_state->revision != request.revision)
        result.changed = true;

    return result;
}

const PreviewImage* ResourcePreviewControl::GetImage() const
{
    if (m_state == nullptr || !m_state->image.has_value())
        return nullptr;

    return &m_state->image.value();
}

bool ResourcePreviewControl::HasImage() const
{
    const PreviewImage* image = GetImage();
    return image != nullptr && image->hasImage;
}

const std::string& ResourcePreviewControl::GetMessage() const
{
    static const std::string empty;

    const PreviewImage* image = GetImage();
    // The message only matters when there is no image: it is what is drawn in place of one. A provider that returned
    // both would be describing why a preview that is showing could not be produced.
    if (image == nullptr || image->hasImage)
        return empty;

    return image->message;
}

void ResourcePreviewControl::Invalidate()
{
    if (m_state == nullptr)
        return;

    // The identity is cleared with the image, so the next request is not matched against the one that just went
    // away -- otherwise a re-request for the same resource would compare equal and report no change while showing
    // nothing.
    m_state->image.reset();
    m_state->identity.clear();
    m_state->revision = 0u;
}
} // namespace NLS::UI
