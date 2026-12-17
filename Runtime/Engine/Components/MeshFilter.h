#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "Components/Component.h"
#include "EngineDef.h"
#include "Eventing/Event.h"
#include "Reflection/Macros.h"
#include "Rendering/Resources/Mesh.h"
#include "Serialize/ObjectRef.h"
#include "Components/MeshFilter.generated.h"

namespace NLS::Engine
{
    CLASS(NLS_ENGINE_API MeshFilter, ComponentMenu("Mesh/Mesh Filter"), Tag("DisallowMultipleComponent"), Icon("editor.icon.asset.mesh")) : public Component
    {
    public:
        GENERATED_BODY()
        using Mesh = NLS::Render::Mesh;

        MeshFilter();
        MeshFilter(const MeshFilter& other);
        MeshFilter& operator=(const MeshFilter& other);
        ~MeshFilter() override;

        void SetMesh(Mesh* p_mesh);
        void SetResolvedMeshFromReference(Mesh* p_mesh);
        void SetResolvedTransientMeshFromReference(std::shared_ptr<Mesh> p_mesh);
        bool HasResolvedTransientMesh() const;
        std::shared_ptr<Mesh> GetResolvedTransientMesh() const;
        Mesh* ResolveMesh();
        uint64_t GetRenderRevision() const;
        void SetMeshPath(const std::string& p_path);

        FUNCTION()
        NLS::Engine::ObjectRef<Mesh> GetMeshReference() const;
        FUNCTION()
        void SetMeshReference(NLS::Engine::ObjectRef<Mesh> p_reference);
        void SetMeshObjectIdentifier(const NLS::Engine::ObjectIdentifier& p_identifier);
        // Records an external asset reference during deferred object graph load without forcing renderer refresh.
        void SetDeferredMeshObjectIdentifierHint(const NLS::Engine::ObjectIdentifier& p_identifier);

        std::string GetModelPath() const;
        void SetModelPath(const std::string& p_path);
        void SetModelPathHint(const std::string& p_path);

    private:
        void NotifyMeshChanged();
        void SetMeshObjectIdentifierInternal(
            const NLS::Engine::ObjectIdentifier& p_identifier,
            bool notify);

        PROPERTY(DisplayName("Mesh"), Getter(GetMeshReference), Setter(SetMeshReference))
        NLS::Engine::ObjectRef<Mesh> mesh;
        std::shared_ptr<Mesh> m_transientMesh;
        std::string m_meshPath;
        std::string m_failedMeshPath;
        uint64_t m_renderRevision = 1u;
    };
}
