#include "Assets/HashDB.h"
#include "Assets/AssetPath.h"
#include "Assets/ArtifactManifest.h"
#include "Assets/ContentHash.h"

#include <algorithm>
#include <charconv>
#include <mutex>
#include <thread>
#include <vector>
#include "Jobs/JoinableThread.h"

namespace NLS::Core
{
std::optional<HashDB::Row> HashDB::Row::Parse(std::string_view bytes)
{
    const auto split = bytes.find('\t');
    if (split == std::string_view::npos || !split)
        return std::nullopt;
    int64_t stamp = 0;
    const auto end = bytes.data() + bytes.size();
    const auto result = std::from_chars(bytes.data() + split + 1, end, stamp);
    if (result.ec != std::errc{} || result.ptr != end || !stamp)
        return std::nullopt;
    std::string hash(bytes.substr(0, split));
    if (!IsArtifactStorageFileName(hash))
        return std::nullopt;
    return Row{std::move(hash), stamp};
}

std::string HashDB::Row::Encode() const
{
    return hash + "\t" + std::to_string(mtime);
}

int64_t HashDB::FileMtimeTicks(const std::filesystem::path& path)
{
    std::error_code error;
    const auto time = std::filesystem::last_write_time(path, error);
    if (error)
        return 0;
    return static_cast<int64_t>(time.time_since_epoch().count());
}

std::optional<HashDB::Row> HashDB::StableHash(const Rows& cached, const std::filesystem::path& path, int64_t stamp)
{
    const auto previous = cached.find(NormalizeAssetPath(path).generic_string());
    constexpr int maxAttempts = 3;
    for (int attempt = 0; attempt < maxAttempts; ++attempt)
    {
        if (stamp == 0)
            return std::nullopt;
        if (previous != cached.end() && previous->second.mtime == stamp)
            return previous->second;
        try
        {
            auto hash = HashContentFile(path);
            m_calculations.fetch_add(1, std::memory_order_relaxed);
#if defined(NLS_ENABLE_TEST_HOOKS)
            if (m_afterHash)
                m_afterHash(path);
#endif
            const auto after = FileMtimeTicks(path);
            if (after == stamp)
                return Row{std::move(hash), stamp};
            stamp = after;
        }
        catch (const std::exception&)
        {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

void HashDB::HashEntries(
    const Rows& cached,
    std::span<DirEntry> entries,
    const ProgressCallback& progress)
{
    std::atomic<size_t> nextEntry = 0;
    std::mutex progressMutex;
    size_t completedEntries = 0;
    const auto hashEntries = [&]
    {
        for (;;)
        {
            const auto index = nextEntry.fetch_add(1, std::memory_order_relaxed);
            if (index >= entries.size())
                return;
            auto& item = entries[index];
            item.sourceHash = StableHash(cached, item.absolutePath, item.mtime);
            if (item.metaExists)
                item.metaHash = StableHash(cached, item.metaPath, item.metaMtime);
            if (progress)
            {
                std::lock_guard lock(progressMutex);
                progress(++completedEntries, entries.size());
            }
        }
    };
    const auto workers = std::min<size_t>(std::clamp(std::thread::hardware_concurrency(), 1u, 8u), (entries.size() + 15u) / 16u);
    NLS::Base::JoinableThreadGroup threads;
    for (size_t worker = 1; worker < workers; ++worker)
        threads.Start(hashEntries);
    hashEntries();
}
} // namespace NLS::Core
