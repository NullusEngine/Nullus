#include "UI/Panels/WindowBackendManager.h"

namespace NLS::UI
{
IWindowBackend* WindowBackendManager::Create(const EntityId id, std::unique_ptr<IWindowBackend> backend)
{
    if (!id.IsValid() || !backend)
        return nullptr;
    const auto found = m_backends.find(id);
    if (found != m_backends.end())
        return nullptr;
    auto* raw = backend.get();
    m_backends.emplace(id, std::move(backend));
    return raw;
}

IWindowBackend* WindowBackendManager::Find(const EntityId id) const
{
    const auto found = m_backends.find(id);
    return found == m_backends.end() ? nullptr : found->second.get();
}

bool WindowBackendManager::Remove(const EntityId id)
{
    return m_backends.erase(id) != 0u;
}

void WindowBackendManager::Clear()
{
    m_backends.clear();
}

void WindowBackendManager::RepaintAll()
{
    for (auto& [id, backend] : m_backends)
    {
        (void)id;
        (void)backend->Repaint();
    }
}

void WindowBackendManager::RenderAll(const std::function<void(const UIRenderCommand&)>& visitor)
{
    for (auto& [id, backend] : m_backends)
    {
        (void)id;
        backend->Render(visitor);
    }
}
}
