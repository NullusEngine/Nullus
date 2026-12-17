#include "UI/Layout/CanvasInteraction.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
namespace
{
    // The wheel factors. A notch is 1.0; a ctrl-held wheel is the finer one a trackpad produces, and a shift-held one
    // is multiplicative rather than additive so a zoomed-in canvas does not jump.
    constexpr float kWheelZoomBase = 1.15f;
    // Held modifiers make the same notch zoom further, which is the convention that a fine wheel and a coarse one
    // should not need different code.
    constexpr float kCtrlZoomBoost = 2.0f;
    constexpr float kShiftZoomBoost = 3.0f;
}

CanvasInteraction::CanvasInteraction() = default;
CanvasInteraction::~CanvasInteraction() = default;

void CanvasInteraction::SetView(CanvasView& view)
{
    m_view = &view;
}

float CanvasInteraction::GetTravel() const
{
    const float dx = m_currentPosition.x - m_pressPosition.x;
    const float dy = m_currentPosition.y - m_pressPosition.y;
    return std::sqrt(dx * dx + dy * dy);
}

bool CanvasInteraction::PastThreshold() const
{
    return m_pastThreshold || GetTravel() >= m_dragThreshold;
}

NLS::Maths::Rect CanvasInteraction::GetMarqueeRect() const
{
    NLS::Maths::Rect rect;

    // Normalised rather than assumed: a marquee dragged up and to the left has a press position below and right of
    // the current one, and a rectangle built from them without ordering has a negative size -- which draws nothing
    // in some paths and outside the canvas in others.
    rect.x = (std::min)(m_pressPosition.x, m_currentPosition.x);
    rect.y = (std::min)(m_pressPosition.y, m_currentPosition.y);
    rect.width = std::abs(m_currentPosition.x - m_pressPosition.x);
    rect.height = std::abs(m_currentPosition.y - m_pressPosition.y);
    return rect;
}

CanvasInteractionResult CanvasInteraction::OnPointerDown(
    const NLS::Maths::Vector2 screenPosition,
    const uint32_t button,
    const bool spaceHeld,
    const EDragTarget target)
{
    CanvasInteractionResult result{};

    // A press during an active gesture is ignored rather than restarting it. A second button pressed while the first
    // is dragging is how a middle-drag begins on top of a node drag, and taking it as a new gesture would drop the
    // first one's state -- which is the press position a marquee is derived from.
    if (IsActive())
        return result;

    if (target == EDragTarget::NotHandled)
        return result;

    m_pressPosition = screenPosition;
    m_currentPosition = screenPosition;
    m_lastPanPosition = screenPosition;
    m_pastThreshold = false;

    // The pan convention, checked before the target because a space-drag pans wherever it started -- that is what
    // makes it usable over a node the user does not want to move.
    if (button == m_panButton || (m_spacePanEnabled && spaceHeld))
    {
        m_gesture = ECanvasGesture::Pan;
        result.consumed = true;
        return result;
    }

    // Only the left button drags content and marquees. A right press is a context menu, which the caller owns.
    if (button != 0u)
        return result;

    m_gesture = target == EDragTarget::Content ? ECanvasGesture::DragContent : ECanvasGesture::Marquee;
    result.consumed = true;
    return result;
}

CanvasInteractionResult CanvasInteraction::OnPointerMove(const NLS::Maths::Vector2 screenPosition)
{
    CanvasInteractionResult result{};

    if (m_gesture == ECanvasGesture::None || m_view == nullptr)
        return result;

    m_currentPosition = screenPosition;
    result.consumed = true;

    if (m_gesture == ECanvasGesture::Pan)
    {
        // Applied as a delta from the previous sample rather than as the distance since the press. The latter would
        // double the movement on every sample, because each move already contains the movement the previous one
        // applied.
        const NLS::Maths::Vector2 delta {
            screenPosition.x - m_lastPanPosition.x,
            screenPosition.y - m_lastPanPosition.y };

        if (delta.x != 0.0f || delta.y != 0.0f)
        {
            m_view->Pan(delta);
            m_lastPanPosition = screenPosition;
            result.viewChanged = true;
            result.gestureChanged = true;
        }

        return result;
    }

    // A content drag and a marquee both wait for the threshold. Beginning on the first pixel would move a node every
    // time it was clicked, which is the difference between a click and a drag that users notice immediately.
    if (!m_pastThreshold && PastThreshold())
        m_pastThreshold = true;

    if (m_pastThreshold)
        result.gestureChanged = true;

    return result;
}

CanvasInteractionResult CanvasInteraction::OnPointerUp()
{
    CanvasInteractionResult result{};

    if (m_gesture == ECanvasGesture::None)
        return result;

    // A press that never passed the threshold was a click, and the caller learns that from gestureChanged being
    // false. Reporting completed from here and letting the caller compare travel is the alternative, and it makes
    // every caller repeat the same comparison.
    result.gestureEnded = m_pastThreshold || m_gesture == ECanvasGesture::Pan;
    result.gestureChanged = result.gestureEnded;
    result.consumed = true;

    m_gesture = ECanvasGesture::None;
    m_pastThreshold = false;
    return result;
}

CanvasInteractionResult CanvasInteraction::OnPointerCancel()
{
    CanvasInteractionResult result{};

    if (m_gesture == ECanvasGesture::None)
        return result;

    // A cancelled gesture reports ended and canceled, and NOT changed: a marquee that was interrupted should not be
    // committed, and a caller that treats changed as "commit" would select whatever the pointer happened to be over
    // when the window closed.
    result.gestureEnded = true;
    result.canceled = true;
    result.consumed = true;

    m_gesture = ECanvasGesture::None;
    m_pastThreshold = false;
    return result;
}

CanvasInteractionResult CanvasInteraction::OnWheel(
    const NLS::Maths::Vector2 screenPosition,
    const float notches,
    const bool ctrlHeld,
    const bool shiftHeld)
{
    CanvasInteractionResult result{};

    if (!m_zoomEnabled || m_view == nullptr || notches == 0.0f)
        return result;

    // The boosts multiply the exponent rather than the factor, so a ctrl-wheel zooms by the same ratio whether the
    // notch was positive or negative. Multiplying the factor itself would make a zoom-out faster than a zoom-in.
    float exponent = notches;
    if (ctrlHeld)
        exponent *= kCtrlZoomBoost;
    if (shiftHeld)
        exponent *= kShiftZoomBoost;

    const float factor = std::pow(kWheelZoomBase, exponent);
    m_view->ZoomAt(screenPosition, factor);

    result.consumed = true;
    result.viewChanged = true;
    return result;
}

CanvasInteractionResult CanvasInteraction::ZoomBy(
    const NLS::Maths::Vector2 screenPosition,
    const float factor)
{
    CanvasInteractionResult result{};

    if (!m_zoomEnabled || m_view == nullptr || factor <= 0.0f)
        return result;

    m_view->ZoomAt(screenPosition, factor);

    result.consumed = true;
    result.viewChanged = true;
    return result;
}

CanvasInteractionResult CanvasInteraction::PanBy(const NLS::Maths::Vector2 screenDelta)
{
    CanvasInteractionResult result{};

    if (m_view == nullptr || (screenDelta.x == 0.0f && screenDelta.y == 0.0f))
        return result;

    m_view->Pan(screenDelta);

    result.consumed = true;
    result.viewChanged = true;
    return result;
}
} // namespace NLS::UI
