#include "UI/Panels/SplitterState.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace NLS::UI
{
namespace
{
float RoundToPixelGrid(float value, float scale)
{
    if (scale <= 0.0f)
        scale = 1.0f;
    return std::round(value * scale) / scale;
}
} // namespace

SplitterState SplitterState::FromAbsolute(std::vector<float> realSizes,
    std::vector<float> minSizes, std::vector<float> maxSizes)
{
    SplitterState state;
    state.InitFromAbsolute(std::move(realSizes), std::move(minSizes), std::move(maxSizes));
    return state;
}

SplitterState SplitterState::FromRelative(std::vector<float> relativeSizes,
    std::vector<float> minSizes, std::vector<float> maxSizes, const float splitSize)
{
    SplitterState state;
    state.InitFromRelative(std::move(relativeSizes), std::move(minSizes), std::move(maxSizes), splitSize);
    return state;
}

bool SplitterState::IsValid() const
{
    return !realSizes.empty() && realSizes.size() == minSizes.size() &&
        minSizes.size() == maxSizes.size() && maxSizes.size() == relativeSizes.size();
}

void SplitterState::InitFromAbsolute(std::vector<float> real, std::vector<float> min,
    std::vector<float> max)
{
    realSizes = std::move(real);
    minSizes = std::move(min);
    maxSizes = std::move(max);
    minSizes.resize(realSizes.size(), 0.0f);
    maxSizes.resize(realSizes.size(), 0.0f);
    relativeSizes.resize(realSizes.size(), 0.0f);
    if (!(splitSize > 0.0f))
        splitSize = 10.0f;
    RealToRelativeSizes();
}

void SplitterState::InitFromRelative(std::vector<float> relative, std::vector<float> min,
    std::vector<float> max, const float split)
{
    relativeSizes = std::move(relative);
    minSizes = std::move(min);
    maxSizes = std::move(max);
    minSizes.resize(relativeSizes.size(), 0.0f);
    maxSizes.resize(relativeSizes.size(), 0.0f);
    realSizes.resize(relativeSizes.size(), 0.0f);
    if (split > 0.0f)
        splitSize = split;
    else if (!(splitSize > 0.0f))
        splitSize = 10.0f;
    NormalizeRelativeSizes();
}

void SplitterState::NormalizeRelativeSizes()
{
    if (relativeSizes.empty())
        return;
    float check = 1.0f;
    float total = 0.0f;
    for (const float relative : relativeSizes)
        total += relative;

    if (total <= 0.000001f)
    {
        const float even = 1.0f / static_cast<float>(relativeSizes.size());
        for (float& relative : relativeSizes)
            relative = even;
        return;
    }

    for (std::size_t index = 0u; index < relativeSizes.size(); ++index)
    {
        relativeSizes[index] /= total;
        check -= relativeSizes[index];
    }
    relativeSizes.back() += check;
}

void SplitterState::RealToRelativeSizes()
{
    if (relativeSizes.empty())
        return;
    float total = 0.0f;
    for (const float size : realSizes)
        total += size;

    if (total > 0.001f)
    {
        float check = 1.0f;
        for (std::size_t index = 0u; index < realSizes.size(); ++index)
        {
            relativeSizes[index] = realSizes[index] / total;
            check -= relativeSizes[index];
        }
        relativeSizes.back() += check;
    }
    else
    {
        const float even = 1.0f / static_cast<float>(relativeSizes.size());
        for (float& relative : relativeSizes)
            relative = even;
    }
}

void SplitterState::RelativeToRealSizes(const float totalSpace, const float scale)
{
    if (relativeSizes.empty())
        return;
    float spaceToShare = totalSpace;
    for (std::size_t index = 0u; index < relativeSizes.size(); ++index)
    {
        realSizes[index] = RoundToPixelGrid(relativeSizes[index] * totalSpace, scale);
        if (realSizes[index] < minSizes[index])
            realSizes[index] = minSizes[index];
        spaceToShare -= realSizes[index];
    }

    if (spaceToShare < 0.0f)
    {
        for (std::size_t index = 0u; index < relativeSizes.size(); ++index)
        {
            if (realSizes[index] > minSizes[index])
            {
                const float spaceInThisOne = realSizes[index] - minSizes[index];
                const float spaceToTake = -spaceToShare < spaceInThisOne
                    ? -spaceToShare : spaceInThisOne;
                spaceToShare += spaceToTake;
                realSizes[index] -= spaceToTake;
                if (spaceToShare >= 0.0f)
                    break;
            }
        }
    }

    const std::size_t last = realSizes.size() - 1u;
    realSizes[last] += spaceToShare;
    if (realSizes[last] < minSizes[last])
        realSizes[last] = minSizes[last];
}

void SplitterState::DoSplitter(const std::size_t i1, const std::size_t i2, float diff)
{
    if (i1 >= realSizes.size() || i2 >= realSizes.size())
        return;

    const float h1 = realSizes[i1];
    const float h2 = realSizes[i2];
    float m1 = minSizes[i1];
    float m2 = minSizes[i2];
    const float x1 = maxSizes[i1];
    const float x2 = maxSizes[i2];
    bool diffed = false;

    if (m1 == 0.0f) m1 = 16.0f;
    if (m2 == 0.0f) m2 = 16.0f;

    if (h1 + diff < m1)
    {
        diff -= m1 - h1;
        realSizes[i2] += realSizes[i1] - m1;
        realSizes[i1] = m1;
        if (realSizes[i2] < m2)
        {
            if (i2 + 1u < realSizes.size())
                DoSplitter(i2, i2 + 1u, diff);
            else
                realSizes[i2] = m2;
        }
        if (i1 != 0u)
            DoSplitter(i1 - 1u, i2, diff);
        else
            splitterInitialOffset -= diff;
        diffed = true;
    }
    else if (h2 - diff < m2)
    {
        diff -= h2 - m2;
        realSizes[i1] += realSizes[i2] - m2;
        realSizes[i2] = m2;
        if (realSizes[i1] < m1)
        {
            if (i1 != 0u)
                DoSplitter(i1 - 1u, i2, diff);
            else
                realSizes[i1] = m1;
        }
        if (i2 + 1u < realSizes.size())
            DoSplitter(i1, i2 + 1u, diff);
        else
            splitterInitialOffset -= diff;
        diffed = true;
    }

    if (!diffed)
    {
        if (x1 != 0.0f && h1 + diff > x1)
        {
            diff -= realSizes[i1] - x1;
            realSizes[i2] += realSizes[i1] - x1;
            realSizes[i1] = x1;
            if (i1 != 0u)
                DoSplitter(i1 - 1u, i2, diff);
            else
                splitterInitialOffset -= diff;
            diffed = true;
        }
        else if (x2 != 0.0f && h2 - diff > x2)
        {
            diff -= h2 - x2;
            realSizes[i1] += realSizes[i2] - x2;
            realSizes[i2] = x2;
            if (i2 + 1u < realSizes.size())
                DoSplitter(i1, i2 + 1u, diff);
            else
                splitterInitialOffset -= diff;
            diffed = true;
        }
    }

    if (!diffed)
    {
        realSizes[i1] += diff;
        realSizes[i2] -= diff;
    }
}
} // namespace NLS::UI
