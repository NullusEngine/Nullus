#pragma once

#include "UI/UIDef.h"
#include "UI/Core/EntityId.h"
#include "UI/Panels/IWindowBackend.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <unordered_map>

namespace NLS::UI
{
    // Owns the per-view backends the editor creates. A view is addressed by EntityId rather than an instance id or a raw
    // pointer, which is what lets a stale event be rejected before reaching a destroyed panel.
    class NLS_UI_API WindowBackendManager final
    {
    public:
        WindowBackendManager() = default;
        ~WindowBackendManager() = default;

        WindowBackendManager(const WindowBackendManager&) = delete;
        WindowBackendManager& operator=(const WindowBackendManager&) = delete;

        [[nodiscard]] IWindowBackend* Create(EntityId id, std::unique_ptr<IWindowBackend> backend);
        [[nodiscard]] IWindowBackend* Find(EntityId id) const;
        bool Remove(EntityId id);
        void Clear();

        void RepaintAll();
        void RenderAll(const std::function<void(const UIRenderCommand&)>& visitor);

        [[nodiscard]] std::size_t GetCount() const { return m_backends.size(); }

    private:
        std::unordered_map<EntityId, std::unique_ptr<IWindowBackend>> m_backends;
    };
}
