#include "Assets/SourceAssetScanner.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <future>
#include <mutex>
#include <thread>
#include <utility>

namespace NLS::Core
{
struct SourceAssetScanner::Impl
{
    struct Scan
    {
        std::filesystem::path directory;
        std::vector<SourceAssetRoot> roots;
        std::vector<std::filesystem::path> paths;
        std::vector<std::promise<SourceAssetDBRefreshResult>> callers;
        std::vector<SourceAssetScanProgressCallback> progressCallbacks;

        bool Matches(const std::filesystem::path& target, std::span<const SourceAssetRoot> mounts) const
        {
            const auto sameMount = [](const SourceAssetRoot& a, const SourceAssetRoot& b)
            {
                return a.path == b.path && a.readOnly == b.readOnly && a.identityNamespace == b.identityNamespace;
            };
            return directory == target && std::equal(roots.begin(), roots.end(), mounts.begin(), mounts.end(), sameMount);
        }

        void Consolidate(std::span<const std::filesystem::path> requested)
        {
            if (requested.empty())
                paths.clear();
            else if (!paths.empty())
                paths.insert(paths.end(), requested.begin(), requested.end());
        }

        SourceAssetDBRefreshResult Execute() const
        {
            SourceAssetDB database;
            std::string error;
            if (!database.Open(directory, &error))
            {
                SourceAssetDBRefreshResult failed;
                failed.diagnostics.push_back({AssetDiagnosticSeverity::Error, "source-db-open-failed", {}, directory, error});
                return failed;
            }

            // Another process can publish between the scan and the read transaction.
            constexpr int maxAttempts = 3;
            for (int attempt = 0; attempt < maxAttempts; ++attempt)
            {
                SourceAssetDBRefreshResult result;
                if (progressCallbacks.empty())
                {
                    result = database.Refresh(roots, paths);
                }
                else
                {
                    const SourceAssetScanProgressCallback progress =
                        [this](const size_t completedEntries, const size_t totalEntries)
                    {
                        for (const auto& callback : progressCallbacks)
                            if (callback)
                                callback(completedEntries, totalEntries);
                    };
                    result = database.Refresh(roots, paths, progress);
                }
                if (!result.ok || database.RefreshVersion() == result.refreshVersion)
                    return result;
            }
            SourceAssetDBRefreshResult failed;
            failed.diagnostics.push_back({AssetDiagnosticSeverity::Error, "source-db-refresh-conflict", {}, directory, "The source catalog changed repeatedly while refreshing. Retry the scan."});
            return failed;
        }
    };

    std::mutex mutex;
    std::mutex catalogMutex;
    std::condition_variable pending;
    std::deque<Scan> queue;
    // Set under the mutex before the worker is joined; the wait predicate returns so Run can
    // leave its loop. std::jthread would carry this as a stop_token, but libc++ does not ship
    // jthread before LLVM 19.
    bool stopping = false;
    std::thread worker;

    Impl()
        : worker([this]
                 { Run(); })
    {
    }

    ~Impl()
    {
        {
            const std::lock_guard lock(mutex);
            stopping = true;
        }
        pending.notify_all();
        if (worker.joinable())
            worker.join();
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    void Run()
    {
        for (;;)
        {
            Scan scan;
            {
                std::unique_lock lock(mutex);
                pending.wait(lock, [this]
                             { return stopping || !queue.empty(); });
                if (stopping)
                    return;
                scan = std::move(queue.front());
                queue.pop_front();
            }

            try
            {
                std::unique_lock catalogLock(catalogMutex);
                auto result = scan.Execute();
                catalogLock.unlock();
                while (scan.callers.size() > 1u)
                {
                    scan.callers.back().set_value(result);
                    scan.callers.pop_back();
                }
                scan.callers.back().set_value(std::move(result));
            }
            catch (...)
            {
                for (auto& caller : scan.callers)
                    caller.set_exception(std::current_exception());
            }
        }
    }
};

SourceAssetScanner::SourceAssetScanner()
    : m_impl(std::make_unique<Impl>())
{
}

SourceAssetScanner::~SourceAssetScanner() = default;

bool SourceAssetScanner::IsCurrent(const std::filesystem::path& directory, uint64_t version) const
{
    if (version == 0 || directory.empty())
        return false;
    const std::lock_guard lock(m_impl->catalogMutex);
    SourceAssetDB database;
    return database.Open(directory, nullptr, true) && database.RefreshVersion() == version;
}

std::unordered_map<std::filesystem::path, std::string> SourceAssetScanner::ReadCurrentHashes(
    const std::filesystem::path& directory,
    std::span<const std::filesystem::path> paths) const
{
    std::unordered_map<std::filesystem::path, std::string> result;
    if (directory.empty() || paths.empty())
        return result;

    const std::lock_guard lock(m_impl->catalogMutex);
    SourceAssetDB database;
    if (!database.Open(directory, nullptr, true))
        return result;

    const auto snapshot = database.Read();
    result.reserve(paths.size());
    for (const auto& path : paths)
        if (auto hash = snapshot.GetCurrentFileHash(path))
            result.emplace(path.lexically_normal(), std::move(*hash));
    return result;
}

SourceAssetDBRefreshResult SourceAssetScanner::RefreshAndWait(
    const std::filesystem::path& directory,
    std::span<const SourceAssetRoot> roots,
    std::span<const std::filesystem::path> paths,
    const SourceAssetScanProgressCallback& progress)
{
    if (directory.empty() || roots.empty())
    {
        SourceAssetDBRefreshResult failed;
        failed.diagnostics.push_back({AssetDiagnosticSeverity::Error, "asset-root-invalid", {}, directory, "A source catalog directory and at least one mount are required."});
        return failed;
    }
    const auto target = NormalizeAssetPath(directory);
    std::future<SourceAssetDBRefreshResult> result;
    {
        const std::lock_guard lock(m_impl->mutex);
        auto& queue = m_impl->queue;
        if (queue.empty() || !queue.back().Matches(target, roots))
        {
            auto& scan = queue.emplace_back();
            scan.directory = target;
            scan.roots.assign(roots.begin(), roots.end());
            scan.paths.assign(paths.begin(), paths.end());
        }
        else
        {
            queue.back().Consolidate(paths);
        }
        if (progress)
            queue.back().progressCallbacks.push_back(progress);
        result = queue.back().callers.emplace_back().get_future();
    }
    m_impl->pending.notify_one();
    return result.get();
}
} // namespace NLS::Core
