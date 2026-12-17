#include "Assets/BlockCacheReader.h"

#include "Assets/ContentSource.h"
#include "Filesystem/FileSystemQuery.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace NLS::Core
{
size_t BlockCacheReader::DefaultCacheSize()
{
    return 1024u * 7u;
}

BlockCacheReader::BlockCacheReader(
    std::filesystem::path path,
    const size_t cacheSize,
    const bool prefetchNextBlock)
    : m_cacheSize(cacheSize)
    , m_prefetchNextBlock(prefetchNextBlock)
{
    if (m_cacheSize == 0u)
        return;

    if (const auto resolved = ContentSourceTable::Get().ResolveContentPath(path))
    {
        const auto size = resolved->source->GetSize(resolved->relativePath);
        if (!size)
            return;
        m_source = resolved->source;
        m_sourceKey = resolved->relativePath;
        m_size = *size;
    }
    else
    {
        const auto size = FilesystemQuery::FileSize(path);
        if (!size.Ok())
            return;
        m_input.open(path, std::ios::binary);
        if (!m_input)
            return;
        m_size = size.value;
    }
    m_valid = true;
}

bool BlockCacheReader::ReadBacking(const uint64_t offset, void* destination, const size_t bytes)
{
    if (m_source)
        return m_source->ReadAt(m_sourceKey, offset, destination, bytes, nullptr);
    if (offset > static_cast<uint64_t>((std::numeric_limits<std::streamoff>::max)()) || bytes > static_cast<size_t>((std::numeric_limits<std::streamsize>::max)()))
        return false;

    m_input.clear();
    m_input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!m_input)
        return false;
    m_input.read(static_cast<char*>(destination), static_cast<std::streamsize>(bytes));
    return m_input.gcount() == static_cast<std::streamsize>(bytes);
}

bool BlockCacheReader::IsCancelled(const std::atomic_bool* cancellationFlag)
{
    return cancellationFlag != nullptr && cancellationFlag->load(std::memory_order_acquire);
}

bool BlockCacheReader::LoadBlockIntoSlot(const size_t slotIndex, const size_t blockIndex)
{
    if (!m_size || blockIndex > (m_size - 1u) / m_cacheSize)
        return false;
    auto& block = m_blocks[slotIndex];
    if (block.locked)
        return false;
    const uint64_t offset = static_cast<uint64_t>(blockIndex) * m_cacheSize;
    const auto wanted = static_cast<size_t>(std::min<uint64_t>(m_cacheSize, m_size - offset));
    block.block.reset();
    block.validBytes = 0;
    block.data.resize(wanted);
    if (!ReadBacking(offset, block.data.data(), wanted))
        return false;

    ++m_stats.blockLoads;
    m_nextSlot = slotIndex ^ 1u;
    block.block = blockIndex;
    block.validBytes = wanted;
    return true;
}

int BlockCacheReader::FindSlotForBlock(const size_t blockIndex) const
{
    for (size_t slotIndex = 0u; slotIndex < 2u; ++slotIndex)
    {
        if (m_blocks[slotIndex].block == blockIndex)
            return static_cast<int>(slotIndex);
    }
    return -1;
}

int BlockCacheReader::AcquireSlot(const size_t blockIndex)
{
    if (const int hit = FindSlotForBlock(blockIndex); hit >= 0)
    {
        ++m_stats.blockHits;
        return hit;
    }

    const auto slot = m_blocks[m_nextSlot].locked ? m_nextSlot ^ 1u : m_nextSlot;
    return LoadBlockIntoSlot(slot, blockIndex) ? static_cast<int>(slot) : -1;
}

bool BlockCacheReader::ReadRange(
    uint64_t offset,
    void* destination,
    const size_t byteCount,
    const std::atomic_bool* cancellationFlag)
{
    if (!m_valid || IsCancelled(cancellationFlag))
        return false;
    if (byteCount == 0u)
        return offset <= m_size;
    if (destination == nullptr)
        return false;
    if (offset > m_size || byteCount > m_size - offset)
        return false;

    auto* output = static_cast<uint8_t*>(destination);
    size_t remaining = byteCount;
    while (remaining > 0u)
    {
        if (IsCancelled(cancellationFlag))
            return false;

        // Read long sequential spans directly into their final buffer.
        if (remaining / m_cacheSize >= 2u)
        {
            const auto bytes = std::min<size_t>(remaining, 256u * 1024u);
            if (!ReadBacking(offset, output, bytes))
                return false;
            m_stats.bytesRead += bytes;
            output += bytes;
            offset += bytes;
            remaining -= bytes;
            continue;
        }
        const size_t blockIndex = static_cast<size_t>(offset / m_cacheSize);
        const size_t offsetInBlock = static_cast<size_t>(offset % m_cacheSize);
        const int slot = AcquireSlot(blockIndex);
        if (slot < 0)
            return false;

        const CacheBlock& block = m_blocks[static_cast<size_t>(slot)];
        const size_t available = block.validBytes - offsetInBlock;
        const size_t copied = std::min(remaining, available);
        m_stats.bytesRead += copied;
        std::memcpy(output, block.data.data() + offsetInBlock, copied);
        output += copied;
        offset += copied;
        remaining -= copied;
    }
    return !IsCancelled(cancellationFlag);
}

bool BlockCacheReader::LockBlock(size_t blockIndex, const uint8_t** begin, const uint8_t** end)
{
    if (!m_valid || begin == nullptr || end == nullptr)
        return false;

    for (const auto& block : m_blocks)
    {
        if (block.locked)
            return false;
    }

    const int slot = AcquireSlot(blockIndex);
    if (slot < 0)
        return false;

    CacheBlock& block = m_blocks[static_cast<size_t>(slot)];
    block.locked = true;
    *begin = block.data.data();
    *end = block.data.data() + block.validBytes;

    if (m_prefetchNextBlock && blockIndex < (m_size - 1u) / m_cacheSize)
    {
        const auto next = blockIndex + 1u;
        if (FindSlotForBlock(next) < 0)
            (void)LoadBlockIntoSlot(static_cast<size_t>(slot) ^ 1u, next);
    }
    return true;
}

void BlockCacheReader::UnlockBlock(const size_t blockIndex)
{
    if (const int slot = FindSlotForBlock(blockIndex); slot >= 0)
        m_blocks[static_cast<size_t>(slot)].locked = false;
}
} // namespace NLS::Core
