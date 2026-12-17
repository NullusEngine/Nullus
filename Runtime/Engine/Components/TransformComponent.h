#pragma once
#include <cstdint>
#include "Matrix4.h"
#include "Matrix3.h"
#include "Vector3.h"
#include "Quaternion.h"
#include "EngineDef.h"
#include "Reflection/Macros.h"
#include <vector>
#include "Components/Component.h"
#include <Math/Transform.h>
#include "Components/TransformComponent.generated.h"

using std::vector;

using namespace NLS::Maths;

namespace NLS::Engine
{
CLASS(NLS_ENGINE_API TransformComponent, Scriptable, Tag("DisallowMultipleComponent"), Icon("editor.icon.toolbar.move")) : public Component
{
public:
    GENERATED_BODY()
    TransformComponent();

    void OnCreate();
    /**
     * Defines a parent to the transform
     * @param p_parent
     */
    void SetParent(TransformComponent& p_parent);

    /**
     * Set the parent to nullptr and recalculate world matrix
     * Returns true on success
     */
    bool RemoveParent();

    /**
     * Check if the transform has a parent
     */
    bool HasParent() const;

    /**
     * Set the position of the transform in the local space
     * @param p_newPosition
     */
    FUNCTION(Scriptable)
    void SetLocalPosition(struct Maths::Vector3 p_newPosition);

    /**
     * Set the rotation of the transform in the local space
     * @param p_newRotation
     */
    FUNCTION(Scriptable)
    void SetLocalRotation(Maths::Quaternion p_newRotation);

    /**
     * Set the scale of the transform in the local space
     * @param p_newScale
     */
    FUNCTION(Scriptable)
    void SetLocalScale(struct Maths::Vector3 p_newScale);

    void SetLocalTransform(
        struct Maths::Vector3 p_newPosition,
        Maths::Quaternion p_newRotation,
        struct Maths::Vector3 p_newScale);


    /**
     * Set the position of the transform in world space
     * @param p_newPosition
     */
    void SetWorldPosition(struct Maths::Vector3 p_newPosition);

    /**
     * Set the rotation of the transform in world space
     * @param p_newRotation
     */
    void SetWorldRotation(Maths::Quaternion p_newRotation);

    /**
     * Set the scale of the transform in world space
     * @param p_newScale
     */
    void SetWorldScale(struct Maths::Vector3 p_newScale);

    /**
     * Translate in the local space
     * @param p_translation
     */
    void TranslateLocal(const struct Maths::Vector3& p_translation);

    /**
     * Rotate in the local space
     * @param p_rotation
     */
    void RotateLocal(const Maths::Quaternion& p_rotation);

    /**
     * Scale in the local space
     * @param p_scale
     */
    void ScaleLocal(const struct Maths::Vector3& p_scale);

    /**
     * Return the position in local space
     */
    FUNCTION(Scriptable)
    const Maths::Vector3& GetLocalPosition() const;

    /**
     * Return the rotation in local space
     */
    FUNCTION(Scriptable)
    const Maths::Quaternion& GetLocalRotation() const;

    /**
     * Return the scale in local space
     */
    FUNCTION(Scriptable)
    const Maths::Vector3& GetLocalScale() const;

    /**
     * Whether the inspector keeps this transform's three scale axes proportional. The flag is
     * editor state that belongs to the transform, so it persists with the object; the engine
     * itself never enforces it, because a script that writes localScale directly is asking for
     * the exact value it wrote.
     */
    bool GetConstrainProportionsScale() const { return constrainProportionsScale; }
    void SetConstrainProportionsScale(bool value) { constrainProportionsScale = value; }

    /**
     * Return the position in world space
     */
    const Maths::Vector3& GetWorldPosition() const;

    /**
     * Return the rotation in world space
     */
    const Maths::Quaternion& GetWorldRotation() const;

    /**
     * Return the scale in world space
     */
    const Maths::Vector3& GetWorldScale() const;

    /**
     * Return the local matrix
     */
    const Maths::Matrix4& GetLocalMatrix() const;

    /**
     * Return the world matrix
     */
    FUNCTION()
    const Maths::Matrix4& GetWorldMatrix() const;

    /**
     * Return the FTransform attached to the CTransform
     */
    Maths::Transform& GetTransform();
    uint64_t GetRenderRevision() const;

    /**
     * Return the transform world forward
     */
    Maths::Vector3 GetWorldForward() const;

    /**
     * Return the transform world up
     */
    Maths::Vector3 GetWorldUp() const;

    /**
     * Return the transform world right
     */
    Maths::Vector3 GetWorldRight() const;

    /**
     * Return the transform local forward
     */
    Maths::Vector3 GetLocalForward() const;

    /**
     * Return the transform local up
     */
    Maths::Vector3 GetLocalUp() const;

    /**
     * Return the transform local right
     */
    Maths::Vector3 GetLocalRight() const;


private:
    void MarkRenderTransformChanged();
    void SyncSerializedLocalStateFromTransform() const;

    Maths::Transform m_transform;
    PROPERTY(DisplayName("Local Position"), Getter(GetLocalPosition), Setter(SetLocalPosition))
    mutable Maths::Vector3 localPosition;
    PROPERTY(DisplayName("Local Rotation"), Getter(GetLocalRotation), Setter(SetLocalRotation))
    mutable Maths::Quaternion localRotation;
    PROPERTY(DisplayName("Local Scale"), Getter(GetLocalScale), Setter(SetLocalScale))
    mutable Maths::Vector3 localScale{1.0f, 1.0f, 1.0f};
    // Editor state, but stored on the object so it survives a domain reload and a Prefab
    // round trip. Hidden from the Inspector: the row that edits it is the scale chain toggle.
    PROPERTY(DisplayName("Constrain Proportions Scale"), Getter(GetConstrainProportionsScale),
        Setter(SetConstrainProportionsScale), Tag("HideInInspector"))
    bool constrainProportionsScale = false;
    uint64_t m_renderRevision = 1u;
};
} // namespace NLS::Engine
