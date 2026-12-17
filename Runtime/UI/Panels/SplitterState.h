#pragma once

#include "UI/UIDef.h"

#include <vector>

namespace NLS::UI
{
// Port of SplitterState: pixel sizes plus the min/max constraints a splitter drag has to
// respect. SplitView keeps the mapping between this state and its flexible children; fixed chrome
// is laid out outside the state.
class NLS_UI_API SplitterState
{
public:
    SplitterState() = default;

    static SplitterState FromAbsolute(std::vector<float> realSizes,
        std::vector<float> minSizes = {}, std::vector<float> maxSizes = {});
    static SplitterState FromRelative(std::vector<float> relativeSizes,
        std::vector<float> minSizes = {}, std::vector<float> maxSizes = {}, float splitSize = 0.0f);

    [[nodiscard]] bool IsValid() const;

    void NormalizeRelativeSizes();
    void RealToRelativeSizes();
    void RelativeToRealSizes(float totalSpace, float scale);

    // Moves the splitter between i1 and i2 by diff, recursively pushing constraints into the
    // neighbouring children the way SplitterState does.
    void DoSplitter(size_t i1, size_t i2, float diff);

    std::vector<float> realSizes;
    std::vector<float> relativeSizes;
    std::vector<float> minSizes;
    std::vector<float> maxSizes;
    float splitterInitialOffset = 0.0f;
    size_t currentActiveSplitter = static_cast<size_t>(-1);
    float splitSize = 10.0f;
    float lastTotalSize = 0.0f;

private:
    void InitFromAbsolute(std::vector<float> real, std::vector<float> min, std::vector<float> max);
    void InitFromRelative(std::vector<float> relative, std::vector<float> min, std::vector<float> max,
        float splitSize);
};
} // namespace NLS::UI
