#pragma once

#include "Core/ResourceManagement/ResourceLifetimeRegistry.h"

#include <functional>
#include <utility>

namespace NLS::Core
{
/**
 * Pinned view of one resource version.
 *
 * A pin keeps the owning manager record alive, so neither a path unload,
 * a replacement registration, nor a trim pass can destroy the object while
 * the pin exists. Unlike a handle's resolver, a pin is fixed to the version
 * it was created from: publishing a newer registration never rebinds it.
 */
template <typename T>
class ResourcePin
{
public:
    using OwnerKeepAlive = std::shared_ptr<const void>;

    ResourcePin() = default;

    ResourcePin(T* resource, OwnerKeepAlive owner)
        : m_resource(resource)
        , m_owner(std::move(owner))
    {
    }

    ResourcePin(const ResourcePin&) = default;
    ResourcePin& operator=(const ResourcePin&) = default;

    ResourcePin(ResourcePin&& other) noexcept
        : m_resource(other.m_resource)
        , m_owner(std::move(other.m_owner))
    {
        other.m_resource = nullptr;
    }

    ResourcePin& operator=(ResourcePin&& other) noexcept
    {
        if (this != &other)
        {
            m_resource = other.m_resource;
            m_owner = std::move(other.m_owner);
            other.m_resource = nullptr;
        }
        return *this;
    }

    ~ResourcePin() = default;

    [[nodiscard]] T* Get() const noexcept { return m_resource; }
    [[nodiscard]] explicit operator bool() const noexcept { return m_resource != nullptr; }
    [[nodiscard]] T* operator->() const noexcept { return m_resource; }
    [[nodiscard]] T& operator*() const noexcept { return *m_resource; }
    [[nodiscard]] std::shared_ptr<T> Share() const noexcept
    {
        return m_owner ? std::shared_ptr<T>(m_owner, m_resource) : std::shared_ptr<T>{};
    }

    /** Explicitly drops the pin; later access reports null. */
    void Reset() noexcept
    {
        m_resource = nullptr;
        m_owner.reset();
    }

private:
    T* m_resource = nullptr;
    OwnerKeepAlive m_owner;
};

template <typename T>
class ResourceHandle
{
public:
    using Resolver = std::function<T*(const ResourceId&)>;

    ResourceHandle() = default;

    ResourceHandle(
        ResourceLifetimeRegistry& registry,
        const ResourceLifetimeAcquireRequest& request,
        Resolver resolver)
        : m_registry(&registry)
        , m_resourceId(registry.Acquire(request))
        , m_ownerToken(request.ownerToken)
        , m_resolver(std::move(resolver))
    {
    }

    ResourceHandle(
        ResourceLifetimeRegistry& registry,
        ResourceId resourceId,
        std::string ownerToken,
        Resolver resolver)
        : m_registry(&registry)
        , m_resourceId(std::move(resourceId))
        , m_ownerToken(std::move(ownerToken))
        , m_resolver(std::move(resolver))
    {
    }

    /** Handle that also keeps the manager record for its version alive. */
    ResourceHandle(
        ResourceLifetimeRegistry& registry,
        ResourceId resourceId,
        std::string ownerToken,
        Resolver resolver,
        std::shared_ptr<const void> ownerKeepAlive)
        : m_registry(&registry)
        , m_resourceId(std::move(resourceId))
        , m_ownerToken(std::move(ownerToken))
        , m_resolver(std::move(resolver))
        , m_ownerKeepAlive(std::move(ownerKeepAlive))
    {
    }

    ResourceHandle(const ResourceHandle&) = delete;
    ResourceHandle& operator=(const ResourceHandle&) = delete;

    ResourceHandle(ResourceHandle&& other) noexcept
    {
        MoveFrom(std::move(other));
    }

    ResourceHandle& operator=(ResourceHandle&& other) noexcept
    {
        if (this != &other)
        {
            Reset();
            MoveFrom(std::move(other));
        }
        return *this;
    }

    ~ResourceHandle()
    {
        Reset();
    }

    /**
     * Borrowed pointer for the duration of the current registered/lease state.
     *
     * Returns null once the version is retired or the generation is stale.
     * The pointer is only guaranteed to stay valid while this handle exists and
     * no unload/replace/trim releases the record; code that stores the pointer
     * across frames must use Pin() instead.
     */
    T* Get() const
    {
        if (m_registry == nullptr || !m_registry->IsGenerationCurrent(m_resourceId) || !m_resolver)
            return nullptr;
        return m_resolver(m_resourceId);
    }

    /**
     * Stable, fixed-version access. Keeps the owning record alive so the
     * resource cannot be destroyed underneath the returned pointer, even if the
     * manager path is unloaded or replaced concurrently.
     */
    ResourcePin<T> Pin() const
    {
        if (m_registry == nullptr || !m_registry->IsGenerationCurrent(m_resourceId) || !m_resolver)
            return {};
        T* resource = m_resolver(m_resourceId);
        if (resource == nullptr)
            return {};
        return ResourcePin<T>(resource, m_ownerKeepAlive);
    }

    bool IsValid() const
    {
        return Get() != nullptr;
    }

    [[nodiscard]] T* operator->() const { return Get(); }

    explicit operator bool() const
    {
        return IsValid();
    }

    const ResourceId& Id() const
    {
        return m_resourceId;
    }

    /** True when the handle keeps its manager record alive against retirement. */
    bool HasOwnerKeepAlive() const
    {
        return m_ownerKeepAlive != nullptr;
    }

    void Reset()
    {
        if (m_registry != nullptr && !m_ownerToken.empty())
            m_registry->Release(m_resourceId, m_ownerToken);

        m_registry = nullptr;
        m_resourceId = {};
        m_ownerToken.clear();
        m_resolver = {};
        m_ownerKeepAlive.reset();
    }

private:
    void MoveFrom(ResourceHandle&& other)
    {
        m_registry = other.m_registry;
        m_resourceId = std::move(other.m_resourceId);
        m_ownerToken = std::move(other.m_ownerToken);
        m_resolver = std::move(other.m_resolver);
        m_ownerKeepAlive = std::move(other.m_ownerKeepAlive);

        other.m_registry = nullptr;
        other.m_resourceId = {};
        other.m_ownerToken.clear();
        other.m_resolver = {};
        other.m_ownerKeepAlive.reset();
    }

    ResourceLifetimeRegistry* m_registry = nullptr;
    ResourceId m_resourceId;
    std::string m_ownerToken;
    Resolver m_resolver;
    std::shared_ptr<const void> m_ownerKeepAlive;
};
}
