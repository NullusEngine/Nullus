#include "Assets/AssetImportManager.h"

#include "Jobs/JoinableThread.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdlib>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>
#include <utility>

namespace NLS::Core
{
namespace
{
constexpr size_t batchSize = 8;
constexpr size_t maxPasses = 3;
using Queue = std::vector<std::pair<int, const std::string*>>;

size_t WorkerCount(size_t count)
{
    const auto hardware = std::thread::hardware_concurrency();
    size_t desired = hardware > 2u ? hardware - 2u : 1u;
    if (const char* value = std::getenv("NLS_ASSET_IMPORT_WORKERS"))
    {
        const std::string_view text(value);
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), desired);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
            desired = 1;
    }
    return std::clamp(desired, size_t{1}, count);
}

std::array<Queue, 2> CategorizeAssets(std::span<const std::string> paths, const AssetImportManager::Operations& operations)
{
    std::array<Queue, 2> queues;
    std::unordered_set<std::string_view> seen;
    for (const auto& path : paths)
    {
        if (!seen.insert(path).second)
            continue;
        const auto category = operations.categorize(path);
        queues[category.script ? 0 : 1].emplace_back(category.order, &path);
    }
    const auto earlier = [](const auto& a, const auto& b)
    {
        return a.first < b.first;
    };
    for (auto& queue : queues)
        std::stable_sort(queue.begin(), queue.end(), earlier);
    return queues;
}

bool ImportBatch(std::span<const Queue::value_type> items, const AssetImportManager::Operations& operations)
{
    std::atomic<size_t> next{0};
    std::array<bool, batchSize> succeeded{};
    const auto importOne = [&](size_t index)
    {
        try
        {
            return operations.importOne(*items[index].second);
        }
        catch (...)
        {
            return false;
        }
    };
    const auto work = [&]
    {
        for (;;)
        {
            const auto index = next.fetch_add(1, std::memory_order_relaxed);
            if (index >= items.size())
                return;
            succeeded[index] = importOne(index);
        }
    };

    const auto count = WorkerCount(items.size());
    operations.beginBatch();
    {
        NLS::Base::JoinableThreadGroup workers;
        for (size_t i = 1; i < count; ++i)
            workers.Start(work);
        work();
    }

    // A concurrent import may have published a dependency during this batch.
    bool imported = true;
    for (size_t i = 0; i < items.size(); ++i)
    {
        if (!succeeded[i] && (count == 1 || !importOne(i)))
            imported = false;
    }
    return operations.endBatch() && imported;
}
} // namespace

AssetImportManager::Result AssetImportManager::Run(std::span<const std::string> paths, const Operations& operations)
{
    if (paths.empty())
        return Result::Succeeded;

    for (size_t pass = 0; pass < maxPasses; ++pass)
    {
        if (pass != 0 && !operations.refresh())
            return Result::Failed;
        if (!operations.isCurrent())
            continue;
        const auto queues = CategorizeAssets(paths, operations);
        bool current = true;
        for (const auto& queue : queues)
        {
            for (size_t offset = 0; offset < queue.size(); offset += batchSize)
            {
                const auto count = std::min(batchSize, queue.size() - offset);
                if (!ImportBatch(std::span(queue).subspan(offset, count), operations))
                    return Result::Failed;
            }
            current = operations.isCurrent();
            if (!current)
                break;
        }
        if (current)
            return Result::Succeeded;
    }
    return Result::CatalogConflict;
}

void AssetImportManager::StartEditing()
{
    const std::lock_guard lock(m_mutex);
    ++m_editingDepth;
}

bool AssetImportManager::StopEditing()
{
    const std::lock_guard lock(m_mutex);
    if (!m_editingDepth)
        return false;
    --m_editingDepth;
    return true;
}

bool AssetImportManager::IsEditing() const
{
    const std::lock_guard lock(m_mutex);
    return m_editingDepth != 0;
}

bool AssetImportManager::Postpone(const std::string& path, bool force)
{
    const std::lock_guard lock(m_mutex);
    if (!m_editingDepth)
        return false;
    const auto found = std::find_if(m_deferred.begin(), m_deferred.end(), [&](const DeferredImport& item)
                                    { return item.path == path; });
    if (found == m_deferred.end())
        m_deferred.push_back({path, force});
    else
        found->force |= force;
    return true;
}

std::vector<AssetImportManager::DeferredImport> AssetImportManager::TakeDeferredImports()
{
    const std::lock_guard lock(m_mutex);
    if (m_editingDepth)
        return {};
    return std::exchange(m_deferred, {});
}

size_t AssetImportManager::QueuedCount() const
{
    const std::lock_guard lock(m_mutex);
    return m_deferred.size();
}

void AssetImportManager::RecordCompletion()
{
    m_completed.fetch_add(1u, std::memory_order_relaxed);
}

size_t AssetImportManager::CompletedCount() const
{
    return m_completed.load(std::memory_order_relaxed);
}

void AssetImportManager::BeginBatch()
{
    const std::lock_guard lock(m_mutex);
    ++m_batchDepth;
}

bool AssetImportManager::EndBatch()
{
    const std::lock_guard lock(m_mutex);
    if (!m_batchDepth || (!m_prepared.empty() && m_prepared.back().depth == m_batchDepth))
        return false;
    --m_batchDepth;
    return true;
}

bool AssetImportManager::DefersPublication() const
{
    const std::lock_guard lock(m_mutex);
    return m_editingDepth || m_batchDepth;
}

NLS::Guid AssetImportManager::Prepare()
{
    const std::lock_guard lock(m_mutex);
    const auto id = NLS::Guid::New();
    m_prepared.push_back({id, m_batchDepth + 1u, m_afterPublication.size(), m_batches, m_deferred});
    ++m_batchDepth;
    return id;
}

bool AssetImportManager::FinishPrepared(const NLS::Guid& id, bool commit)
{
    std::vector<std::function<void()>> rollback;
    {
        const std::lock_guard lock(m_mutex);
        if (m_prepared.empty() || m_prepared.back().id != id || m_prepared.back().depth != m_batchDepth)
            return false;
        if (!commit)
        {
            auto& checkpoint = m_prepared.back();
            for (auto& [key, batch] : m_batches)
            {
                const auto found = checkpoint.batches.find(key);
                const auto retained = found == checkpoint.batches.end() ? 0u : found->second.rollback.size();
                while (batch.rollback.size() > retained)
                {
                    rollback.push_back(std::move(batch.rollback.back()));
                    batch.rollback.pop_back();
                }
            }
            m_batches = std::move(checkpoint.batches);
            m_deferred = std::move(checkpoint.deferred);
            m_afterPublication.resize(checkpoint.callbackCount);
        }
        m_prepared.pop_back();
        --m_batchDepth;
    }
    for (auto& action : rollback)
        action();
    return true;
}

bool AssetImportManager::Stage(
    const std::string& key, const std::pair<uint64_t, std::string>& revision, std::vector<Publication> changes)
{
    const std::lock_guard lock(m_mutex);
    auto [found, inserted] = m_batches.try_emplace(key);
    auto& batch = found->second;
    if (inserted)
        batch.revision = revision;
    if (batch.revision != revision)
        return false;
    for (auto& change : changes)
    {
        if (change.validationOptions)
        {
            change.validationOptions->cancel = nullptr;
            change.validationOptions->progress = {};
            change.validationOptions->assetProgress = {};
        }
        const auto match = std::find_if(batch.sources.begin(), batch.sources.end(), [&](const Publication& pending)
                                        { return pending.manifest.sourceAssetId == change.manifest.sourceAssetId && pending.manifest.targetPlatform == change.manifest.targetPlatform; });
        if (match == batch.sources.end())
            batch.sources.push_back(std::move(change));
        else if (change.write || !match->write)
            *match = std::move(change);
    }
    return true;
}

bool AssetImportManager::OnRollback(const std::string& key, std::function<void()> action)
{
    const std::lock_guard lock(m_mutex);
    const auto batch = m_batches.find(key);
    if (batch == m_batches.end())
        return false;
    batch->second.rollback.push_back(std::move(action));
    return true;
}

std::vector<ArtifactManifest> AssetImportManager::PendingManifests(const std::string& key) const
{
    const std::lock_guard lock(m_mutex);
    std::vector<ArtifactManifest> manifests;
    if (const auto batch = m_batches.find(key); batch != m_batches.end())
    {
        for (const auto& publication : batch->second.sources)
        {
            if (!publication.write)
                continue;
            manifests.push_back(publication.manifest);
            manifests.insert(manifests.end(), publication.generated.begin(), publication.generated.end());
        }
    }
    return manifests;
}

std::optional<std::pair<uint64_t, std::string>> AssetImportManager::PendingRevision(const std::string& key) const
{
    const std::lock_guard lock(m_mutex);
    const auto batch = m_batches.find(key);
    if (batch == m_batches.end())
        return std::nullopt;
    return batch->second.revision;
}

std::map<std::string, AssetImportManager::Batch> AssetImportManager::TakeBatches()
{
    const std::lock_guard lock(m_mutex);
    if (m_editingDepth || m_batchDepth)
        return {};
    return std::exchange(m_batches, {});
}

void AssetImportManager::AfterPublication(std::function<void()> callback)
{
    const std::lock_guard lock(m_mutex);
    m_afterPublication.push_back(std::move(callback));
}

void AssetImportManager::FinishPublication(bool committed)
{
    std::vector<std::function<void()>> actions;
    {
        const std::lock_guard lock(m_mutex);
        actions.swap(m_afterPublication);
    }
    if (committed)
    {
        for (auto& action : actions)
            action();
    }
}
} // namespace NLS::Core
