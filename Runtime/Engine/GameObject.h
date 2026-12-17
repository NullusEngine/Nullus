#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include "Containers/Vector.h"
#include "EngineDef.h"
#include "Reflection/Macros.h"
#include "Reflection/Object.h"
#include "Reflection/Type.h"
#include "Eventing/Event.h"
#include "Components/Component.h"
#include "GameObject.generated.h"
namespace NLS::Engine
{
    class Scene;
    class TransformComponent;
    class SortingGroupComponent;
    /** @brief Stable bit assignments shared by scene data and the editor's Static controls. */
    struct StaticEditorFlags final
    {
        static constexpr int32_t ContributeGI = 1 << 0;
        static constexpr int32_t BatchingStatic = 1 << 2;
        static constexpr int32_t ReflectionProbeStatic = 1 << 6;
        static constexpr int32_t All = ContributeGI | BatchingStatic | ReflectionProbeStatic;
    };

CLASS(NLS_ENGINE_API GameObject, Scriptable) : public NLS::Object
{
public:
    GENERATED_BODY()
    GameObject(const std::string& p_name, const std::string& p_tag = "Untagged");
    struct SilentCreationTag {};
    GameObject(SilentCreationTag, const std::string& p_name, const std::string& p_tag = "Untagged");
    ~GameObject();
    template<typename T>
    T* AddComponent(const std::function<void(Component*)>& func = {});
    template<typename T>
    T* GetComponent(bool includeSubType = true) const;
    const std::vector<std::unique_ptr<Component>>& GetComponents() const
    {
        return m_vComponents;
    }
    bool RemoveComponent(Component* component);
    bool MoveComponent(Component* component, size_t index);

    Component* AddComponent(meta::Type type, const std::function<void(Component*)>& func = {});
    Component* GetComponent(meta::Type type, bool includeSubType = true) const;
    /**
     * Enable or disable the actor
     * @param p_active
     */
    FUNCTION(Scriptable)
    void SetActive(bool p_active);

    /**
     * Creates a primitive child in the scene that owns this object.
     * The returned object is owned by that scene and must not be deleted by
     * the caller.
     */
    FUNCTION(Scriptable)
    GameObject* CreatePrimitive(const std::string& p_typeName = "Cube");

    /**
     * Returns true if the actor is active, ignoring his parent (if any) active state
     */
    FUNCTION(Scriptable)
    bool IsSelfActive() const;

    FUNCTION(Scriptable)
    bool GetActive() const
    {
        return IsSelfActive();
    }

    /**
     * Returns true if the actor is and his recursive parents (if any) are active
     */
    bool IsActive() const;

    FUNCTION(Scriptable)
    TransformComponent* GetTransform() const
    {
        return m_transform;
    }

    FUNCTION(Scriptable)
    const std::string& GetName() const
    {
        return name;
    }
    /**
     * Defines a new name for the actor
     * @param p_name
     */
    FUNCTION(Scriptable)
    // Out of line because it reports the rename to the owning scene, and the
    // scene definition is not available where this class is declared.
    void SetName(const std::string& p_name);
    /**
     * Returns true if the actor is not marked as destroyed
     */
    bool IsAlive() const
    {
        return !m_destroyed;
    }
    Scene* GetScene() const { return m_scene; }
    /**
     * Defines a new tag for the actor
     * @param p_tag
     */
    FUNCTION(Scriptable)
    void SetTag(const std::string& p_tag)
    {
        if (p_tag.empty() ? tag == "Untagged" : tag == p_tag)
            return;
        tag = p_tag.empty() ? "Untagged" : p_tag;
        MarkPropertiesChanged();
    }
    /**
     * Return the current tag of the actor
     */
    FUNCTION(Scriptable)
    const std::string& GetTag() const
    {
        return tag;
    }

    /**
     * @brief Override the editor icon used for this object.
     * @param id Registered icon ID, or an empty string to infer it from components.
     */
    FUNCTION()
    void SetIconId(const std::string& id)
    {
        if (iconId == id)
            return;
        iconId = id;
        MarkPropertiesChanged();
    }

    /**
     * @brief Read the explicit editor icon selection.
     * @return Stored icon ID or an empty string for automatic selection.
     */
    FUNCTION()
    const std::string& GetIconId() const
    {
        return iconId;
    }

    FUNCTION()
    void SetLayer(int p_layer)
    {
        const int clampedLayer = p_layer < 0 ? 0 : (p_layer > 31 ? 31 : p_layer);
        if (layer == clampedLayer)
            return;
        layer = clampedLayer;
        MarkPropertiesChanged();
        MarkRenderStateChanged();
    }

    FUNCTION()
    int GetLayer() const
    {
        return layer;
    }

    /**
     * @brief Replace the static flags used by editor systems.
     * @param flags Bitwise combination of StaticEditorFlags.
     */
    FUNCTION()
    void SetStaticEditorFlags(int32_t flags)
    {
        if (staticEditorFlags == flags)
            return;
        staticEditorFlags = flags;
        MarkPropertiesChanged();
    }

    /**
     * @brief Read the static flags for this object.
     * @return The stored mask, including legacy bits.
     */
    FUNCTION()
    int32_t GetStaticEditorFlags() const
    {
        return staticEditorFlags;
    }

    /**
     * @brief Set or clear the supported static flags, preserving unrecognized bits.
     * @param enabled Whether to enable every flag.
     */
    FUNCTION()
    void SetIsStatic(bool enabled)
    {
        SetStaticEditorFlags(enabled ? staticEditorFlags | StaticEditorFlags::All : staticEditorFlags & ~StaticEditorFlags::All);
    }

    /**
     * @brief Check if any supported static flag is enabled.
     * @return True for both partial and full masks.
     */
    FUNCTION()
    bool GetIsStatic() const
    {
        return (GetStaticEditorFlags() & StaticEditorFlags::All) != 0;
    }

    /**
     * Called when the actor enter in collision with another physical object
     * @param p_otherObject
     */
    void OnCollisionEnter(GameObject& p_otherObject);

    /**
     * Called when the actor is in collision with another physical object
     * @param p_otherObject
     */
    void OnCollisionStay(GameObject& p_otherObject);

    /**
     * Called when the actor exit from collision with another physical object
     * @param p_otherObject
     */
    void OnCollisionExit(GameObject& p_otherObject);

    /**
     * Called when the actor enter in trigger with another physical object
     * @param p_otherObject
     */
    void OnTriggerEnter(GameObject& p_otherObject);

    /**
     * Called when the actor is in trigger with another physical object
     * @param p_otherObject
     */
    void OnTriggerStay(GameObject& p_otherObject);

    /**
     * Called when the actor exit from trigger with another physical object
     * @param p_otherObject
     */
    void OnTriggerExit(GameObject& p_otherObject);

    /**
     * Set an actor as the parent of this actor
     * @param p_parent
     */
    void SetParent(GameObject& p_parent);

    /**
     * Detach from the parent
     */
    void DetachFromParent();

    /**
     * Returns true if this actor transform is descendant of the actor
     * @param p_actor
     */
    bool IsDescendantOf(const GameObject* p_actor) const;

    /**
     * Returns true if the actor has a parent
     */
    bool HasParent() const;

    /**
     * Returns the parents of this actor (Or nullptr if no parent)
     */
    GameObject* GetParent() const;

    /**
     * Returns the children of this actor
     */
    NLS::Vector<GameObject*, NLS::Base::AllocationCategory::Engine>& GetChildren();
    const NLS::Vector<GameObject*, NLS::Base::AllocationCategory::Engine>& GetChildren() const;

    
	/**
     * Mark the Actor as "Destroyed". A "Destroyed" actor will be removed from the scene by the scene itself
     */
    void MarkAsDestroy();

    /**
     * Defines if the actor is sleeping or not.
     * A sleeping actor will not trigger methods suchs as OnEnable, OnDisable and OnDestroyed
     * @param p_sleeping
     */
    void SetSleeping(bool p_sleeping) { m_sleeping = p_sleeping; }
    void SetEditorTransient(bool transient)
    {
        if (m_editorTransient == transient)
            return;
        m_editorTransient = transient;
        MarkPropertiesChanged();
    }
    bool IsEditorTransient() const { return m_editorTransient; }
    uint64_t GetRenderStateRevision() const { return m_renderStateRevision; }
    /**
     * @brief Identifies changes to the object's own properties, independent of transform motion.
     * @return Revision local to this object.
     */
    [[nodiscard]] uint64_t GetPropertyRevision() const
    {
        return m_propertyRevision;
    }
    /**
     * @brief Tracks additions, removals and reordering of owned components.
     * @return Revision of this object's component list.
     */
    [[nodiscard]] uint64_t GetComponentRevision() const
    {
        return m_componentRevision;
    }
    bool HasAwaked() const { return m_awaked; }
    bool HasStarted() const { return m_started; }
    void SetSourceObjectKey(std::string sourceObjectKey)
    {
        if (m_sourceObjectKey == sourceObjectKey)
            return;
        m_sourceObjectKey = std::move(sourceObjectKey);
        MarkRenderStateChanged();
    }
    const std::string& GetSourceObjectKey() const { return m_sourceObjectKey; }
    void SetLargeSceneHLODMetadata(std::string metadataJson)
    {
        if (m_largeSceneHLODMetadataJson == metadataJson)
            return;
        m_largeSceneHLODMetadataJson = std::move(metadataJson);
        MarkRenderStateChanged();
    }
    const std::string& GetLargeSceneHLODMetadata() const { return m_largeSceneHLODMetadataJson; }
    /**
     * Called when the scene start or when the actor gets enabled for the first time during play mode
     * This method will always be called in an ordered triple:
     * - OnAwake()
     * - OnEnable()
     * - OnStart()
     */
    void OnAwake();

    /**
     * Called when the scene start or when the actor gets enabled for the first time during play mode
     * This method will always be called in an ordered triple:
     * - OnAwake()
     * - OnEnable()
     * - OnStart()
     */
    void OnStart();

    /**
     * Called when the actor gets enabled (SetActive set to true) or at scene start if the actor is hierarchically active.
     * This method can be called in an ordered triple at scene start:
     * - OnAwake()
     * - OnEnable()
     * - OnStart()
     * Or can be called solo if the actor hierarchical active state changed to true and the actor already gets awaked
     * Conditions:
     * - Play mode only
     */
    void OnEnable();

    /**
     * Called when the actor hierarchical active state changed to false or gets destroyed while being hierarchically active
     * Conditions:
     * - Play mode only
     */
    void OnDisable();

    /**
     * Called when the actor gets destroyed if it has been awaked
     * Conditions:
     * - Play mode only
     */
    void OnDestroy();

    /**
     * Called every frame
     * @param p_deltaTime
     */
    void OnUpdate(float p_deltaTime);

    /**
     * Called every physics frame
     * @param p_deltaTime
     */
    void OnFixedUpdate(float p_deltaTime);

    /**
     * Called every frame after OnUpdate
     * @param p_deltaTime
     */
    void OnLateUpdate(float p_deltaTime);

private:
    friend class Scene;
    friend class Component;
    friend class SortingGroupComponent;

    void SetScene(Scene* p_scene) { m_scene = p_scene; }

    /**
     * @brief Deleted copy constructor
     * @param p_actor
     */
    GameObject(const GameObject& p_actor) = delete;
    GameObject& operator=(const GameObject& p_actor) = delete;

    void RecursiveActiveUpdate();
    void RecursiveWasActiveUpdate();
    void MarkRenderStateChanged();

public:
    /* Some events that are triggered when an action occur on the actor instance */
    ::NLS::Event<::NLS::Engine::Component*> ComponentAddedEvent;
    ::NLS::Event<::NLS::Engine::Component*> ComponentRemovedEvent;

    /* Some events that are triggered when an action occur on any actor */
    static Event<GameObject&> DestroyedEvent;
    static Event<GameObject&> MarkedDestroyEvent;
    static Event<GameObject&> CreatedEvent;
    static Event<GameObject&, GameObject&> AttachEvent;
    static Event<GameObject&> DettachEvent;

protected:
    std::vector<std::unique_ptr<Component>> m_vComponents;

    // TypeID -> index into m_vComponents. Only the exact-type lookup is
    // indexed; GetComponent(includeSubType) still walks the vector because a
    // base-type query has to consider every derived component.
    // Rebuilt lazily: AddComponent/RemoveComponent/MoveComponent mark it
    // dirty instead of paying an update on every structural change.
    /** @brief Invalidates the object's property data and the owning scene's hierarchy. */
    void MarkPropertiesChanged();
    /** @brief Invalidates the component lookup and membership revision before callbacks observe the change. */
    void MarkComponentsChanged();
    void RebuildComponentIndexIfDirty() const;
    mutable std::unordered_map<meta::TypeID, size_t> m_componentIndex;
    mutable bool m_componentIndexDirty = true;
    PROPERTY(DisplayName("Active"), Getter(GetActive), Setter(SetActive))
    bool active;
    PROPERTY(DisplayName("Name"), Getter(GetName), Setter(SetName))
    std::string name;
    /* Settings */
    PROPERTY(DisplayName("Tag"), Getter(GetTag), Setter(SetTag))
    std::string tag;
    PROPERTY(DisplayName("Icon"), Getter(GetIconId), Setter(SetIconId))
    std::string iconId;
    PROPERTY(DisplayName("Layer"), Getter(GetLayer), Setter(SetLayer))
    int layer = 0;
    PROPERTY(DisplayName("Static"), Getter(GetStaticEditorFlags), Setter(SetStaticEditorFlags))
    int32_t staticEditorFlags = 0;

    /* Internal settings */
    bool m_destroyed = false;
    bool m_sleeping = true;
    bool m_awaked = false;
    bool m_started = false;
    bool m_wasActive = false;
    bool m_editorTransient = false;
    uint64_t m_renderStateRevision = 1u;
    uint64_t m_propertyRevision = 1u;
    uint64_t m_componentRevision = 1u;
    std::string m_sourceObjectKey;
    std::string m_largeSceneHLODMetadataJson;
    /* Parenting system stuff */
    GameObject* m_parent = nullptr;
    NLS::Vector<GameObject*, NLS::Base::AllocationCategory::Engine> m_children;
    Scene* m_scene = nullptr;
    ::NLS::ListenerID m_sceneComponentAddedListener = ::NLS::InvalidListenerID;
    ::NLS::ListenerID m_sceneComponentRemovedListener = ::NLS::InvalidListenerID;
    TransformComponent* m_transform = nullptr;
};

} // namespace NLS::Engine

#include "GameObject.inl"
