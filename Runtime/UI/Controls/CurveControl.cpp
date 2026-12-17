#include "UI/Controls/CurveControl.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace NLS::UI
{
float CurveViewport::X(const double time, const float width) const
{
    const double span = timeMax - timeMin;
    if (span == 0.0)
        return 0.0f;
    return static_cast<float>((time - timeMin) / span) * width;
}

float CurveViewport::Y(const float value, const float height) const
{
    // Inverted: a larger value sits nearer the top of the box, which is how a graph reads. A viewport that mapped
    // value up as y up would draw the curve upside down.
    const float span = valueMax - valueMin;
    if (span == 0.0f)
        return 0.0f;
    return (1.0f - (value - valueMin) / span) * height;
}

double CurveViewport::Time(const float x, const float width) const
{
    return timeMin + x / (std::max)(1.0f, width) * (timeMax - timeMin);
}

float CurveViewport::Value(const float y, const float height) const
{
    return valueMin + (1.0f - y / (std::max)(1.0f, height)) * (valueMax - valueMin);
}

void CurveViewport::Zoom(const double time, const float value, const float factor)
{
    // The point under the pointer stays put. Zooming about the range's midpoint instead would make the curve
    // slide away from the pointer as the user scrolled, which reads as the view fighting the gesture.
    const double span = (timeMax - timeMin) * factor;
    const float range = (valueMax - valueMin) * factor;

    timeMin = time - (time - timeMin) * factor;
    timeMax = timeMin + span;
    valueMin = value - (value - valueMin) * factor;
    valueMax = valueMin + range;
}

float EvaluateCurve(const CurveData& curve, double time, const size_t channel)
{
    if (curve.keys.empty())
        return 0.0f;

    // Wrapping is applied before the key lookup, so the search below only ever sees a time inside the range.
    if (curve.wrap && curve.keys.size() > 1u)
    {
        const double first = curve.keys.front().time;
        const double last = curve.keys.back().time;
        const double span = last - first;
        const int mode = time < first ? curve.preWrap : curve.postWrap;
        // 2 is repeat, 4 is ping-pong. Any other mode leaves the time alone, which is what "clamp" means here:
        // the search then lands on the end key and returns its value.
        if (span > 0.0 && (time < first || time > last) && (mode == 2 || mode == 4))
        {
            const double period = span * (mode == 4 ? 2.0 : 1.0);
            double offset = std::fmod(time - first, period);
            if (offset < 0.0)
                offset += period;
            time = first + (mode == 4 && offset > span ? period - offset : offset);
        }
    }

    const size_t index = channel % 4u;
    if (time <= curve.keys.front().time)
        return curve.keys.front().value[index];

    for (size_t i = 1u; i < curve.keys.size(); ++i)
    {
        const auto& a = curve.keys[i - 1u];
        const auto& b = curve.keys[i];

        // Keys out of order are a broken curve rather than an empty one, so the later key's value is what the
        // segment from it resolves to. Skipping them would silently interpolate across a gap.
        if (time > b.time)
            continue;

        const double dt = b.time - a.time;
        if (dt <= 0.0)
            return b.value[index];

        const float t = static_cast<float>((time - a.time) / dt);

        // Interpolation 0 is the linear mode; every other value is a cubic. Stated as an explicit case rather
        // than a flag because a curve authored in another tool can carry modes this build does not name.
        if (a.interpolation == 0)
            return a.value[index] + (b.value[index] - a.value[index]) * t;

        // An infinite tangent is how a step is expressed: the handles are vertical, so the segment holds the
        // outgoing value until the next key.
        if (std::isinf(a.outTangent[index]) || std::isinf(b.inTangent[index]))
            return a.value[index];

        float u = t;

        const bool weighted = curve.weights && ((a.weightedMode & 2) != 0 || (b.weightedMode & 1) != 0);
        const float wa = (a.weightedMode & 2) != 0 ? std::clamp(a.outWeight, 0.0001f, 0.9999f) : 1.0f / 3.0f;
        const float wb = (b.weightedMode & 1) != 0 ? std::clamp(b.inWeight, 0.0001f, 0.9999f) : 1.0f / 3.0f;

        if (weighted)
        {
            // Normalized time weights make x(u) non-monotonic in u across the segment, so the curve is sampled by
            // inverting x rather than by using t directly. A sampler that did not invert would place keys at the
            // wrong times wherever a weight differs from a third.
            float low = 0.0f;
            float high = 1.0f;
            for (int n = 0; n < 24; ++n)
            {
                u = (low + high) * 0.5f;
                const float x = 3.0f * (1.0f - u) * (1.0f - u) * u * wa +
                    3.0f * (1.0f - u) * u * u * (1.0f - wb) + u * u * u;
                if (x < t)
                    low = u;
                else
                    high = u;
            }
            return (1.0f - u) * (1.0f - u) * (1.0f - u) * a.value[index] +
                3.0f * (1.0f - u) * (1.0f - u) * u *
                    (a.value[index] + a.outTangent[index] * static_cast<float>(dt) * wa) +
                3.0f * (1.0f - u) * u * u *
                    (b.value[index] - b.inTangent[index] * static_cast<float>(dt) * wb) +
                u * u * u * b.value[index];
        }

        // The unweighted cubic, which is the standard Hermite form with the handles at a third of the segment.
        return (2.0f * t * t * t - 3.0f * t * t + 1.0f) * a.value[index] +
            (t * t * t - 2.0f * t * t + t) * static_cast<float>(dt) * a.outTangent[index] +
            (-2.0f * t * t * t + 3.0f * t * t) * b.value[index] +
            (t * t * t - t * t) * static_cast<float>(dt) * b.inTangent[index];
    }

    return curve.keys.back().value[index];
}

bool MoveCurveKeys(
    CurveData& curve,
    const std::span<const size_t> selection,
    double deltaTime,
    const float deltaValue,
    const size_t channel)
{
    if (selection.empty() || channel >= curve.channels || !std::isfinite(deltaTime) ||
        !std::isfinite(deltaValue))
    {
        return false;
    }

    // A key may not move past its neighbours, so the delta is clamped to what the closest unselected neighbour
    // on either side allows. The epsilon keeps two keys from landing on the same time, which would make the
    // segment between them zero-length and the curve unevaluable there.
    double minimum = -std::numeric_limits<double>::max();
    double maximum = std::numeric_limits<double>::max();

    const auto isSelected = [&selection](const size_t index)
    {
        return std::find(selection.begin(), selection.end(), index) != selection.end();
    };

    for (const auto index : selection)
    {
        if (index >= curve.keys.size())
            return false;

        // Only the first key of a selected run is constrained by the key before it: two selected neighbours move
        // together, so the gap between them does not change.
        if (index != 0u && !isSelected(index - 1u))
            minimum = (std::max)(minimum, curve.keys[index - 1u].time - curve.keys[index].time + 1e-6);
        if (index + 1u < curve.keys.size() && !isSelected(index + 1u))
            maximum = (std::min)(maximum, curve.keys[index + 1u].time - curve.keys[index].time - 1e-6);
    }

    if (minimum > maximum)
        return false;

    deltaTime = std::clamp(deltaTime, minimum, maximum);
    for (const auto index : selection)
    {
        curve.keys[index].time += deltaTime;
        curve.keys[index].value[channel] += deltaValue;
    }

    return deltaTime != 0.0 || deltaValue != 0.0f;
}
} // namespace NLS::UI
