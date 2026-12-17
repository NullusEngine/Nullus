#include "UI/Core/UIElement.h"
#include "UI/Controls/Label.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Rendering/UiPaintContext.h"
#include "UI/Layout/UICommon.h"
#include "Jobs/JobSystem.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace
{
using namespace NLS::UI;

// Owns the shared job system only when the test process did not already have one. The production entry point enables
// parallel painting automatically once a scheduler is initialized, so the test needs a scheduler to exercise it.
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

std::unique_ptr<UIElement> BuildPaintTree()
{
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    UILayoutParams rootLayout;
    rootLayout.mode = UILayoutMode::Stack;
    rootLayout.direction = UIStackDirection::Vertical;
    rootLayout.size = { 400.0f, 400.0f };
    root->SetLayout(rootLayout);
    root->SetBackgroundColor({ 0.10f, 0.10f, 0.10f, 1.0f });

    for (int rowIndex = 0; rowIndex < 8; ++rowIndex)
    {
        auto row = std::make_unique<UIElement>(UIElementType::Panel, "row" + std::to_string(rowIndex));
        UILayoutParams rowLayout;
        rowLayout.mode = UILayoutMode::Stack;
        rowLayout.direction = UIStackDirection::Horizontal;
        rowLayout.size = { 400.0f, 48.0f };
        row->SetLayout(rowLayout);
        row->SetBackgroundColor({ 0.1f + 0.1f * static_cast<float>(rowIndex), 0.2f, 0.4f, 1.0f });

        for (int cellIndex = 0; cellIndex < 5; ++cellIndex)
        {
            auto label = std::make_unique<Label>("cell" + std::to_string(rowIndex * 5 + cellIndex));
            UILayoutParams cellLayout;
            cellLayout.size = { 80.0f, 48.0f };
            label->SetLayout(cellLayout);
            label->SetBackgroundColor({
                0.2f, 0.3f + 0.05f * static_cast<float>(rowIndex), 0.6f, 1.0f });
            label->SetText("r" + std::to_string(rowIndex) + "c" + std::to_string(cellIndex));
            row->AddChild(std::move(label));
        }

        root->AddChild(std::move(row));
    }

    root->LayoutWith({ 400.0f, 400.0f });
    return root;
}

const UIClipRect* ResolveClip(const UIDrawSnapshot& snapshot, const uint32_t clipIndex)
{
    if (clipIndex == UIClipIndexNone || clipIndex >= snapshot.clips.size())
        return nullptr;
    return &snapshot.clips[clipIndex];
}

void ExpectSameBatchOrder(const UIDrawSnapshot& serial, const UIDrawSnapshot& parallel)
{
    ASSERT_EQ(serial.batches.size(), parallel.batches.size());
    for (size_t index = 0u; index < serial.batches.size(); ++index)
    {
        const auto& left = serial.batches[index];
        const auto& right = parallel.batches[index];
        EXPECT_EQ(left.firstVertex, right.firstVertex);
        EXPECT_EQ(left.vertexCount, right.vertexCount);
        EXPECT_EQ(left.firstIndex, right.firstIndex);
        EXPECT_EQ(left.indexCount, right.indexCount);
        EXPECT_EQ(left.textureId, right.textureId);
        EXPECT_EQ(left.sortKey, right.sortKey);
        EXPECT_EQ(left.renderKey, right.renderKey);

        const auto* leftClip = ResolveClip(serial, left.clipIndex);
        const auto* rightClip = ResolveClip(parallel, right.clipIndex);
        ASSERT_EQ(leftClip != nullptr, rightClip != nullptr);
        if (leftClip != nullptr && rightClip != nullptr)
        {
            EXPECT_FLOAT_EQ(leftClip->left, rightClip->left);
            EXPECT_FLOAT_EQ(leftClip->top, rightClip->top);
            EXPECT_FLOAT_EQ(leftClip->right, rightClip->right);
            EXPECT_FLOAT_EQ(leftClip->bottom, rightClip->bottom);
        }
    }
}

void ExpectSameSnapshot(const UIDrawSnapshot& serial, const UIDrawSnapshot& parallel)
{
    ASSERT_EQ(serial.vertices.size(), parallel.vertices.size());
    for (size_t index = 0u; index < serial.vertices.size(); ++index)
    {
        const auto& left = serial.vertices[index];
        const auto& right = parallel.vertices[index];
        EXPECT_FLOAT_EQ(left.position[0], right.position[0]);
        EXPECT_FLOAT_EQ(left.position[1], right.position[1]);
        EXPECT_FLOAT_EQ(left.color[0], right.color[0]);
        EXPECT_FLOAT_EQ(left.color[1], right.color[1]);
        EXPECT_FLOAT_EQ(left.color[2], right.color[2]);
        EXPECT_FLOAT_EQ(left.color[3], right.color[3]);
    }

    ASSERT_EQ(serial.indices.size(), parallel.indices.size());
    for (size_t index = 0u; index < serial.indices.size(); ++index)
        EXPECT_EQ(serial.indices[index], parallel.indices[index]);

    ExpectSameBatchOrder(serial, parallel);

    ASSERT_EQ(serial.textRuns.size(), parallel.textRuns.size());
    for (size_t index = 0u; index < serial.textRuns.size(); ++index)
    {
        const auto& left = serial.textRuns[index];
        const auto& right = parallel.textRuns[index];
        EXPECT_EQ(left.text, right.text);
        EXPECT_EQ(left.renderKey, right.renderKey);
        EXPECT_EQ(left.batchAnchor, right.batchAnchor);
        EXPECT_FLOAT_EQ(left.x, right.x);
        EXPECT_FLOAT_EQ(left.y, right.y);
        EXPECT_FLOAT_EQ(left.width, right.width);
        EXPECT_FLOAT_EQ(left.height, right.height);

        const auto* leftClip = ResolveClip(serial, left.clipIndex);
        const auto* rightClip = ResolveClip(parallel, right.clipIndex);
        ASSERT_EQ(leftClip != nullptr, rightClip != nullptr);
        if (leftClip != nullptr && rightClip != nullptr)
        {
            EXPECT_FLOAT_EQ(leftClip->left, rightClip->left);
            EXPECT_FLOAT_EQ(leftClip->top, rightClip->top);
            EXPECT_FLOAT_EQ(leftClip->right, rightClip->right);
            EXPECT_FLOAT_EQ(leftClip->bottom, rightClip->bottom);
        }
    }

    EXPECT_EQ(serial.diagnostics.nodeCount, parallel.diagnostics.nodeCount);
    EXPECT_EQ(serial.diagnostics.visibleNodeCount, parallel.diagnostics.visibleNodeCount);
    EXPECT_EQ(serial.diagnostics.batchCount, parallel.diagnostics.batchCount);
    EXPECT_EQ(serial.diagnostics.textRunCount, parallel.diagnostics.textRunCount);
}

TEST(ParallelPaintTests, WideChildListMatchesTheSerialWalk)
{
    auto root = BuildPaintTree();

    UIDrawSnapshot serial;
    root->BuildDrawSnapshot(serial, UIPaintSchedule::Serial);
    ASSERT_GT(serial.batches.size(), 0u);
    EXPECT_EQ(serial.diagnostics.parallelPaintJobCount, 0u);

    JobSystemScope jobs(2u);
    ASSERT_TRUE(jobs.IsReady());

    UIDrawSnapshot parallel;
    root->BuildDrawSnapshot(parallel, UIPaintSchedule::Auto);
    ASSERT_GT(parallel.batches.size(), 0u);
    EXPECT_GT(parallel.diagnostics.parallelPaintJobCount, 0u);
    ExpectSameSnapshot(serial, parallel);
}

TEST(ParallelPaintTests, ParallelWalkKeepsZIndexPaintOrder)
{
    auto root = BuildPaintTree();
    auto* firstRow = root->FindByName("row0");
    auto* secondRow = root->FindByName("row1");
    ASSERT_NE(firstRow, nullptr);
    ASSERT_NE(secondRow, nullptr);

    auto raise = firstRow->GetStyle();
    raise.zIndex = 2;
    firstRow->SetStyle(raise);
    auto lower = secondRow->GetStyle();
    lower.zIndex = -1;
    secondRow->SetStyle(lower);

    UIDrawSnapshot serial;
    root->BuildDrawSnapshot(serial, UIPaintSchedule::Serial);

    JobSystemScope jobs(2u);
    ASSERT_TRUE(jobs.IsReady());

    UIDrawSnapshot parallel;
    root->BuildDrawSnapshot(parallel, UIPaintSchedule::Auto);
    EXPECT_GT(parallel.diagnostics.parallelPaintJobCount, 0u);
    // The merged child snapshots are appended in paint order, so a z-index reorder must survive the split.
    ExpectSameSnapshot(serial, parallel);
}

TEST(ParallelPaintTests, SerialScheduleStaysSerialEvenWithAJobSystem)
{
    auto root = BuildPaintTree();

    JobSystemScope jobs(2u);
    ASSERT_TRUE(jobs.IsReady());

    UIDrawSnapshot autoSnapshot;
    root->BuildDrawSnapshot(autoSnapshot, UIPaintSchedule::Auto);
    EXPECT_GT(autoSnapshot.diagnostics.parallelPaintJobCount, 0u);

    UIDrawSnapshot serialSnapshot;
    root->BuildDrawSnapshot(serialSnapshot, UIPaintSchedule::Serial);
    EXPECT_EQ(serialSnapshot.diagnostics.parallelPaintJobCount, 0u);
    ExpectSameSnapshot(serialSnapshot, autoSnapshot);
}
}
