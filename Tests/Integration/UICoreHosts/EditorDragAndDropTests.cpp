#include "UI/EditorDragAndDrop.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <string>
#include <vector>

namespace NLS::Editor
{
namespace
{
EditorAssetDragPayload MakePayload(const char* path)
{
    EditorAssetDragPayload payload{};
    std::snprintf(payload.assetPath, sizeof(payload.assetPath), "%s", path);
    return payload;
}
} // namespace

// DragAndDrop stays a candidate until the pointer moves past the drag threshold. A press
// and release without movement belongs to the panel's click handling, not to a drop.
TEST(EditorDragAndDropTests, AClickWithoutMovementNeverStartsADrag)
{
    EditorDragAndDrop drag;
    int dragOverCalls = 0;
    int dropCalls = 0;
    drag.SetHandlers(
        [&dragOverCalls](const EditorAssetDragPayload*, NLS::Maths::Vector2)
        {
            ++dragOverCalls;
            return DragVisualMode::None;
        },
        [&dropCalls](const EditorAssetDragPayload&, NLS::Maths::Vector2)
        {
            ++dropCalls;
            return DragVisualMode::Copy;
        });

    drag.Begin(MakePayload("Assets/Thing.prefab"), {100.0f, 100.0f});
    drag.Update({101.0f, 101.0f}, true);
    EXPECT_TRUE(drag.HasCandidate());
    EXPECT_FALSE(drag.IsDragging());

    drag.Update({101.0f, 101.0f}, false);
    EXPECT_FALSE(drag.HasCandidate());
    EXPECT_EQ(dropCalls, 0);
    EXPECT_EQ(dragOverCalls, 1); // the null payload clears listeners
}

TEST(EditorDragAndDropTests, MovingPastTheThresholdStartsAndCommitsTheDrag)
{
    EditorDragAndDrop drag;
    const EditorAssetDragPayload* lastPayload = nullptr;
    NLS::Maths::Vector2 lastPosition{};
    int dropCalls = 0;
    drag.SetHandlers(
        [&lastPayload, &lastPosition](const EditorAssetDragPayload* payload, NLS::Maths::Vector2 position)
        {
            lastPayload = payload;
            lastPosition = position;
            return payload != nullptr ? DragVisualMode::Copy : DragVisualMode::None;
        },
        [&dropCalls](const EditorAssetDragPayload& payload, NLS::Maths::Vector2 position)
        {
            ++dropCalls;
            EXPECT_STREQ(payload.assetPath, "Assets/Thing.prefab");
            EXPECT_FLOAT_EQ(position.x, 140.0f);
            return DragVisualMode::Copy;
        });

    drag.Begin(MakePayload("Assets/Thing.prefab"), {100.0f, 100.0f});
    drag.Update({120.0f, 100.0f}, true);
    EXPECT_TRUE(drag.IsDragging());
    ASSERT_NE(lastPayload, nullptr);
    EXPECT_STREQ(lastPayload->assetPath, "Assets/Thing.prefab");
    EXPECT_FLOAT_EQ(lastPosition.x, 120.0f);

    drag.Update({140.0f, 100.0f}, false);
    EXPECT_FALSE(drag.HasCandidate());
    EXPECT_EQ(dropCalls, 1);
    EXPECT_EQ(lastPayload, nullptr);
}

TEST(EditorDragAndDropTests, CancelClearsThePayloadAndNotifiesListeners)
{
    EditorDragAndDrop drag;
    bool cleared = false;
    drag.SetHandlers(
        [&cleared](const EditorAssetDragPayload* payload, NLS::Maths::Vector2)
        {
            cleared = payload == nullptr;
            return DragVisualMode::None;
        },
        [](const EditorAssetDragPayload&, NLS::Maths::Vector2)
        { return DragVisualMode::None; });

    drag.Begin(MakePayload("Assets/Thing.prefab"), {10.0f, 10.0f});
    drag.Update({30.0f, 10.0f}, true);
    ASSERT_TRUE(drag.IsDragging());
    drag.Cancel();
    EXPECT_FALSE(drag.HasCandidate());
    EXPECT_TRUE(cleared);
}

// Hierarchy rows travel through the same global drag, carrying stable object handles instead of
// an asset payload. The asset handlers must not see the scene-object drag.
TEST(EditorDragAndDropTests, ASceneObjectDragCommitsTheStableTargets)
{
    EditorDragAndDrop drag;
    int assetDropCalls = 0;
    int sceneOverCalls = 0;
    bool sawTargets = false;
    bool sawClear = false;
    std::vector<InspectorTargetHandle> received;
    drag.SetHandlers(
        [](const EditorAssetDragPayload*, NLS::Maths::Vector2)
        { return DragVisualMode::None; },
        [&assetDropCalls](const EditorAssetDragPayload&, NLS::Maths::Vector2)
        {
            ++assetDropCalls;
            return DragVisualMode::Copy;
        });
    drag.SetSceneObjectHandlers(
        [&sceneOverCalls, &sawTargets, &sawClear](
            const std::vector<InspectorTargetHandle>* targets, NLS::Maths::Vector2)
        {
            ++sceneOverCalls;
            if (targets != nullptr)
                sawTargets = true;
            else
                sawClear = true;
            return targets != nullptr ? DragVisualMode::Move : DragVisualMode::None;
        },
        [&received](const std::vector<InspectorTargetHandle>& targets, NLS::Maths::Vector2 position)
        {
            received = targets;
            EXPECT_FLOAT_EQ(position.x, 150.0f);
            return DragVisualMode::Move;
        });

    InspectorTargetHandle handle;
    handle.kind = InspectorTargetKind::GameObject;
    handle.instanceId = 4242;
    drag.BeginSceneObjects({handle}, {100.0f, 100.0f});
    drag.Update({130.0f, 100.0f}, true);
    ASSERT_TRUE(drag.IsDragging());
    EXPECT_EQ(drag.GetPayload(), nullptr);
    ASSERT_NE(drag.GetSceneTargets(), nullptr);
    EXPECT_EQ(drag.GetSceneTargets()->size(), 1u);
    EXPECT_TRUE(sawTargets);

    drag.Update({150.0f, 100.0f}, false);
    EXPECT_FALSE(drag.HasCandidate());
    ASSERT_EQ(received.size(), 1u);
    EXPECT_EQ(received[0].instanceId, 4242);
    EXPECT_EQ(assetDropCalls, 0);
    EXPECT_TRUE(sawClear);
    EXPECT_GE(sceneOverCalls, 2);
}

TEST(EditorDragAndDropTests, CancellingASceneObjectDragClearsTheHover)
{
    EditorDragAndDrop drag;
    bool cleared = false;
    drag.SetSceneObjectHandlers(
        [&cleared](const std::vector<InspectorTargetHandle>* targets, NLS::Maths::Vector2)
        {
            cleared = targets == nullptr;
            return DragVisualMode::None;
        },
        [](const std::vector<InspectorTargetHandle>&, NLS::Maths::Vector2)
        { return DragVisualMode::None; });
    InspectorTargetHandle handle;
    handle.kind = InspectorTargetKind::GameObject;
    drag.BeginSceneObjects({handle}, {10.0f, 10.0f});
    drag.Update({30.0f, 10.0f}, true);
    ASSERT_TRUE(drag.IsDragging());
    drag.Cancel();
    EXPECT_FALSE(drag.HasCandidate());
    EXPECT_TRUE(cleared);
}

TEST(EditorDragAndDropTests, AssetPreparationRunsOncePerConfirmedDragForThePrimaryAsset)
{
    EditorDragAndDrop drag;
    std::vector<std::string> started;
    drag.SetHandlers({}, {}, [&](const EditorAssetDragPayload& payload)
                     { started.emplace_back(payload.assetPath); });

    const auto first = MakePayload("Hero.gltf");
    const auto second = MakePayload("Prop.fbx");
    drag.Begin(first, {10, 20});
    drag.Update({16, 20}, true);
    drag.Update({16, 20}, false);
    EXPECT_TRUE(started.empty());

    drag.BeginMany({first, second}, {10, 20});
    drag.Update({17, 20}, true);
    drag.Update({34, 24}, true);
    drag.Cancel();
    EXPECT_EQ(started, (std::vector<std::string>{"Hero.gltf"}));

    drag.Begin(second, {10, 20});
    drag.Update({10, 28}, true);
    drag.Update({10, 30}, false);
    EXPECT_EQ(started, (std::vector<std::string>{"Hero.gltf", "Prop.fbx"}));
}

TEST(EditorDragAndDropTests, ThresholdIsSixPixels)
{
    EditorDragAndDrop drag;
    drag.SetHandlers(
        [](const EditorAssetDragPayload*, NLS::Maths::Vector2)
        { return DragVisualMode::Copy; },
        [](const EditorAssetDragPayload&, NLS::Maths::Vector2)
        { return DragVisualMode::Copy; });

    drag.Begin(MakePayload("Assets/Thing.prefab"), {100.0f, 100.0f});
    drag.Update({106.0f, 100.0f}, true);
    EXPECT_FALSE(drag.IsDragging());
    drag.Update({107.0f, 100.0f}, true);
    EXPECT_TRUE(drag.IsDragging());
}

TEST(EditorDragAndDropTests, DragOverVisualModeIsStored)
{
    EditorDragAndDrop drag;
    drag.SetHandlers(
        [](const EditorAssetDragPayload* payload, NLS::Maths::Vector2)
        {
            if (payload == nullptr)
                return DragVisualMode::None;
            return std::string(payload->assetPath) == "Assets/Bad.prefab" ? DragVisualMode::Rejected : DragVisualMode::Copy;
        },
        [](const EditorAssetDragPayload&, NLS::Maths::Vector2)
        { return DragVisualMode::Copy; });

    drag.Begin(MakePayload("Assets/Good.prefab"), {100.0f, 100.0f});
    drag.Update({120.0f, 100.0f}, true);
    EXPECT_EQ(drag.GetVisualMode(), DragVisualMode::Copy);
    drag.Cancel();

    drag.Begin(MakePayload("Assets/Bad.prefab"), {100.0f, 100.0f});
    drag.Update({120.0f, 100.0f}, true);
    EXPECT_EQ(drag.GetVisualMode(), DragVisualMode::Rejected);
    drag.Cancel();
    EXPECT_EQ(drag.GetVisualMode(), DragVisualMode::None);
}

TEST(EditorDragAndDropTests, EscapeCancelsTheActiveDragWithoutDropping)
{
    EditorDragAndDrop drag;
    int dropCalls = 0;
    bool cleared = false;
    drag.SetHandlers(
        [&cleared](const EditorAssetDragPayload* payload, NLS::Maths::Vector2)
        {
            cleared = payload == nullptr;
            return DragVisualMode::Copy;
        },
        [&dropCalls](const EditorAssetDragPayload&, NLS::Maths::Vector2)
        {
            ++dropCalls;
            return DragVisualMode::Copy;
        });

    drag.Begin(MakePayload("Assets/Thing.prefab"), {100.0f, 100.0f});
    drag.Update({120.0f, 100.0f}, true);
    ASSERT_TRUE(drag.IsDragging());

    drag.Update({120.0f, 100.0f}, true, 0u, true);
    EXPECT_FALSE(drag.HasCandidate());
    EXPECT_EQ(dropCalls, 0);
    EXPECT_TRUE(cleared);
}

TEST(EditorDragAndDropTests, ActionKeyReflectsThePlatformModifier)
{
    EditorDragAndDrop drag;
    drag.SetHandlers(
        [](const EditorAssetDragPayload*, NLS::Maths::Vector2)
        { return DragVisualMode::Copy; },
        [](const EditorAssetDragPayload&, NLS::Maths::Vector2)
        { return DragVisualMode::Copy; });

    constexpr uint32_t kControl = 1u << 1u;
    constexpr uint32_t kSuper = 1u << 3u;
    drag.Begin(MakePayload("Assets/Thing.prefab"), {100.0f, 100.0f});
    drag.Update({120.0f, 100.0f}, true, kControl);
#if defined(__APPLE__)
    EXPECT_FALSE(drag.IsActionKeyDown());
    drag.Update({120.0f, 100.0f}, true, kSuper);
    EXPECT_TRUE(drag.IsActionKeyDown());
#else
    EXPECT_TRUE(drag.IsActionKeyDown());
    drag.Update({120.0f, 100.0f}, true, kSuper);
    EXPECT_FALSE(drag.IsActionKeyDown());
    drag.Update({120.0f, 100.0f}, true, 0u);
    EXPECT_FALSE(drag.IsActionKeyDown());
#endif
    EXPECT_EQ(drag.GetModifiers(), 0u);
}

TEST(EditorDragAndDropTests, BeginManyDropsEveryPayloadInOrder)
{
    EditorDragAndDrop drag;
    std::vector<std::string> dropped;
    drag.SetHandlers(
        [](const EditorAssetDragPayload*, NLS::Maths::Vector2)
        { return DragVisualMode::Copy; },
        [&dropped](const EditorAssetDragPayload& payload, NLS::Maths::Vector2)
        {
            dropped.emplace_back(payload.assetPath);
            return DragVisualMode::Copy;
        });

    drag.BeginMany(
        {MakePayload("Assets/First.prefab"), MakePayload("Assets/Second.prefab")},
        {100.0f, 100.0f});
    drag.Update({120.0f, 100.0f}, true);
    ASSERT_TRUE(drag.IsDragging());
    drag.Update({140.0f, 100.0f}, false);

    ASSERT_EQ(dropped.size(), 2u);
    EXPECT_EQ(dropped[0], "Assets/First.prefab");
    EXPECT_EQ(dropped[1], "Assets/Second.prefab");
}
} // namespace NLS::Editor
