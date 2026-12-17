#include "Panels/SceneView.h"
#include "Settings/EditorSettings.h"

#include <Assets/SpriteGeometry.h>
#include <Components/SpriteRendererComponent.h>
#include <Rendering/BaseSceneRenderer.h>
#include <Rendering/Geometry/BoundingSphereUtils.h>
#include <Rendering/Resources/Mesh.h>
#include <Profiling/Profiler.h>

#include <algorithm>
#include <limits>
#include <unordered_set>

namespace NLS::Editor
{
namespace
{
float DistanceToRectSquared(Maths::Vector2 point, const SceneSelectionRect& rect)
{
    const float dx = point.x - std::clamp(point.x, rect.min.x, rect.max.x);
    const float dy = point.y - std::clamp(point.y, rect.min.y, rect.max.y);
    return dx * dx + dy * dy;
}

std::optional<std::array<float, 4>> GetSpriteSnapRect(Engine::SpriteRendererComponent& component)
{
    const auto sprite = component.CaptureSprite();
    if (!sprite) return std::nullopt;
    using Mode = Engine::SpriteRendererComponent::ESpriteDrawMode;
    const auto size = component.GetSize();
    std::string error;
    switch (component.GetDrawMode())
    {
    case Mode::Sliced:
        if (auto geometry = Core::BuildSlicedSpriteGeometry(*sprite, size.x, size.y, error)) return geometry->bounds;
        return std::nullopt;
    case Mode::Tiled:
        if (auto geometry = Core::BuildTiledSpriteGeometry(*sprite, size.x, size.y, error)) return geometry->bounds;
        return std::nullopt;
    default: return sprite->LocalRect();
    }
}
}

SceneView::VertexSnapQuery SceneView::QueryVertexSnap(const SceneHandleView& view, Maths::Vector2 pointer,
    std::span<Engine::GameObject* const> selection, bool findSource)
{
    NLS_PROFILE_NAMED_SCOPE("SceneView::QueryVertexSnap");
    auto* scene = GetScene();
    auto* renderer = dynamic_cast<Engine::BaseSceneRenderer*>(m_renderer.get());
    if (!scene || !renderer) return {};

    std::unordered_set<InstanceID> selectedIds;
    VertexSnapQuery result;
    float nearest = std::numeric_limits<float>::infinity();
    const auto consider = [&](const std::optional<SceneVertexHit>& hit) {
        if (hit && hit->distanceSquared < nearest)
        {
            result.hit = *hit;
            nearest = hit->distanceSquared;
        }
    };
    const auto collectSelection = [&](auto&& self, const Engine::GameObject& object) -> void {
        if (!selectedIds.insert(object.GetInstanceID()).second) return;
        if (findSource && object.GetTransform())
            consider(MeasureSceneVertex(object.GetTransform()->GetWorldPosition(), view.viewProjection, view.size, pointer));
        for (auto* child : object.GetChildren()) if (child) self(self, *child);
    };
    for (const auto* root : GetSceneSelectionRoots(selection)) if (root) collectSelection(collectSelection, *root);

    const auto matches = [&](const Engine::GameObject* object) {
        return object && object->GetScene() == scene && object->IsActive() && !object->IsEditorTransient() &&
            selectedIds.contains(object->GetInstanceID()) == findSource;
    };
    const SceneSelectionRect viewport{{}, view.size};
    for (auto* sprite : scene->GetFastAccessComponents().sprites)
    {
        if (!sprite || !sprite->IsActiveAndEnabled() || !matches(sprite->gameobject())) continue;
        const auto* object = sprite->gameobject();
        if (!object->GetTransform() || !m_camera.IsLayerVisible(object->GetLayer()) ||
            (EditorSettings::GetSceneViewSettingsObject().sceneVisibility && IsObjectHidden(*object))) continue;
        const auto rect = GetSpriteSnapRect(*sprite);
        if (!rect) continue;
        const auto world = object->GetTransform()->GetWorldMatrix();
        const float sx = sprite->GetFlipX() ? -1.0f : 1.0f, sy = sprite->GetFlipY() ? -1.0f : 1.0f;
        for (float x : {(*rect)[0], (*rect)[2]})
            for (float y : {(*rect)[1], (*rect)[3]})
            {
                const auto point = world * Maths::Vector4{x * sx, y * sy, 0, 1};
                consider(MeasureSceneVertex({point.x, point.y, point.z}, view.viewProjection, view.size, pointer));
            }
    }

    const auto visible = renderer->GetLastVisiblePickablePrimitiveDrawSources();
    if (!visible) return result;
    struct Candidate
    {
        const Engine::ScenePickablePrimitiveDrawSource* source;
        float lowerBound;
    };
    std::vector<Candidate> candidates;
    for (const auto& source : *visible)
    {
        if (!source.mesh || !matches(Object::IDToPointer<Engine::GameObject>(source.ownerInstanceId))) continue;
        const auto bounds = Render::TransformBounds(source.mesh->GetBounds(), source.worldMatrix);
        const auto extent = bounds.size * 0.5f;
        const auto rectangle = ProjectSceneSelectionBounds({bounds.center - extent, bounds.center + extent}, view.viewProjection, viewport);
        if (!rectangle) continue;
        const float distance = DistanceToRectSquared(pointer, *rectangle);
        if (distance <= nearest) candidates.push_back({&source, distance});
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.lowerBound < b.lowerBound;
    });
    float nearestPending = std::numeric_limits<float>::infinity();
    for (const auto& candidate : candidates)
    {
        if (candidate.lowerBound > nearest) break;
        const auto& source = *candidate.source;
        const auto geometry = m_meshQueryCache.Request(source.mesh->GetSourceArtifactPath());
        if (geometry.pending) nearestPending = std::min(nearestPending, candidate.lowerBound);
        if (geometry.mesh)
            consider(FindNearestSceneMeshVertex(*geometry.mesh, source.worldMatrix, view.viewProjection, view.size, pointer, nearest));
    }
    result.pending = nearestPending < nearest;
    return result;
}
}
