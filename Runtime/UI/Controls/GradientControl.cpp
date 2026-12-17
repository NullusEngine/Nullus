#include "UI/Controls/GradientControl.h"

#include <algorithm>
#include <cmath>

namespace NLS::UI
{
namespace
{
    // Linearly interpolates between two colours, alpha included.
    //
    // Alpha is interpolated here because a colour stop carries its own alpha for the preview swatch; the separate
    // alpha stops override it at draw time. Leaving it out would make a colour stop's alpha meaningless.
    [[nodiscard]] NLS::Maths::Color LerpColor(const NLS::Maths::Color& from, const NLS::Maths::Color& to,
        const float amount)
    {
        return NLS::Maths::Color{
            from.r + (to.r - from.r) * amount,
            from.g + (to.g - from.g) * amount,
            from.b + (to.b - from.b) * amount,
            from.a + (to.a - from.a) * amount };
    }

    [[nodiscard]] float SrgbToLinear(const float value)
    {
        return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
    }

    [[nodiscard]] float LinearToSrgb(const float value)
    {
        return value <= 0.0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
    }

    struct OklabColor
    {
        float l = 0.0f;
        float a = 0.0f;
        float b = 0.0f;
    };

    [[nodiscard]] OklabColor ToOklab(const NLS::Maths::Color& color, const bool linearColorSpace)
    {
        const float r = linearColorSpace ? color.r : SrgbToLinear(color.r);
        const float g = linearColorSpace ? color.g : SrgbToLinear(color.g);
        const float b = linearColorSpace ? color.b : SrgbToLinear(color.b);
        const float l = std::cbrt(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
        const float m = std::cbrt(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
        const float s = std::cbrt(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
        return {
            0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s,
            1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
            0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s};
    }

    [[nodiscard]] NLS::Maths::Color FromOklab(const OklabColor& color, const float alpha,
        const bool linearColorSpace)
    {
        const float l = color.l + 0.3963377774f * color.a + 0.2158037573f * color.b;
        const float m = color.l - 0.1055613458f * color.a - 0.0638541728f * color.b;
        const float s = color.l - 0.0894841775f * color.a - 1.2914855480f * color.b;
        const float l3 = l * l * l;
        const float m3 = m * m * m;
        const float s3 = s * s * s;
        float r = 4.0767416621f * l3 - 3.3077115913f * m3 + 0.2309699292f * s3;
        float g = -1.2684380046f * l3 + 2.6097574011f * m3 - 0.3413193965f * s3;
        float b = -0.0041960863f * l3 - 0.7034186147f * m3 + 1.7076147010f * s3;
        if (!linearColorSpace)
        {
            r = LinearToSrgb(r);
            g = LinearToSrgb(g);
            b = LinearToSrgb(b);
        }
        return {r, g, b, alpha};
    }

    [[nodiscard]] NLS::Maths::Color LerpPerceptual(const NLS::Maths::Color& from,
        const NLS::Maths::Color& to, const float amount, const bool linearColorSpace)
    {
        const auto left = ToOklab(from, linearColorSpace);
        const auto right = ToOklab(to, linearColorSpace);
        const OklabColor blend{
            left.l + (right.l - left.l) * amount,
            left.a + (right.a - left.a) * amount,
            left.b + (right.b - left.b) * amount};
        const float alpha = from.a + (to.a - from.a) * amount;
        return FromOklab(blend, alpha, linearColorSpace);
    }
}

NLS::Maths::Color EvaluateGradient(const GradientData& gradient, const float time)
{
    // No colour stops: white and opaque. There is no colour to show, and a transparent or black result would be a
    // claim about content the gradient does not have.
    if (gradient.colors.empty())
        return NLS::Maths::Color{ 1.0f, 1.0f, 1.0f, 1.0f };

    // Before the first stop and after the last, the gradient is the end colour rather than extrapolated: a gradient
    // is defined between its stops, and extrapolating one would invent colours outside the range the author
    // specified.
    const float clampedTime = (std::max)(0.0f, (std::min)(time, 1.0f));

    if (clampedTime <= gradient.colors.front().time)
    {
        auto colour = gradient.colors.front().color;
        // The alpha row still applies: a caller that gave the gradient alpha stops expects them honoured even at a
        // time that only reaches the first colour stop.
        for (const auto& key : gradient.alphas)
        {
            if (clampedTime <= key.time)
            {
                colour.a = key.alpha;
                return colour;
            }
        }
        if (!gradient.alphas.empty())
            colour.a = gradient.alphas.back().alpha;
        return colour;
    }

    if (clampedTime >= gradient.colors.back().time)
    {
        auto colour = gradient.colors.back().color;
        if (!gradient.alphas.empty())
            colour.a = gradient.alphas.back().alpha;
        return colour;
    }

    // The pair the time falls between. Linear search rather than a binary one: a gradient has a handful of stops, and
    // a search that assumes sorted order would have to be trusted to be sorted -- which the control guarantees but a
    // caller constructing the data directly might not.
    for (size_t index = 1u; index < gradient.colors.size(); ++index)
    {
        const auto& previous = gradient.colors[index - 1u];
        const auto& next = gradient.colors[index];

        if (clampedTime > next.time)
            continue;

        const float span = next.time - previous.time;
        // Two stops at the same time: the later one wins rather than dividing by zero. That is what an author who
        // placed two stops on one frame asked for -- a hard edge.
        const float amount = span > 0.0f ? (clampedTime - previous.time) / span : 1.0f;

        auto colour = gradient.mode == 1
            ? (clampedTime < next.time ? previous.color : next.color)
            : gradient.mode == 2
                ? LerpPerceptual(previous.color, next.color, amount, gradient.colorSpace == 1)
                : LerpColor(previous.color, next.color, amount);

        // The alpha row, evaluated the same way, then overriding the colour stops' own alpha.
        if (!gradient.alphas.empty())
        {
            if (clampedTime <= gradient.alphas.front().time)
            {
                colour.a = gradient.alphas.front().alpha;
            }
            else if (clampedTime >= gradient.alphas.back().time)
            {
                colour.a = gradient.alphas.back().alpha;
            }
            else
            {
                for (size_t alphaIndex = 1u; alphaIndex < gradient.alphas.size(); ++alphaIndex)
                {
                    const auto& alphaPrevious = gradient.alphas[alphaIndex - 1u];
                    const auto& alphaNext = gradient.alphas[alphaIndex];
                    if (clampedTime > alphaNext.time)
                        continue;

                    const float alphaSpan = alphaNext.time - alphaPrevious.time;
                    const float alphaAmount = alphaSpan > 0.0f
                        ? (clampedTime - alphaPrevious.time) / alphaSpan
                        : 1.0f;
                    colour.a = gradient.mode == 1
                        ? (clampedTime < alphaNext.time ? alphaPrevious.alpha : alphaNext.alpha)
                        : alphaPrevious.alpha + (alphaNext.alpha - alphaPrevious.alpha) * alphaAmount;
                    break;
                }
            }
        }

        return colour;
    }

    // Unreachable for a sorted gradient: the loop returns at the first pair the time falls inside, and the two
    // early returns above cover everything outside the range. Kept as the last stop so a caller with unsorted data
    // gets its end colour rather than undefined behaviour.
    return gradient.colors.back().color;
}

float GradientTimeToTrack(const float time, const float trackLength)
{
    if (trackLength <= 0.0f)
        return 0.0f;

    // A stop outside its own track is clamped into it: a stop at time 1.2 is drawn at the right edge, which is what
    // lets the user grab it and drag it back in.
    return (std::max)(0.0f, (std::min)(time, 1.0f)) * trackLength;
}

float GradientTrackToTime(const float position, const float trackLength)
{
    if (trackLength <= 0.0f)
        return 0.0f;

    const float time = position / trackLength;
    return (std::max)(0.0f, (std::min)(time, 1.0f));
}

GradientControl::GradientControl() = default;
GradientControl::~GradientControl() = default;

void GradientControl::Synchronize(const GradientData& gradient)
{
    m_data = gradient;

    // The stops are sorted here rather than only where the control adds them, because a caller can construct the data
    // directly and a gradient whose stops are not in order interpolates across the wrong pair.
    SortStops();

    // A selection past the end is dropped rather than clamped: the stop it named was removed, and selecting a
    // different one on the caller's behalf would be an edit it did not make.
    if (m_state.color >= static_cast<int32_t>(m_data.colors.size()))
        m_state.color = -1;
    if (m_state.alpha >= static_cast<int32_t>(m_data.alphas.size()))
        m_state.alpha = -1;
}

void GradientControl::SortStops()
{
    std::stable_sort(m_data.colors.begin(), m_data.colors.end(),
        [](const GradientColorKey& left, const GradientColorKey& right) { return left.time < right.time; });
    std::stable_sort(m_data.alphas.begin(), m_data.alphas.end(),
        [](const GradientAlphaKey& left, const GradientAlphaKey& right) { return left.time < right.time; });
}

ControlResult GradientControl::OnPointerDownOnColor(const int32_t index, const float time)
{
    ControlResult result{};

    const float clampedTime = (std::max)(0.0f, (std::min)(time, 1.0f));

    if (index < 0 || index >= static_cast<int32_t>(m_data.colors.size()))
    {
        // A press on the track rather than on a stop adds one. This is how a gradient grows past its first colour;
        // a control that only allowed dragging existing stops could never gain a second.
        GradientColorKey key;
        key.time = clampedTime;
        key.color = EvaluateGradient(m_data, clampedTime);
        m_data.colors.push_back(key);
        SortStops();

        // The new stop's index after sorting, which is not the end of the array unless it landed beyond the last
        // existing stop.
        m_state.color = 0;
        for (size_t found = 0u; found < m_data.colors.size(); ++found)
        {
            if (m_data.colors[found].time == clampedTime)
                m_state.color = static_cast<int32_t>(found);
        }

        result.started = true;
        result.active = true;
        result.changed = true;
        m_state.dirty = true;
        return result;
    }

    m_state.color = index;
    m_data.colors[index].time = clampedTime;

    result.started = true;
    result.active = true;
    result.changed = true;
    m_state.dirty = true;
    return result;
}

ControlResult GradientControl::OnPointerDownOnAlpha(const int32_t index, const float time)
{
    ControlResult result{};

    const float clampedTime = (std::max)(0.0f, (std::min)(time, 1.0f));

    if (index < 0 || index >= static_cast<int32_t>(m_data.alphas.size()))
    {
        GradientAlphaKey key;
        key.time = clampedTime;
        key.alpha = EvaluateGradient(m_data, clampedTime).a;
        m_data.alphas.push_back(key);
        SortStops();

        m_state.alpha = 0;
        for (size_t found = 0u; found < m_data.alphas.size(); ++found)
        {
            if (m_data.alphas[found].time == clampedTime)
                m_state.alpha = static_cast<int32_t>(found);
        }

        result.started = true;
        result.active = true;
        result.changed = true;
        m_state.dirty = true;
        return result;
    }

    m_state.alpha = index;
    m_data.alphas[index].time = clampedTime;

    result.started = true;
    result.active = true;
    result.changed = true;
    m_state.dirty = true;
    return result;
}

ControlResult GradientControl::OnPointerMove(const float time)
{
    ControlResult result{};

    const float clampedTime = (std::max)(0.0f, (std::min)(time, 1.0f));

    // Which row is being dragged, decided by the selection rather than by a parameter: the press recorded it, and
    // asking the caller to repeat it every move is how the two get out of step.
    if (m_state.color >= 0 && m_state.color < static_cast<int32_t>(m_data.colors.size()))
    {
        m_data.colors[m_state.color].time = clampedTime;
        SortStops();

        // Sorting can move the dragged stop, so the selection follows it -- otherwise the next move would edit a
        // different stop than the one the pointer is holding.
        for (size_t found = 0u; found < m_data.colors.size(); ++found)
        {
            if (m_data.colors[found].time == clampedTime)
                m_state.color = static_cast<int32_t>(found);
        }

        result.changed = true;
        result.active = true;
        m_state.dirty = true;
        return result;
    }

    if (m_state.alpha >= 0 && m_state.alpha < static_cast<int32_t>(m_data.alphas.size()))
    {
        m_data.alphas[m_state.alpha].time = clampedTime;
        SortStops();

        for (size_t found = 0u; found < m_data.alphas.size(); ++found)
        {
            if (m_data.alphas[found].time == clampedTime)
                m_state.alpha = static_cast<int32_t>(found);
        }

        result.changed = true;
        result.active = true;
        m_state.dirty = true;
        return result;
    }

    return result;
}

ControlResult GradientControl::OnPointerUp()
{
    ControlResult result{};

    if (m_state.color < 0 && m_state.alpha < 0)
        return result;

    result.changed = true;
    result.completed = true;
    result.active = true;

    // The selection is kept rather than cleared: which stop is selected is what the editor shows, and dropping it on
    // release would make the selection disappear the moment the user let go.
    return result;
}

ControlResult GradientControl::OnPointerCancel()
{
    ControlResult result{};

    if (m_state.color < 0 && m_state.alpha < 0)
        return result;

    // A cancel reports neither changed nor completed. The edits the drag already made stay -- undoing them would
    // discard a gesture the user made on purpose -- but the caller must not treat it as a commit.
    result.canceled = true;
    result.active = true;
    return result;
}

ControlResult GradientControl::RemoveColor(const int32_t index)
{
    ControlResult result{};

    // The last colour stop is refused rather than removed. A gradient with no stops has no colour, and
    // EvaluateGradient would answer with white -- a value the author did not choose.
    if (m_data.colors.size() <= 1u)
        return result;
    if (index < 0 || index >= static_cast<int32_t>(m_data.colors.size()))
        return result;

    m_data.colors.erase(m_data.colors.begin() + index);

    if (m_state.color == index)
        m_state.color = -1;
    else if (m_state.color > index)
        --m_state.color;

    result.changed = true;
    result.completed = true;
    m_state.dirty = true;
    return result;
}

ControlResult GradientControl::RemoveAlpha(const int32_t index)
{
    ControlResult result{};

    // An alpha row may become empty: no alpha stops means the colour stops' own alpha applies, which is a meaningful
    // gradient rather than a broken one.
    if (index < 0 || index >= static_cast<int32_t>(m_data.alphas.size()))
        return result;

    m_data.alphas.erase(m_data.alphas.begin() + index);

    if (m_state.alpha == index)
        m_state.alpha = -1;
    else if (m_state.alpha > index)
        --m_state.alpha;

    result.changed = true;
    result.completed = true;
    m_state.dirty = true;
    return result;
}

ControlResult GradientControl::SetOpen(const bool open)
{
    ControlResult result{};

    if (m_open == open)
        return result;

    m_open = open;
    m_state.wasOpen = open;

    result.changed = true;
    result.active = true;
    return result;
}

void GradientControl::SetState(const GradientState& state)
{
    m_state = state;
    m_open = state.wasOpen;
}

NLS::Maths::Color GradientControl::Evaluate(const float time) const
{
    return EvaluateGradient(m_data, time);
}
} // namespace NLS::UI
