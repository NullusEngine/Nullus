#pragma once

#include "CoreDef.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace NLS::Core
{
class IContentSource;

/**
 * @brief Two-slot block cache for random-access reads from one artifact file.
 * @note Not thread-safe; serialize calls from one reading thread.
 */
class NLS_CORE_API BlockCacheReader
{
public:
    /**
     * @brief Returns the default cache block size in bytes.
     * @return 7 KiB on desktop platforms.
     */
    static size_t DefaultCacheSize();

    /**
     * @brief Opens a file or mounted content path for block-cached reads.
     * @param path File path or mounted content path.
     * @param cacheSize Size of each of the two cache blocks in bytes.
     * @param prefetchNextBlock When true, locking a block also loads the following block.
     */
    explicit BlockCacheReader(
        std::filesystem::path path,
        size_t cacheSize = DefaultCacheSize(),
        bool prefetchNextBlock = false);

    /**
     * @brief Cumulative cache counters since construction.
     */
    struct Stats
    {
        uint64_t blockLoads = 0u;
        uint64_t blockHits = 0u;
        uint64_t bytesRead = 0u;
    };

    BlockCacheReader(const BlockCacheReader&) = delete;
    BlockCacheReader& operator=(const BlockCacheReader&) = delete;
    /// @brief Releases the backing stream and cached blocks.
    ~BlockCacheReader() = default;

    /**
     * @brief Returns whether the backing source was opened successfully.
     * @return True when the source is open and has a known size.
     */
    [[nodiscard]] bool IsOpen() const { return m_valid; }

    /**
     * @brief Returns the size of the backing source in bytes.
     * @return Source size, or 0 when not open.
     */
    [[nodiscard]] uint64_t Size() const { return m_size; }

    /**
     * @brief Returns the size of one cache block in bytes.
     * @return Cache block size.
     */
    [[nodiscard]] size_t CacheSize() const { return m_cacheSize; }

    /**
     * @brief Returns whether prefetching the next block is enabled.
     * @return True when prefetch is enabled.
     */
    [[nodiscard]] bool PrefetchNextBlock() const { return m_prefetchNextBlock; }

    /**
     * @brief Returns cumulative block load/hit and byte counters for hit-rate reporting.
     * @return Snapshot of the counters since construction.
     */
    [[nodiscard]] Stats GetStats() const { return m_stats; }

    /**
     * @brief Enables or disables prefetching the next block.
     * @param enabled True to load the following block when one is locked.
     */
    void SetPrefetchNextBlock(bool enabled) { m_prefetchNextBlock = enabled; }

    /**
     * @brief Reads a byte range, loading cache blocks on demand.
     * @param offset Byte offset in the source.
     * @param destination Output buffer; must hold byteCount bytes when byteCount is nonzero.
     * @param byteCount Number of bytes to read.
     * @param cancellationFlag Optional flag checked between blocks.
     * @return True when the full range was copied.
     */
    bool ReadRange(
        uint64_t offset,
        void* destination,
        size_t byteCount,
        const std::atomic_bool* cancellationFlag = nullptr);

    /**
     * @brief Locks one cache block for direct access.
     * @param blockIndex Index of the file block to lock.
     * @param begin Receives the block buffer start.
     * @param end Receives one past the valid bytes in the block.
     * @return False when a block is already locked or the block cannot be loaded.
     * @note At most one block may be locked at a time.
     */
    bool LockBlock(size_t blockIndex, const uint8_t** begin, const uint8_t** end);

    /**
     * @brief Unlocks a previously locked file block.
     * @param blockIndex Index of the file block passed to LockBlock.
     */
    void UnlockBlock(size_t blockIndex);

private:
    /// @brief One cache slot. The recorded index is set only after a complete read.
    struct CacheBlock
    {
        std::vector<uint8_t> data;
        std::optional<size_t> block;
        size_t validBytes = 0u;
        bool locked = false;
    };

    /// @brief Reads directly from the backing source.
    /// @param offset Byte position in the source.
    /// @param destination Output buffer.
    /// @param bytes Requested byte count.
    /// @return True after reading every requested byte.
    bool ReadBacking(uint64_t offset, void* destination, size_t bytes);

    /// @brief Loads one unlocked slot, including a short final block.
    /// @param slotIndex Destination slot.
    /// @param blockIndex Zero-based source block.
    /// @return True if a complete block is available.
    bool LoadBlockIntoSlot(size_t slotIndex, size_t blockIndex);

    /// @brief Locates a previously loaded block.
    /// @param blockIndex Zero-based source block.
    /// @return The slot index or -1 for a miss.
    int FindSlotForBlock(size_t blockIndex) const;

    /// @brief Reuses a loaded block or fills an unlocked slot.
    /// @param blockIndex Zero-based source block.
    /// @return The slot index or -1 on failure.
    int AcquireSlot(size_t blockIndex);

    /// @brief Checks the optional cancellation request between reads.
    /// @param cancellationFlag Caller-owned cancellation state.
    /// @return True if the caller requested cancellation.
    static bool IsCancelled(const std::atomic_bool* cancellationFlag);

    std::ifstream m_input;
    size_t m_nextSlot = 0u;
    std::shared_ptr<const IContentSource> m_source;
    std::string m_sourceKey;
    uint64_t m_size = 0u;
    size_t m_cacheSize = 0u;
    bool m_prefetchNextBlock = false;
    bool m_valid = false;
    CacheBlock m_blocks[2];
    Stats m_stats;
};
} // namespace NLS::Core
