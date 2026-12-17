#include "UI/Core/UIElement.h"
#include "UI/Controls/Label.h"
#include "UI/Controls/Mask.h"
#include "UI/Controls/RectMask2D.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Rendering/UiPaintContext.h"
#include "UI/Rendering/UIDrawSnapshotAdapter.h"
#include "UI/Text/UIFontTextShaper.h"
#include "Jobs/JobSystem.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace
{
using namespace NLS::UI;

class JobSystemScope final
{
public:
    explicit JobSystemScope(const uint32_t workers = 2u)
        : m_owned(!NLS::Base::IsJobSystemInitialized())
    {
        if (!m_owned)
            return;
        NLS::Base::JobSystemConfig config;
        config.workerCount = workers;
        config.backgroundWorkerCount = 1u;
        m_initialized = NLS::Base::TryInitializeJobSystem(config);
    }

    ~JobSystemScope()
    {
        if (m_owned && m_initialized)
            NLS::Base::ShutdownJobSystem();
    }

    [[nodiscard]] bool IsReady() const { return NLS::Base::IsJobSystemInitialized(); }

    JobSystemScope(const JobSystemScope&) = delete;
    JobSystemScope& operator=(const JobSystemScope&) = delete;

private:
    bool m_owned = false;
    bool m_initialized = false;
};

std::unique_ptr<UIElement> MakeBox(const std::string& name, const float width, const float height)
{
    auto box = std::make_unique<UIElement>(UIElementType::Panel, name);
    UILayoutParams layout;
    layout.size = { width, height };
    box->SetLayout(layout);
    box->SetBackgroundColor({ 0.3f, 0.4f, 0.5f, 1.0f });
    return box;
}

std::unique_ptr<Mask> MakeMask(const std::string& name, const float width, const float height,
    const bool showMaskGraphic = false)
{
    auto mask = std::make_unique<Mask>(name);
    UILayoutParams layout;
    layout.size = { width, height };
    mask->SetLayout(layout);
    mask->SetShowMaskGraphic(showMaskGraphic);
    return mask;
}

void ExpectSameLayer(const UIDrawMaskLayer& expected, const UIDrawMaskLayer& actual)
{
    EXPECT_EQ(expected.kind, actual.kind);
    EXPECT_FLOAT_EQ(expected.rect.left, actual.rect.left);
    EXPECT_FLOAT_EQ(expected.rect.top, actual.rect.top);
    EXPECT_FLOAT_EQ(expected.rect.right, actual.rect.right);
    EXPECT_FLOAT_EQ(expected.rect.bottom, actual.rect.bottom);
    EXPECT_FLOAT_EQ(expected.cornerRadii.x, actual.cornerRadii.x);
    EXPECT_FLOAT_EQ(expected.cornerRadii.y, actual.cornerRadii.y);
    EXPECT_FLOAT_EQ(expected.cornerRadii.z, actual.cornerRadii.z);
    EXPECT_FLOAT_EQ(expected.cornerRadii.w, actual.cornerRadii.w);
    EXPECT_FLOAT_EQ(expected.softness, actual.softness);
    EXPECT_EQ(expected.inverted, actual.inverted);
}

std::vector<UIDrawMaskLayer> ResolveStack(const UIDrawSnapshot& snapshot, const uint32_t stackIndex)
{
    std::vector<UIDrawMaskLayer> layers;
    if (stackIndex == UIMaskStackNone || stackIndex >= snapshot.maskStacks.size())
        return layers;
    for (const uint32_t layerIndex : snapshot.maskStacks[stackIndex].layerIndices)
    {
        if (layerIndex < snapshot.maskLayers.size())
            layers.push_back(snapshot.maskLayers[layerIndex]);
    }
    return layers;
}

TEST(MaskTests, AMaskScopeIsStampedOntoTheChildrenBatches)
{
    auto mask = MakeMask("mask", 100.0f, 100.0f);
    mask->AddChild(MakeBox("child", 50.0f, 50.0f));
    mask->LayoutWith({ 100.0f, 100.0f });

    UIDrawSnapshot snapshot;
    mask->BuildDrawSnapshot(snapshot, UIPaintSchedule::Serial);

    // Clear quad, stencil shape and the child's own background.
    ASSERT_EQ(snapshot.batches.size(), 3u);
    ASSERT_EQ(snapshot.maskLayers.size(), 1u);
    ASSERT_EQ(snapshot.maskStacks.size(), 1u);
    EXPECT_EQ(snapshot.maskStacks.front().layerIndices.size(), 1u);
    EXPECT_EQ(snapshot.diagnostics.maskLayerCount, 1u);
    EXPECT_EQ(snapshot.diagnostics.maskStackCount, 1u);

    const auto& clear = snapshot.batches[0];
    EXPECT_TRUE(clear.stencilClear);
    EXPECT_EQ(clear.stencilWriteRef, 0u);
    EXPECT_EQ(clear.maskStackIndex, UIMaskStackNone);

    const auto& write = snapshot.batches[1];
    EXPECT_FALSE(write.stencilClear);
    EXPECT_EQ(write.stencilWriteRef, 1u);
    EXPECT_EQ(write.maskStackIndex, UIMaskStackNone);

    const auto& child = snapshot.batches[2];
    EXPECT_FALSE(child.stencilClear);
    EXPECT_EQ(child.stencilWriteRef, 0u);
    EXPECT_EQ(child.maskStackIndex, 0u);

    const auto& layer = snapshot.maskLayers.front();
    EXPECT_EQ(layer.kind, UIMaskKind::Stencil);
    EXPECT_EQ(layer.stencilDepth, 1u);
    EXPECT_FLOAT_EQ(layer.rect.left, 0.0f);
    EXPECT_FLOAT_EQ(layer.rect.top, 0.0f);
    EXPECT_FLOAT_EQ(layer.rect.right, 100.0f);
    EXPECT_FLOAT_EQ(layer.rect.bottom, 100.0f);
    EXPECT_FALSE(layer.inverted);
}

TEST(MaskTests, NestedMasksBuildAStackAndOnlyTheInnerScopeReachesTheChild)
{
    auto outer = MakeMask("outer", 200.0f, 200.0f);
    auto insideOuter = MakeBox("insideOuter", 40.0f, 40.0f);
    auto inner = MakeMask("inner", 100.0f, 100.0f);
    inner->AddChild(MakeBox("insideInner", 40.0f, 40.0f));
    outer->AddChild(std::move(insideOuter));
    outer->AddChild(std::move(inner));
    outer->LayoutWith({ 200.0f, 200.0f });

    UIDrawSnapshot snapshot;
    outer->BuildDrawSnapshot(snapshot, UIPaintSchedule::Serial);

    ASSERT_EQ(snapshot.maskLayers.size(), 2u);
    ASSERT_EQ(snapshot.maskStacks.size(), 2u);
    EXPECT_EQ(snapshot.maskStacks[0].layerIndices.size(), 1u);
    ASSERT_EQ(snapshot.maskStacks[1].layerIndices.size(), 2u);
    EXPECT_EQ(snapshot.maskStacks[1].layerIndices[0], snapshot.maskStacks[0].layerIndices[0]);
    EXPECT_NE(snapshot.maskStacks[1].layerIndices[1], snapshot.maskStacks[0].layerIndices[0]);

    // outer clear + outer shape + insideOuter, inner shape (no second clear), insideInner.
    ASSERT_EQ(snapshot.batches.size(), 5u);
    EXPECT_TRUE(snapshot.batches[0].stencilClear);
    EXPECT_EQ(snapshot.batches[1].stencilWriteRef, 1u);
    EXPECT_EQ(snapshot.batches[2].maskStackIndex, 0u);
    EXPECT_EQ(snapshot.batches[3].stencilWriteRef, 2u);
    EXPECT_FALSE(snapshot.batches[3].stencilClear);
    EXPECT_EQ(snapshot.batches[3].maskStackIndex, 0u);
    EXPECT_EQ(snapshot.batches[4].maskStackIndex, 1u);

    const auto& outerLayer = snapshot.maskLayers[snapshot.maskStacks[1].layerIndices[0]];
    const auto& innerLayer = snapshot.maskLayers[snapshot.maskStacks[1].layerIndices[1]];
    EXPECT_EQ(outerLayer.stencilDepth, 1u);
    EXPECT_EQ(innerLayer.stencilDepth, 2u);
    EXPECT_FLOAT_EQ(innerLayer.rect.right, 100.0f);
}

TEST(MaskTests, MaskGraphicIsOptionalAndNeverEntersItsOwnStencilScope)
{
    auto hidden = MakeMask("hidden", 100.0f, 100.0f, false);
    hidden->SetBackgroundColor({ 0.8f, 0.4f, 0.2f, 1.0f });
    hidden->AddChild(MakeBox("child", 50.0f, 50.0f));
    hidden->LayoutWith({ 100.0f, 100.0f });

    UIDrawSnapshot hiddenSnapshot;
    hidden->BuildDrawSnapshot(hiddenSnapshot, UIPaintSchedule::Serial);
    ASSERT_EQ(hiddenSnapshot.batches.size(), 3u);
    EXPECT_TRUE(hiddenSnapshot.batches[0].stencilClear);
    EXPECT_EQ(hiddenSnapshot.batches[1].stencilWriteRef, 1u);
    EXPECT_EQ(hiddenSnapshot.batches[2].maskStackIndex, 0u);

    auto shown = MakeMask("shown", 100.0f, 100.0f, true);
    shown->SetBackgroundColor({ 0.8f, 0.4f, 0.2f, 1.0f });
    shown->AddChild(MakeBox("child", 50.0f, 50.0f));
    shown->LayoutWith({ 100.0f, 100.0f });

    UIDrawSnapshot shownSnapshot;
    shown->BuildDrawSnapshot(shownSnapshot, UIPaintSchedule::Serial);
    ASSERT_EQ(shownSnapshot.batches.size(), 4u);
    // The mask's own graphic paints before the stencil scope opens.
    EXPECT_EQ(shownSnapshot.batches[0].maskStackIndex, UIMaskStackNone);
    EXPECT_EQ(shownSnapshot.batches[0].stencilWriteRef, 0u);
    EXPECT_TRUE(shownSnapshot.batches[1].stencilClear);
    EXPECT_EQ(shownSnapshot.batches[2].stencilWriteRef, 1u);
    EXPECT_EQ(shownSnapshot.batches[3].maskStackIndex, 0u);
}

TEST(MaskTests, InvertedMaskCarriesTheInvertedFlag)
{
    auto mask = MakeMask("mask", 100.0f, 100.0f);
    mask->SetInverted(true);
    mask->AddChild(MakeBox("child", 50.0f, 50.0f));
    mask->LayoutWith({ 100.0f, 100.0f });

    UIDrawSnapshot snapshot;
    mask->BuildDrawSnapshot(snapshot, UIPaintSchedule::Serial);
    ASSERT_EQ(snapshot.maskLayers.size(), 1u);
    EXPECT_TRUE(snapshot.maskLayers.front().inverted);
    EXPECT_EQ(snapshot.maskLayers.front().stencilDepth, 1u);
}

TEST(MaskTests, RectMaskClipsChildrenAndRecordsARoundedRectLayer)
{
    auto mask = std::make_unique<RectMask2D>("rectMask");
    UILayoutParams layout;
    layout.size = { 100.0f, 100.0f };
    mask->SetLayout(layout);
    mask->SetPadding({ 10.0f, 20.0f, 30.0f, 40.0f });
    mask->SetCornerRadii({ 4.0f, 3.0f, 2.0f, 1.0f });
    mask->SetSoftness(2.5f);
    mask->AddChild(MakeBox("child", 200.0f, 200.0f));
    mask->LayoutWith({ 100.0f, 100.0f });

    UIDrawSnapshot snapshot;
    mask->BuildDrawSnapshot(snapshot, UIPaintSchedule::Serial);

    ASSERT_EQ(snapshot.maskLayers.size(), 1u);
    ASSERT_EQ(snapshot.batches.size(), 1u);
    ASSERT_LT(snapshot.batches.front().clipIndex, snapshot.clips.size());
    const auto& clip = snapshot.clips[snapshot.batches.front().clipIndex];
    EXPECT_FLOAT_EQ(clip.left, 10.0f);
    EXPECT_FLOAT_EQ(clip.top, 20.0f);
    EXPECT_FLOAT_EQ(clip.right, 70.0f);
    EXPECT_FLOAT_EQ(clip.bottom, 60.0f);

    const auto& layer = snapshot.maskLayers.front();
    EXPECT_EQ(layer.kind, UIMaskKind::Rect);
    EXPECT_FLOAT_EQ(layer.rect.left, 10.0f);
    EXPECT_FLOAT_EQ(layer.rect.top, 20.0f);
    EXPECT_FLOAT_EQ(layer.rect.right, 70.0f);
    EXPECT_FLOAT_EQ(layer.rect.bottom, 60.0f);
    EXPECT_FLOAT_EQ(layer.softness, 2.5f);
    EXPECT_FLOAT_EQ(layer.cornerRadii.x, 4.0f);
    EXPECT_FLOAT_EQ(layer.cornerRadii.y, 3.0f);
    EXPECT_FLOAT_EQ(layer.cornerRadii.z, 2.0f);
    EXPECT_FLOAT_EQ(layer.cornerRadii.w, 1.0f);
    EXPECT_EQ(snapshot.batches.front().maskStackIndex, 0u);
}

TEST(MaskTests, DeferredGlyphsInheritTheMasksStackFromTheirTextRun)
{
    SetUiFontAtlasTextureId(7u, 1u);
    auto mask = MakeMask("mask", 100.0f, 100.0f);
    auto label = std::make_unique<Label>("label");
    UILayoutParams labelLayout;
    labelLayout.size = { 80.0f, 24.0f };
    label->SetLayout(labelLayout);
    label->SetText("Masked");
    mask->AddChild(std::move(label));
    mask->LayoutWith({ 100.0f, 100.0f });

    UIDrawSnapshot snapshot;
    mask->BuildDrawSnapshot(snapshot, UIPaintSchedule::Serial);
    ASSERT_EQ(snapshot.textRuns.size(), 1u);
    ASSERT_NE(snapshot.textRuns.front().maskStackIndex, UIMaskStackNone);
    const auto runMaskStack = snapshot.textRuns.front().maskStackIndex;

    ASSERT_GT(AppendTextQuadGeometry(snapshot, 1u), 0u);
    ASSERT_FALSE(snapshot.batches.empty());
    bool sawGlyphBatch = false;
    for (const auto& batch : snapshot.batches)
    {
        // Mask writes and clears deliberately carry no stack: they must not be clipped by their own stencil test.
        if (batch.stencilWriteRef != 0u || batch.stencilClear)
            continue;
        sawGlyphBatch = true;
        EXPECT_EQ(batch.maskStackIndex, runMaskStack);
    }
    EXPECT_TRUE(sawGlyphBatch);

    ClearUiFontAtlasTextureId();
}

TEST(MaskTests, AdaptedSnapshotPreservesMaskLayersAndStacks)
{
    auto mask = MakeMask("mask", 100.0f, 100.0f);
    mask->AddChild(MakeBox("child", 50.0f, 50.0f));
    mask->LayoutWith({ 100.0f, 100.0f });

    UIDrawSnapshot snapshot;
    mask->BuildDrawSnapshot(snapshot, UIPaintSchedule::Serial);
    const auto adapted = AdaptUIDrawSnapshot(snapshot);
    ASSERT_TRUE(adapted != nullptr);
    ASSERT_EQ(adapted->maskLayers.size(), snapshot.maskLayers.size());
    ASSERT_EQ(adapted->maskStacks.size(), snapshot.maskStacks.size());
    ASSERT_EQ(adapted->drawLists.size(), 1u);
    ASSERT_EQ(adapted->drawLists.front().commands.size(), snapshot.batches.size());
    EXPECT_EQ(adapted->drawLists.front().commands.front().maskStackIndex,
        snapshot.batches.front().maskStackIndex);
}

TEST(MaskTests, AdaptedSnapshotExposesTheInnermostRectLayerForTheShader)
{
    auto mask = std::make_unique<RectMask2D>("rectMask");
    UILayoutParams layout;
    layout.size = { 100.0f, 100.0f };
    mask->SetLayout(layout);
    mask->SetCornerRadii({ 6.0f, 6.0f, 6.0f, 6.0f });
    mask->SetSoftness(1.5f);
    mask->AddChild(MakeBox("child", 50.0f, 50.0f));
    mask->LayoutWith({ 100.0f, 100.0f });

    UIDrawSnapshot snapshot;
    mask->BuildDrawSnapshot(snapshot, UIPaintSchedule::Serial);
    const auto adapted = AdaptUIDrawSnapshot(snapshot);
    ASSERT_TRUE(adapted != nullptr);
    ASSERT_EQ(adapted->drawLists.size(), 1u);
    ASSERT_FALSE(adapted->drawLists.front().commands.empty());
    const uint32_t stackIndex = adapted->drawLists.front().commands.front().maskStackIndex;
    const auto* layer = FindInnermostMaskLayer(*adapted, stackIndex, UIMaskKind::Rect);
    ASSERT_NE(layer, nullptr);
    EXPECT_FLOAT_EQ(layer->cornerRadii.x, 6.0f);
    EXPECT_FLOAT_EQ(layer->softness, 1.5f);
}

TEST(MaskTests, NestedRectInsideStencilOnlyIncrementsTheStencilDepthForTheStencilLayer)
{
    auto outer = MakeMask("stencilMask", 100.0f, 100.0f);
    auto rect = std::make_unique<RectMask2D>("rectMask");
    UILayoutParams rectLayout;
    rectLayout.size = { 80.0f, 80.0f };
    rect->SetLayout(rectLayout);
    rect->AddChild(MakeBox("child", 20.0f, 20.0f));
    outer->AddChild(std::move(rect));
    outer->LayoutWith({ 100.0f, 100.0f });

    UIDrawSnapshot snapshot;
    outer->BuildDrawSnapshot(snapshot, UIPaintSchedule::Serial);

    ASSERT_EQ(snapshot.maskLayers.size(), 2u);
    ASSERT_EQ(snapshot.maskStacks.size(), 2u);
    // The Rect layer shares the stencil depth of its parent; it must not consume a stencil reference.
    const auto& stack = snapshot.maskStacks.back();
    ASSERT_EQ(stack.layerIndices.size(), 2u);
    const auto& stencilLayer = snapshot.maskLayers[stack.layerIndices[0]];
    const auto& rectLayer = snapshot.maskLayers[stack.layerIndices[1]];
    EXPECT_EQ(stencilLayer.kind, UIMaskKind::Stencil);
    EXPECT_EQ(stencilLayer.stencilDepth, 1u);
    EXPECT_EQ(rectLayer.kind, UIMaskKind::Rect);
    EXPECT_EQ(rectLayer.stencilDepth, 0u);
}

TEST(MaskTests, ParallelPaintMergesMaskLayersAndStacksWithoutChangingScopes)
{
    auto root = MakeBox("root", 400.0f, 400.0f);
    for (int maskIndex = 0; maskIndex < 8; ++maskIndex)
    {
        auto mask = MakeMask("mask" + std::to_string(maskIndex), 50.0f, 50.0f);
        for (int boxIndex = 0; boxIndex < 4; ++boxIndex)
            mask->AddChild(MakeBox("box" + std::to_string(maskIndex * 4 + boxIndex), 10.0f, 10.0f));
        root->AddChild(std::move(mask));
    }
    root->LayoutWith({ 400.0f, 400.0f });

    UIDrawSnapshot serial;
    root->BuildDrawSnapshot(serial, UIPaintSchedule::Serial);

    JobSystemScope jobs(2u);
    ASSERT_TRUE(jobs.IsReady());
    UIDrawSnapshot parallel;
    root->BuildDrawSnapshot(parallel, UIPaintSchedule::Auto);
    EXPECT_GT(parallel.diagnostics.parallelPaintJobCount, 0u);

    ASSERT_EQ(serial.batches.size(), parallel.batches.size());
    ASSERT_EQ(serial.maskLayers.size(), parallel.maskLayers.size());
    ASSERT_EQ(serial.maskStacks.size(), parallel.maskStacks.size());
    for (size_t batchIndex = 0u; batchIndex < serial.batches.size(); ++batchIndex)
    {
        EXPECT_EQ(serial.batches[batchIndex].stencilClear, parallel.batches[batchIndex].stencilClear);
        EXPECT_EQ(serial.batches[batchIndex].stencilWriteRef, parallel.batches[batchIndex].stencilWriteRef);
        const auto serialLayers = ResolveStack(serial, serial.batches[batchIndex].maskStackIndex);
        const auto parallelLayers = ResolveStack(parallel, parallel.batches[batchIndex].maskStackIndex);
        ASSERT_EQ(serialLayers.size(), parallelLayers.size());
        for (size_t layerIndex = 0u; layerIndex < serialLayers.size(); ++layerIndex)
            ExpectSameLayer(serialLayers[layerIndex], parallelLayers[layerIndex]);
    }
}

TEST(MaskTests, ImageAlphaMaskWritesATexturedStencilLayer)
{
    auto mask = MakeMask("mask", 100.0f, 80.0f);
    mask->SetMaskType(EMaskType::ImageAlpha);
    mask->SetMaskImage(7u, 3u);
    mask->AddChild(MakeBox("child", 50.0f, 40.0f));
    mask->LayoutWith({ 100.0f, 80.0f });

    UIDrawSnapshot snapshot;
    mask->BuildDrawSnapshot(snapshot);

    ASSERT_EQ(snapshot.maskLayers.size(), 1u);
    EXPECT_EQ(snapshot.maskLayers[0].kind, UIMaskKind::Stencil);
    EXPECT_EQ(snapshot.maskLayers[0].textureId, 7u);
    EXPECT_EQ(snapshot.maskLayers[0].textureGeneration, 3u);

    bool foundWrite = false;
    for (const auto& batch : snapshot.batches)
    {
        if (batch.stencilWriteRef == 0u)
            continue;
        foundWrite = true;
        EXPECT_EQ(batch.textureId, 7u);
    }
    EXPECT_TRUE(foundWrite);
}
}
