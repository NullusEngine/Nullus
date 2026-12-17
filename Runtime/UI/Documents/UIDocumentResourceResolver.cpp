#include "UI/Documents/UIDocumentResourceResolver.h"

#include <memory>
#include <mutex>
#include <utility>

// The interface and its storage only. The runtime implementation that resolves textures through the asset database
// lives in Engine/UI/UIDocumentRuntimeResolver.cpp: it needs the engine's assets and the renderer's texture manager,
// and this target must not reach either -- the engine names this target, so the reverse direction would be a cycle.

namespace NLS::UI
{
    namespace
    {
        std::mutex& ResolverStorageMutex()
        {
            static std::mutex mutex;
            return mutex;
        }

        std::shared_ptr<IUIDocumentResourceResolver>& ResolverStorage()
        {
            static std::shared_ptr<IUIDocumentResourceResolver> resolver;
            return resolver;
        }
    }

    void SetUIDocumentResourceResolver(
        std::shared_ptr<IUIDocumentResourceResolver> resolver)
    {
        std::lock_guard lock(ResolverStorageMutex());
        ResolverStorage() = std::move(resolver);
    }

    std::shared_ptr<IUIDocumentResourceResolver> GetUIDocumentResourceResolver()
    {
        std::lock_guard lock(ResolverStorageMutex());
        return ResolverStorage();
    }

    void ClearUIDocumentResourceResolver()
    {
        SetUIDocumentResourceResolver(nullptr);
    }

    // Returns whatever a host installed; it deliberately does not build one itself.
    //
    // The runtime implementation resolves through the asset database, so it belongs to a target above this one. This
    // core only stores the interface, and a host that wants a resolver installs one with
    // SetUIDocumentResourceResolver during start-up -- which is also what keeps the core free of an engine dependency.
    std::shared_ptr<IUIDocumentResourceResolver>
        EnsureUIDocumentResourceResolver()
    {
        std::lock_guard lock(ResolverStorageMutex());
        return ResolverStorage();
    }
}
