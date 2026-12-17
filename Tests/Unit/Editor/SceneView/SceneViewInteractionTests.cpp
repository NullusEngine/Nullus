#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <string_view>
#include "Core/SceneCameraFocus.h"
#include "Core/SceneViewCameraInteractionStateMachine.h"
#include "Core/SceneViewOrientation.h"
#include "Core/SceneViewMeshQueries.h"
#include "Rendering/Assets/MeshArtifact.h"
#include "Core/SceneViewTransformHandles.h"
#include "Components/TransformComponent.h"
#include "GameObject.h"
#include "Rendering/Entities/Camera.h"
#include "UI/Controls/Button.h"
#include "UI/Controls/ControlGeometry.h"
#include "UI/Controls/Shape.h"
#include "UI/Events/UIInputRouter.h"
#include "UI/Documents/UITreeReconciler.h"
#include "UI/Core/VisualPanel.h"

using namespace NLS;
using namespace NLS::Editor;

namespace
{
SceneHandleView MakeView(bool ortho = false)
{
    Maths::Transform transform;
    Render::Camera camera(&transform);
    camera.SetRotation(Maths::Quaternion::Identity);
    camera.SetFov(60);
    camera.SetSize(6);
    camera.SetProjectionMode(ortho ? Render::EProjectionMode::ORTHOGRAPHIC : Render::EProjectionMode::PERSPECTIVE);
    camera.CacheMatrices(800, 600);
    return {camera.GetProjectionMatrix() * camera.GetViewMatrix(), {800, 600}, camera.GetRotation(), camera.GetPosition(), ortho};
}

std::optional<size_t> FindHandle(const SceneHandleFrame& frame, SceneHandleKind kind, int axis)
{
    for (size_t index = 0; index < frame.handles.size(); ++index)
        if (frame.handles[index].kind == kind && frame.handles[index].index == axis) return index;
    return std::nullopt;
}
}

TEST(SceneViewInteractionTests, PicksNavigationOnPressAndKeepsItUntilTheCapturedButtonReleases)
{
    using Button = SceneViewNavigationButton;
    using State = SceneViewCameraInteractionStateId;
    EXPECT_EQ(ResolveSceneViewNavigation(Button::Left, false, false, false, false), State::Neutral);
    EXPECT_EQ(ResolveSceneViewNavigation(Button::Left, false, true, false, false), State::Pan);
    EXPECT_EQ(ResolveSceneViewNavigation(Button::Left, true, false, false, false), State::Orbit);
    EXPECT_EQ(ResolveSceneViewNavigation(Button::Left, true, false, true, false), State::Pan);
    EXPECT_EQ(ResolveSceneViewNavigation(Button::Middle, true, false, false, false), State::Pan);
    EXPECT_EQ(ResolveSceneViewNavigation(Button::Right, true, false, false, false), State::Zoom);
    EXPECT_EQ(ResolveSceneViewNavigation(Button::Right, false, false, false, true), State::Orbit);
    EXPECT_EQ(ResolveSceneViewNavigation(Button::Right, false, false, false, false), State::Fly);
    const auto entry = SceneViewCameraInteractionStateMachine::EvaluateCapturedNavigation(State::Neutral, State::Orbit, true, false);
    EXPECT_TRUE(entry.shouldAcquireCursorControl);
    const auto held = SceneViewCameraInteractionStateMachine::EvaluateCapturedNavigation(State::Orbit, State::Pan, false, true);
    EXPECT_FALSE(held.stateChanged);
    const auto release = SceneViewCameraInteractionStateMachine::EvaluateCapturedNavigation(State::Orbit, State::Neutral, false, false);
    EXPECT_TRUE(release.shouldReleaseCursorControl);
}

TEST(SceneViewInteractionTests, AxisViewLabelsMatchCameraForwardAndProjectionSizeRoundTrips)
{
    for (size_t index = 0; index < SceneViewAxisNames.size(); ++index)
    {
        const auto rotation = GetSceneViewAxisRotation(static_cast<SceneViewOrientationPart>(index));
        EXPECT_EQ(std::string_view(GetSceneViewOrientationLabel(rotation, false, false)), SceneViewAxisNames[index]);
    }
    const auto forward = GetSceneViewObliqueRotation(GetSceneViewAxisRotation(SceneViewOrientationPart::Top));
    EXPECT_EQ(std::string_view(GetSceneViewOrientationLabel(forward, true, false)), "Iso");
    EXPECT_NEAR(GetSceneCameraDistance(2.0f, 60.0f), 4.0f, 0.0001f);
    EXPECT_FLOAT_EQ(GetSceneCameraVerticalFov(60.0f, 2.0f), 60.0f);
    EXPECT_NEAR(GetSceneCameraVerticalFov(60.0f, 0.5f), 98.21321f, 0.001f);
    EXPECT_FLOAT_EQ(GetSceneCameraVerticalOrthoSize(10.0f, 2.0f), 10.0f);
    EXPECT_FLOAT_EQ(GetSceneCameraVerticalOrthoSize(10.0f, 0.5f), 20.0f);
    const auto orientation = BuildSceneViewOrientation(Maths::Quaternion::Identity, true);
    EXPECT_EQ(HitTestSceneViewOrientation(orientation, {42.5f, 48.5f}, false), SceneViewOrientationPart::Center);
    EXPECT_EQ(HitTestSceneViewOrientation(orientation, {42.5f, 48.5f}, true), SceneViewOrientationPart::None);
    EXPECT_EQ(HitTestSceneViewOrientation(orientation, {72, 12}, true), SceneViewOrientationPart::Lock);
    EXPECT_EQ(HitTestSceneViewOrientation(orientation, {50, 100}, false), SceneViewOrientationPart::Projection);
    EXPECT_EQ(HitTestSceneViewOrientation(orientation, {55, 48}, false), SceneViewOrientationPart::None);
    EXPECT_EQ(orientation.axisOpacity[2], 0.0f);
}

TEST(SceneViewInteractionTests, RotationRingWinsOverFreeRotationAndTracksAQuarterTurn)
{
    const auto view = MakeView(true);
    Engine::GameObject object("Ring target");
    auto& transform = *object.GetTransform();
    transform.SetWorldPosition({0, 0, 10});
    const auto model = FromGizmoMatrix(GetGameObjectWorldGizmoMatrix(object));
    const auto frame = BuildSceneHandleFrame(view, model, Maths::Quaternion::Identity, EGizmoOperation::ROTATE, false);
    ASSERT_TRUE(frame);
    const auto axis = FindHandle(*frame, SceneHandleKind::RotateAxis, 2);
    ASSERT_TRUE(axis);
    const auto& stroke = frame->handles[*axis].stroke;
    const auto center = view.size * 0.5f;
    const auto start = center + (stroke[7] - center) * 0.97f;
    ASSERT_EQ(HitTestSceneHandles(*frame, start), axis);
    const auto drag = BeginSceneHandleDrag(*frame, *axis, start);
    const auto rotated = UpdateSceneHandleDrag(drag, stroke[22], 0.0f);
    ASSERT_TRUE(rotated);
    ApplyGameObjectWorldGizmoMatrix(object, ToGizmoMatrix(*rotated), drag.operation, SceneViewGizmoPivot::Pivot);
    const auto right = transform.GetWorldRotation() * Maths::Vector3::Right;
    EXPECT_NEAR(right.x, 0.0f, 0.001f);
    EXPECT_NEAR(right.y, 1.0f, 0.001f);
    EXPECT_EQ(transform.GetWorldPosition(), Maths::Vector3(0, 0, 10));
    const auto scale = transform.GetLocalScale();
    EXPECT_NEAR(scale.x, 1.0f, 0.00001f);
    EXPECT_NEAR(scale.y, 1.0f, 0.00001f);
    EXPECT_NEAR(scale.z, 1.0f, 0.00001f);
}

TEST(SceneViewInteractionTests, PerspectiveRotationTracksTheSameArcAtDifferentDistances)
{
    const auto view = MakeView();
    for (const float depth : {5.0f, 50.0f})
    {
        const auto model = Maths::Matrix4::Translation({0, 0, depth});
        const auto frame = BuildSceneHandleFrame(view, model, Maths::Quaternion::Identity, EGizmoOperation::ROTATE, false);
        ASSERT_TRUE(frame);
        const auto ring = FindHandle(*frame, SceneHandleKind::RotateScreen, 0);
        ASSERT_TRUE(ring);
        const auto& stroke = frame->handles[*ring].stroke;
        ASSERT_EQ(HitTestSceneHandles(*frame, stroke[8]), ring);
        const auto drag = BeginSceneHandleDrag(*frame, *ring, stroke[8]);
        const auto rotated = UpdateSceneHandleDrag(drag, stroke[13], 15.0f);
        ASSERT_TRUE(rotated);
        const auto right = *rotated * Maths::Vector4{1, 0, 0, 0};
        EXPECT_NEAR(right.y, 0.5f, 0.001f);
        EXPECT_FLOAT_EQ(rotated->data[11], depth);
    }
}

TEST(SceneViewInteractionTests, EdgeOnRotationRingUsesItsProjectedTangent)
{
    const auto view = MakeView(true);
    const auto frame = BuildSceneHandleFrame(view, Maths::Matrix4::Translation({0, 0, 10}), Maths::Quaternion::Identity, EGizmoOperation::ROTATE, false);
    ASSERT_TRUE(frame);
    const auto axis = FindHandle(*frame, SceneHandleKind::RotateAxis, 0);
    ASSERT_TRUE(axis);
    const auto& stroke = frame->handles[*axis].stroke;
    ASSERT_EQ(HitTestSceneHandles(*frame, stroke[20]), axis);
    const auto drag = BeginSceneHandleDrag(*frame, *axis, stroke[20]);
    const auto rotated = UpdateSceneHandleDrag(drag, stroke[30], 15.0f);
    ASSERT_TRUE(rotated);
    const auto up = *rotated * Maths::Vector4{0, 1, 0, 0};
    EXPECT_NEAR(up.x, 0.0f, 0.001f);
    EXPECT_NEAR(std::abs(up.z), 0.5f, 0.001f);
}

TEST(SceneViewInteractionTests, CombinedToolPreservesTheDraggedHandleOperation)
{
    const auto view = MakeView();
    const auto model = Maths::Matrix4::Translation({0, 0, 10});
    const auto frame = BuildSceneHandleFrame(view, model, Maths::Quaternion::Identity, EGizmoOperation::TRANSFORM, false);
    ASSERT_TRUE(frame);
    const std::array cases{
        std::pair{SceneHandleKind::MoveAxis, EGizmoOperation::TRANSLATE},
        std::pair{SceneHandleKind::RotateAxis, EGizmoOperation::ROTATE},
        std::pair{SceneHandleKind::ScaleAxis, EGizmoOperation::SCALE}};
    for (const auto& [kind, operation] : cases)
    {
        const auto index = FindHandle(*frame, kind, 0);
        ASSERT_TRUE(index);
        const auto& handle = frame->handles[*index];
        ASSERT_FALSE(handle.stroke.empty());
        const auto drag = BeginSceneHandleDrag(*frame, *index, handle.stroke.front());
        EXPECT_EQ(drag.operation, operation);
    }
    EXPECT_FALSE(BuildSceneHandleFrame(view, model, Maths::Quaternion::Identity, EGizmoOperation::VIEW, false));
}

TEST(SceneViewInteractionTests, OrientationClickUsesTheScrolledPanelOrigin)
{
    UI::VisualPanel panel;
    panel.SetSettings({800, 600, 1.0f, 1u});
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "root");
    UI::UILayoutParams layout;
    layout.mode = UI::UILayoutMode::Absolute;
    layout.size = {800, 600};
    root->SetLayout(layout);
    auto column = std::make_unique<UI::UIElement>(UI::UIElementType::ScrollView, "column");
    auto* scroll = column.get();
    layout.mode = UI::UILayoutMode::Scroll;
    layout.positionType = UI::UIPositionType::Absolute;
    layout.offsetMin = {600, 25};
    layout.size = {150, 115};
    column->SetLayout(layout);
    auto control = std::make_unique<UI::Shape>("orientation-gizmo");
    control->SetInteractive(true);
    layout.mode = UI::UILayoutMode::Absolute;
    layout.offsetMin = {8, 50};
    layout.size = {85, 109};
    control->SetLayout(layout);
    const auto geometry = BuildSceneViewOrientation(Maths::Quaternion::Identity, 0.0f);
    using Part = SceneViewOrientationPart;
    auto clicked = Part::None;
    control->SetLocalPickTest([&](Maths::Vector2 point)
                              { return HitTestSceneViewOrientation(geometry, point, false) != Part::None; });
    control->AddEventListener(UI::UIEventType::Click, [&](UI::UIEvent& event)
                              {
        const auto local = event.position - UI::GetSurfaceOrigin(*event.currentTarget);
        clicked = HitTestSceneViewOrientation(geometry, local, false); });
    column->AddChild(std::move(control));
    root->AddChild(std::move(column));
    panel.SetRoot(std::move(root), true);
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));
    scroll->SetScrollOffset({0, 40});
    UI::UIInputRouter router;
    router.SetRoot(panel.GetRoot());
    const auto point = Maths::Vector2{608, 35} + geometry.axisScreenPositions[0];
    ASSERT_TRUE(router.DispatchPointer(UI::UIEventType::PointerDown, point));
    ASSERT_TRUE(router.DispatchPointer(UI::UIEventType::PointerUp, point));
    EXPECT_EQ(clicked, Part::Right);
}

TEST(SceneViewInteractionTests, MoveAxisUsesProjectedDirectionAndConsistentWorldSnapping)
{
    const auto view = MakeView();
    const auto model = Maths::Matrix4::Translation({0, 0, 10});
    const auto frame = BuildSceneHandleFrame(view, model, Maths::Quaternion::Identity, EGizmoOperation::TRANSLATE, false);
    ASSERT_TRUE(frame);
    const auto axis = FindHandle(*frame, SceneHandleKind::MoveAxis, 0);
    ASSERT_TRUE(axis);
    const auto& stroke = frame->handles[*axis].stroke;
    const auto point = (stroke[0] + stroke[1]) * 0.5f;
    EXPECT_EQ(HitTestSceneHandles(*frame, point), axis);
    const auto drag = BeginSceneHandleDrag(*frame, *axis, point);
    const auto candidate = UpdateSceneHandleDrag(drag, point + Maths::Vector2{-80, 20}, 0.5f);
    ASSERT_TRUE(candidate);
    EXPECT_GT(candidate->data[3], 0.0f);
    EXPECT_NEAR(std::fmod(candidate->data[3], 0.5f), 0.0f, 0.0001f);
    EXPECT_FLOAT_EQ(candidate->data[7], 0.0f);
    EXPECT_FLOAT_EQ(candidate->data[11], 10.0f);
}

TEST(SceneViewInteractionTests, AxisConeAndScaleCubeUseProjectedThreeDimensionalHitHulls)
{
    const auto view = MakeView();
    const auto model = Maths::Matrix4::Translation({0, 0, 10});
    const auto basis = Maths::Quaternion::LookAt({1, 1, 1}, Maths::Vector3::Up);
    const auto average = [](std::span<const Maths::Vector2> points)
    {
        Maths::Vector2 result{};
        for (const auto point : points) result += point;
        return result / static_cast<float>(points.size());
    };
    const auto translate = BuildSceneHandleFrame(view, model, basis, EGizmoOperation::TRANSLATE, false);
    ASSERT_TRUE(translate);
    const auto moveAxis = FindHandle(*translate, SceneHandleKind::MoveAxis, 0);
    ASSERT_TRUE(moveAxis);
    const auto& cone = translate->handles[*moveAxis];
    ASSERT_GE(cone.hitHull.size(), 5u);
    EXPECT_EQ(HitTestSceneHandles(*translate, average(cone.hitHull)), moveAxis);

    const auto scale = BuildSceneHandleFrame(view, model, basis, EGizmoOperation::SCALE, false);
    ASSERT_TRUE(scale);
    const auto scaleAxis = FindHandle(*scale, SceneHandleKind::ScaleAxis, 0);
    ASSERT_TRUE(scaleAxis);
    const auto& cube = scale->handles[*scaleAxis];
    ASSERT_GE(cube.hitHull.size(), 5u);
    EXPECT_EQ(HitTestSceneHandles(*scale, average(cube.hitHull)), scaleAxis);
}

TEST(SceneViewInteractionTests, OrthographicHandlesOfferPlaneRingAndUniformScaleControls)
{
    const auto view = MakeView(true);
    const auto model = Maths::Matrix4::Translation({0, 0, 10});
    const auto move = BuildSceneHandleFrame(view, model, Maths::Quaternion::Identity, EGizmoOperation::TRANSLATE, false);
    ASSERT_TRUE(move);
    EXPECT_TRUE(FindHandle(*move, SceneHandleKind::MovePlane, 2));
    EXPECT_FALSE(FindHandle(*move, SceneHandleKind::MoveAxis, 2));
    const auto rotate = BuildSceneHandleFrame(view, model, Maths::Quaternion::Identity, EGizmoOperation::ROTATE, false);
    ASSERT_TRUE(rotate);
    EXPECT_TRUE(FindHandle(*rotate, SceneHandleKind::RotateScreen, 0));
    EXPECT_TRUE(FindHandle(*rotate, SceneHandleKind::RotateFree, 0));
    const auto scale = BuildSceneHandleFrame(view, model, Maths::Quaternion::Identity, EGizmoOperation::SCALE, false);
    ASSERT_TRUE(scale);
    const auto hit = HitTestSceneHandles(*scale, {400, 300});
    ASSERT_TRUE(hit);
    EXPECT_EQ(scale->handles[*hit].kind, SceneHandleKind::ScaleUniform);
    const auto drag = BeginSceneHandleDrag(*scale, *hit, {400, 300});
    const auto result = UpdateSceneHandleDrag(drag, {240, 300}, 0.25f);
    ASSERT_TRUE(result);
    EXPECT_FLOAT_EQ(result->data[0], -0.5f);
    EXPECT_FLOAT_EQ(result->data[5], -0.5f);
    EXPECT_FLOAT_EQ(result->data[10], -0.5f);
}

TEST(SceneViewInteractionTests, OverlappingGizmoCapsKeepStableFirstHit)
{
    SceneHandleFrame frame;
    frame.handles.push_back({SceneHandleKind::MovePlane, 0, {}, {}, {}, {{-4, -4}, {4, -4}, {4, 4}, {-4, 4}}, {1, 0, 0, 1}});
    frame.handles.push_back({SceneHandleKind::ScaleUniform, 0, {}, {}, {}, {{-4, -4}, {4, -4}, {4, 4}, {-4, 4}}, {1, 1, 1, 1}});
    const auto hit = HitTestSceneHandles(frame, {0, 0});
    ASSERT_TRUE(hit);
    EXPECT_EQ(*hit, 0u);
}

TEST(SceneViewInteractionTests, HitTestingUsesProjectedThreeDimensionalHullInsteadOfVisibleCap)
{
    SceneHandleFrame frame;
    SceneTransformHandle handle{SceneHandleKind::ScaleAxis, 0, {}, {}, {},
        {{100, 100}, {110, 100}, {110, 110}, {100, 110}}, {1, 0, 0, 1}};
    handle.hitHull = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};
    frame.handles.push_back(handle);
    EXPECT_EQ(HitTestSceneHandles(frame, {5, 5}), std::optional<size_t>(0u));
    EXPECT_FALSE(HitTestSceneHandles(frame, {105, 105}));
}

TEST(SceneViewInteractionTests, QueuedMouseReleaseCompletesInsteadOfCancellingGizmoDrag)
{
    EXPECT_FALSE(ShouldCancelSceneHandleDrag(false, false, true, false));
    EXPECT_TRUE(ShouldCommitSceneHandleDrag(false, true, false));
    EXPECT_TRUE(ShouldCancelSceneHandleDrag(false, false, false, false));
    EXPECT_FALSE(ShouldCancelSceneHandleDrag(false, false, false, true));
    EXPECT_TRUE(ShouldCommitSceneHandleDrag(false, false, true));
}

TEST(SceneViewInteractionTests, CapEdgeHitUsesFivePixelPickDistance)
{
    SceneHandleFrame frame;
    frame.handles.push_back({SceneHandleKind::MovePlane, 0, {}, {}, {}, {{0, 0}, {10, 0}, {10, 10}, {0, 10}}, {1, 0, 0, 1}});
    EXPECT_EQ(HitTestSceneHandles(frame, {15, 5}), std::optional<size_t>(0u));
    EXPECT_FALSE(HitTestSceneHandles(frame, {15.01f, 5}));
}

TEST(SceneViewInteractionTests, ReconciledOverlayReusesElementAndReplacesGeometry)
{
    const auto makeRoot = [](bool extraSegment) {
        auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "root");
        root->SetIdentity(1u);
        auto shape = std::make_unique<UI::Shape>("scene-overlays");
        shape->SetIdentity(2u);
        shape->AddShapePolyline(extraSegment ? std::vector<Maths::Vector2>{{0, 0}, {10, 0}, {10, 10}}
                                             : std::vector<Maths::Vector2>{{0, 0}, {10, 0}},
            2.0f, {1, 1, 1, 1});
        root->AddChild(std::move(shape));
        return root;
    };
    UI::UIElement activeRoot(UI::UIElementType::Panel, "root");
    activeRoot.SetIdentity(1u);
    auto shape = std::make_unique<UI::Shape>("scene-overlays");
    shape->SetIdentity(2u);
    shape->AddShapePolyline({{0, 0}, {10, 0}}, 2.0f, {1, 1, 1, 1});
    auto* activeShape = shape.get();
    activeRoot.AddChild(std::move(shape));
    EXPECT_EQ(activeShape->GetShapePrimitiveCount(), 2u);

    UI::UITreeReconciler reconciler;
    auto nextRoot = makeRoot(true);
    const auto report = reconciler.Reconcile(activeRoot, std::move(nextRoot));
    ASSERT_EQ(report.reusedCount, 1u);
    ASSERT_EQ(activeRoot.GetChildren().size(), 1u);
    EXPECT_EQ(activeRoot.GetChildren()[0].get(), activeShape);
    EXPECT_EQ(activeShape->GetShapePrimitiveCount(), 4u);
}

TEST(SceneViewInteractionTests, ProjectionUses7000SceneSizeAndAspectRules)
{
    constexpr float sceneSize = 4.0f;
    const auto start = EvaluateSceneCameraProjection(sceneSize, 60.0f, 1.0f, 0.0f);
    const auto middle = EvaluateSceneCameraProjection(sceneSize, 60.0f, 1.0f, 0.5f);
    const auto almostParallel = EvaluateSceneCameraProjection(sceneSize, 60.0f, 1.0f, 0.9f);
    const auto portrait = EvaluateSceneCameraProjection(sceneSize, 60.0f, 0.5f, 0.0f);
    const auto finish = EvaluateSceneCameraProjection(sceneSize, 60.0f, 1.0f, 1.0f);
    EXPECT_FALSE(start.orthographic);
    EXPECT_FALSE(middle.orthographic);
    EXPECT_FALSE(almostParallel.orthographic);
    EXPECT_TRUE(finish.orthographic);
    EXPECT_LT(middle.verticalFov, start.verticalFov);
    EXPECT_NEAR(start.distance, GetSceneCameraDistance(sceneSize, 60.0f), 0.0001f);
    EXPECT_NEAR(middle.distance, GetSceneCameraDistance(sceneSize, 30.0f), 0.0001f);
    EXPECT_NEAR(almostParallel.distance, GetSceneCameraDistance(sceneSize, 6.0f), 0.0001f);
    EXPECT_NEAR(finish.distance, sceneSize * 2.0f, 0.0001f);
    EXPECT_FLOAT_EQ(finish.orthographicSize, sceneSize);
    EXPECT_NEAR(portrait.verticalFov, GetSceneCameraVerticalFov(60.0f, 0.5f), 0.0001f);
    EXPECT_NEAR(portrait.distance, start.distance, 0.0001f);
    EXPECT_FLOAT_EQ(portrait.orthographicSize, sceneSize * 2.0f);
    EXPECT_TRUE(EvaluateSceneCameraProjection(sceneSize, 60.0f, 1.0f, 0.96f).orthographic);
}

TEST(SceneViewInteractionTests, RaycastReturnsNearestTriangleInWorldSpace)
{
    Render::MeshArtifactData mesh;
    mesh.vertices.resize(6);
    const std::array<Maths::Vector3, 6> positions{{{-1, -1, 2}, {1, -1, 2}, {0, 1, 2},
        {-1, -1, 4}, {0, 1, 4}, {1, -1, 4}}};
    for (size_t i = 0; i < positions.size(); ++i)
    {
        mesh.vertices[i].position[0] = positions[i].x;
        mesh.vertices[i].position[1] = positions[i].y;
        mesh.vertices[i].position[2] = positions[i].z;
    }
    mesh.indices = {3, 4, 5, 0, 1, 2, 99, 0, 1};
    auto model = Maths::Matrix4::Scale(Maths::Matrix4::Translation({3, 0, 2}), {2, 1, 2});
    const SceneViewPlacementRay ray{{3, 0, 0}, Maths::Vector3::Forward};
    const auto closest = RaycastSceneMesh(mesh, model, ray, 100);
    ASSERT_TRUE(closest);
    EXPECT_NEAR(*closest, 6.0f, 0.0001f);
    EXPECT_FALSE(RaycastSceneMesh(mesh, model, ray, 5));
    EXPECT_FALSE(RaycastSceneMesh(mesh, model, {{10, 0, 0}, Maths::Vector3::Forward}, 100));
}

TEST(SceneViewInteractionTests, NearestVertexIsMeasuredInViewAndObeysDragConstraint)
{
    const auto view = MakeView(true);
    const auto model = Maths::Matrix4::Translation({0, 0, 10});
    Render::MeshArtifactData mesh;
    mesh.vertices.resize(2);
    mesh.vertices[0].position[0] = 1;
    mesh.vertices[1].position[0] = -1;
    const auto hit = FindNearestSceneMeshVertex(mesh, model, view.viewProjection, view.size, {349, 300}, 1000);
    ASSERT_TRUE(hit);
    EXPECT_NEAR(hit->position.x, 1.0f, 0.0001f);
    EXPECT_NEAR(hit->position.z, 10.0f, 0.0001f);
    const auto frame = BuildSceneHandleFrame(view, model, Maths::Quaternion::Identity, EGizmoOperation::TRANSLATE, false);
    ASSERT_TRUE(frame);
    const auto handle = FindHandle(*frame, SceneHandleKind::MoveAxis, 0);
    ASSERT_TRUE(handle);
    const auto drag = BeginSceneHandleDrag(*frame, *handle, {349, 300});
    const auto snapped = SnapSceneHandleToVertex(drag, {3, 4, 15});
    EXPECT_FLOAT_EQ(snapped.data[3], 3.0f);
    EXPECT_FLOAT_EQ(snapped.data[7], 0.0f);
    EXPECT_FLOAT_EQ(snapped.data[11], 10.0f);
}

TEST(SceneViewInteractionTests, PointerDownKeepsUiOwnerUntilOutsideRelease)
{
    UI::VisualPanel panel;
    panel.SetSettings({100.0f, 60.0f, 1.0f, 1u});
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "root");
    UI::UILayoutParams rootLayout;
    rootLayout.mode = UI::UILayoutMode::Absolute;
    rootLayout.size = {100.0f, 60.0f};
    root->SetLayout(rootLayout);
    auto button = std::make_unique<UI::Button>("button");
    UI::UILayoutParams buttonLayout;
    buttonLayout.mode = UI::UILayoutMode::Absolute;
    buttonLayout.offsetMin = {10.0f, 10.0f};
    buttonLayout.size = {50.0f, 30.0f};
    button->SetLayout(buttonLayout);
    root->AddChild(std::move(button));
    panel.SetRoot(std::move(root), true);
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(panel.BuildFrame(snapshot));

    UI::UIInputRouter router;
    router.SetRoot(panel.GetRoot());
    UI::UIInputEvent event;
    event.type = UI::UIEventType::PointerDown;
    event.position = {20.0f, 20.0f};
    (void)router.Dispatch(event);
    EXPECT_TRUE(router.HasPointerDown());
    EXPECT_FALSE(router.HasPointerCapture());
    event.type = UI::UIEventType::PointerMove;
    event.position = {350.0f, 150.0f};
    (void)router.Dispatch(event);
    EXPECT_TRUE(router.HasPointerDown());
    event.type = UI::UIEventType::PointerUp;
    (void)router.Dispatch(event);
    EXPECT_FALSE(router.HasPointerDown());
}
