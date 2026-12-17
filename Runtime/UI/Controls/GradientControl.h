#pragma once

#include "Math/Color.h"
#include "UI/Controls/ControlResult.h"
#include "UI/UIDef.h"

#include <vector>

namespace NLS::UI
{
// One colour stop of a gradient.
//
// Deliberately not NLS::Engine::GradientColorKey. The engine type is the serialised form and carries NLS::Maths::Color;
// this is the editing form, and the two exist separately because a control that mutated the engine's array in place
// would edit a document value directly -- the caller is the one that knows whether the edit is committed, undone or
// discarded. The Inspector converts between them at its own boundary, which is where that decision belongs.
struct GradientColorKey
{
    float time = 0.0f;
    NLS::Maths::Color color{ 1.0f, 1.0f, 1.0f, 1.0f };

    // Defaulted so a caller can compare two gradients to decide whether to write a document back. Stated explicitly
    // rather than left to default comparison of a struct holding a Color, which has no equality operator of its own.
    friend bool operator==(const GradientColorKey& left, const GradientColorKey& right)
    {
        return left.time == right.time &&
            left.color.r == right.color.r &&
            left.color.g == right.color.g &&
            left.color.b == right.color.b &&
            left.color.a == right.color.a;
    }
};

// One alpha stop. Separate from the colour stops because the two are edited on different rows of the same track --
// a colour stop carries its own alpha for the preview and the alpha stops decide the actual transparency, which is
// how most gradient editors present it.
struct GradientAlphaKey
{
    float time = 0.0f;
    float alpha = 1.0f;

    friend bool operator==(const GradientAlphaKey&, const GradientAlphaKey&) = default;
};

// What a gradient is told to show: the stops it holds, and how the colour between them is interpolated.
struct GradientData
{
    std::vector<GradientColorKey> colors;
    std::vector<GradientAlphaKey> alphas;
    // GradientMode values shared with the reference format: 0 Blend, 1 Fixed, 2 PerceptualBlend.
    int32_t mode = 0;
    // Gamma (0) or Linear (1). Used by perceptual blending and preview conversion.
    int32_t colorSpace = 0;

    friend bool operator==(const GradientData&, const GradientData&) = default;
};

// What the gradient editor is doing between frames.
//
// Held by the caller rather than inside the control, because the editing session outlives a rebuild: a caller that
// rebuilds its tree every frame would otherwise lose which stop the user had grabbed.
struct GradientState
{
    // The index of the colour stop being dragged, or -1. Selecting and dragging are the same gesture here: a stop on
    // a track is too small to press without moving.
    int32_t color = -1;
    // The index of the alpha stop being dragged, or -1.
    int32_t alpha = -1;
    // Whether the editor panel is expanded. A gradient shown collapsed is a preview swatch, which is what most
    // properties want until the user opens it.
    bool wasOpen = false;
    // Set when a gesture changed the gradient. Cleared by the control when it reports the change, so a caller reading
    // the state does not have to.
    bool dirty = false;
};

// The colour a gradient has at `time`.
//
// Exposed rather than private because a caller drawing a preview -- a swatch beside the property name, a thumbnail
// -- needs the same answer the editor shows, and two interpolations of the same gradient are how a preview and an
// editor end up disagreeing about what the gradient looks like.
//
// Linearly interpolates between the surrounding stops. A gradient with no colour stops is white and fully opaque:
// there is no colour to show, and a transparent or black result would be a claim about content the gradient does
// not have.
[[nodiscard]] NLS_UI_API NLS::Maths::Color EvaluateGradient(const GradientData& gradient, float time);

// Where one stop sits on a track of `trackLength`, clamped into it.
//
// Exposed for the same reason as EvaluateGradient: a caller drawing the stop handles itself has to place them where
// the editor would, or the handle the user grabs is not the handle that was drawn.
[[nodiscard]] NLS_UI_API float GradientTimeToTrack(float time, float trackLength);

// The inverse of GradientTimeToTrack, clamped to [0, 1].
[[nodiscard]] NLS_UI_API float GradientTrackToTime(float position, float trackLength);

// A gradient editor's interaction state machine.
//
// The division is the one every control here keeps: this owns what a press and a drag and a release mean, and the
// caller owns what the gradient looks like on screen. It never touches an element.
class NLS_UI_API GradientControl final
{
public:
    GradientControl();
    ~GradientControl();

    GradientControl(const GradientControl&) = delete;
    GradientControl& operator=(const GradientControl&) = delete;

    // Takes the host's current gradient. Does not cancel a drag in progress: an undo arriving mid-gesture must not
    // take the stop away from the pointer.
    void Synchronize(const GradientData& gradient);
    [[nodiscard]] const GradientData& GetData() const { return m_data; }

    // The pointer went down on a colour stop at `index`, at `time` along the track.
    //
    // `index` of -1 means the press landed on the track rather than on an existing stop, which adds one -- that is
    // how a gradient gets a second colour, and a control that only allowed dragging existing stops could never grow.
    [[nodiscard]] ControlResult OnPointerDownOnColor(int32_t index, float time);

    // The same for the alpha row. A separate entry point rather than a row parameter, because the two rows are
    // distinct gestures with distinct selected stops and a shared call would need a discriminator anyway.
    [[nodiscard]] ControlResult OnPointerDownOnAlpha(int32_t index, float time);

    // The pointer moved to `time` along the track while a stop is held.
    [[nodiscard]] ControlResult OnPointerMove(float time);

    // The pointer was released.
    [[nodiscard]] ControlResult OnPointerUp();

    // The gesture was interrupted: focus loss, a window closing, a modal opening.
    [[nodiscard]] ControlResult OnPointerCancel();

    // Removes a stop. A gradient needs at least one colour stop to have a colour at all, and the last one is refused
    // rather than leaving a gradient that cannot answer EvaluateGradient.
    [[nodiscard]] ControlResult RemoveColor(int32_t index);
    [[nodiscard]] ControlResult RemoveAlpha(int32_t index);

    // Whether the editor panel is expanded, and expands or collapses it.
    [[nodiscard]] bool IsOpen() const { return m_open; }
    [[nodiscard]] ControlResult SetOpen(bool open);

    // Which stops the user has selected, or -1.
    [[nodiscard]] int32_t GetSelectedColor() const { return m_state.color; }
    [[nodiscard]] int32_t GetSelectedAlpha() const { return m_state.alpha; }

    // What the editing session believes. Reported so a caller can persist which panel was open across a rebuild.
    [[nodiscard]] const GradientState& GetState() const { return m_state; }
    void SetState(const GradientState& state);
    // Clears the change flag without touching the selection, which is what a caller does once it has committed.
    void ClearDirty() { m_state.dirty = false; }

    // The colour the gradient has at `time`, evaluated from the current data.
    [[nodiscard]] NLS::Maths::Color Evaluate(float time) const;

private:
    // Keeps the stops sorted by time, which is the invariant every other operation assumes: EvaluateGradient walks
    // the array in order, and a gradient whose stops were not sorted would interpolate across the wrong pair.
    void SortStops();

    GradientData m_data{};
    GradientState m_state{};
    bool m_open = false;
};
} // namespace NLS::UI
