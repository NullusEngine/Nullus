#pragma once

#include "UI/UIDef.h"

#include <array>
#include <cstdint>
#include <cstddef>
#include <span>
#include <vector>

namespace NLS::UI
{
// One key of an animation curve: a time, a value per channel, and the tangents that shape the segment leaving
// it.
//
// The four-channel shape is not an assumption about what a curve carries -- it is what every consumer already
// uses, from the material editor to the VFX stack, and a curve that carried one channel would need a second type
// for the three-coloured ones.
struct CurveKey
{
    double time = 0.0;
    std::array<float, 4> value {};
    std::array<float, 4> inTangent {};
    std::array<float, 4> outTangent {};
    // Bezier weights. Only consulted when CurveData::weights is set, because a curve whose keys were authored
    // without weights must not have its shape changed by a default the author never chose.
    float inWeight = 1.0f;
    float outWeight = 1.0f;
    // How the segments either side of this key are interpolated. Kept as an int rather than an enum because it
    // crosses the asset boundary as one, and a value the engine does not know is carried through rather than
    // rejected -- an older asset with a mode this build dropped should still load.
    int weightedMode = 0;
    int interpolation = 1;

    // Defaulted so a curve can be compared as a whole. CurveData's own equality needs it: without a comparison
    // on the key, comparing two curves would not compile -- which is how this was found.
    bool operator==(const CurveKey&) const = default;
};

// A curve as the controls deal with it: keys, how many channels they carry, and whether the curve is shaped by
// weights or wraps outside its own range.
//
// Equality is defaulted so a panel can tell whether the curve it sampled is the one the last frame sampled, and
// skip re-mapping it. Without that a curve editor would re-map every frame of every curve it shows.
struct CurveData
{
    std::vector<CurveKey> keys;
    size_t channels = 1;
    int preWrap = 0;
    int postWrap = 0;
    bool weights = false;
    bool wrap = false;

    bool operator==(const CurveData&) const = default;
};

// The window a curve is drawn through: its time and value range, and the mappings between the curve's own
// coordinates and the pixels of the box it is drawn in.
//
// Both directions are here because an editor needs both: X and Y place a key, and Time and Value turn a pointer
// position back into a curve value. A type that only mapped one way would leave the readback to each caller, and
// the two would drift apart as soon as one of them was adjusted.
struct NLS_UI_API CurveViewport
{
    double timeMin = 0.0;
    double timeMax = 1.0;
    float valueMin = 0.0f;
    float valueMax = 1.0f;

    [[nodiscard]] float X(double time, float width) const;
    [[nodiscard]] float Y(float value, float height) const;
    [[nodiscard]] double Time(float x, float width) const;
    [[nodiscard]] float Value(float y, float height) const;

    // Zooms about a point, keeping the value under that point in place. Zooming about the origin instead would
    // make a curve slide away from the pointer as the user scrolled, which reads as the view fighting the
    // gesture.
    void Zoom(double time, float value, float factor);
};

// What the user is doing to a curve this frame.
//
// Separate from the curve because a gesture is not data: it is where the pointer started and which key it
// grabbed, and it lives for the duration of a drag rather than being saved with the curve.
struct CurveState
{
    std::vector<size_t> selected;
    float timeSnap = 0.0f;
    float valueSnap = 0.0f;
    // The key being dragged, or -1. An index rather than a pointer: the curve's key vector can be re-indexed
    // between frames, and a pointer held across one would name something that moved.
    int dragging = -1;
    // Which tangent the drag is moving: 0 for neither, and the values the caller defines for in and out.
    int tangent = 0;
};

// The curve's value at a time, on one channel.
//
// Outside the curve's own range the result is the nearest end key's value rather than zero: a curve that
// evaluated to nothing past its last key would make every widget that shows a value at an arbitrary time
// flicker to nothing at the ends.
[[nodiscard]] NLS_UI_API float EvaluateCurve(const CurveData& curve, double time, size_t channel = 0);

// Moves the selected keys by a time and value delta.
//
// Returns whether anything moved, so a caller can tell a drag that hit an edge from one that did not -- without
// it a host would have to compare the curve before and after, which is what this type exists to avoid.
[[nodiscard]] NLS_UI_API bool MoveCurveKeys(
    CurveData& curve,
    std::span<const size_t> selection,
    double deltaTime,
    float deltaValue,
    size_t channel = 0);
} // namespace NLS::UI
