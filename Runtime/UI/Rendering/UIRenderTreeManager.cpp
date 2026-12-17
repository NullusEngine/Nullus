#include "UI/Rendering/UIRenderTreeManager.h"

#include "Jobs/JobSystem.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <unordered_map>
#include <utility>

#define XXH_INLINE_ALL
#include "zstd/lib/common/xxhash.h"

namespace NLS::UI
{
namespace
{
uint64_t MixSignature(uint64_t hash, uint64_t value)
{
    hash ^= value;
    hash *= 1099511628211ull;
    return hash;
}

uint64_t MixSignatureFloat(uint64_t hash, float value)
{
    uint32_t bits = 0u;
    std::memcpy(&bits, &value, sizeof(bits));
    return MixSignature(hash, bits);
}

uint64_t HashGeometry(uint64_t hash, std::span<const UIDrawVertex> vertices, std::span<const uint32_t> indices)
{
    // Only tightly packed geometry can be hashed without including indeterminate padding.
    static_assert(sizeof(UIDrawVertex) == 9u * sizeof(float));
    hash = MixSignature(hash, vertices.size());
    if (!vertices.empty())
        hash = XXH64(vertices.data(), vertices.size_bytes(), hash);
    hash = MixSignature(hash, indices.size());
    return indices.empty() ? hash : XXH64(indices.data(), indices.size_bytes(), hash);
}

void HashMaskStack(uint64_t& hash, const UIDrawSnapshot& source, uint32_t stackIndex);

template<typename T>
bool SameGeometry(const std::vector<T>& left, const std::vector<T>& right)
{
    static_assert(std::is_trivially_copyable_v<T>);
    return left.size() == right.size() && (left.empty() || std::memcmp(left.data(), right.data(), left.size() * sizeof(T)) == 0);
}

uint64_t ComputeDrawStateSignature(const UIDrawSnapshot& source)
{
    uint64_t hash = 1469598103934665603ull;
    hash = MixSignature(hash, source.viewportWidth);
    hash = MixSignature(hash, source.viewportHeight);
    hash = MixSignatureFloat(hash, source.dpiScale);

    hash = MixSignature(hash, source.clips.size());
    for (const auto& clip : source.clips)
    {
        hash = MixSignatureFloat(hash, clip.left);
        hash = MixSignatureFloat(hash, clip.top);
        hash = MixSignatureFloat(hash, clip.right);
        hash = MixSignatureFloat(hash, clip.bottom);
    }
    hash = MixSignature(hash, source.batches.size());
    for (const auto& batch : source.batches)
    {
        hash = MixSignature(hash, batch.firstVertex);
        hash = MixSignature(hash, batch.vertexCount);
        hash = MixSignature(hash, batch.firstIndex);
        hash = MixSignature(hash, batch.indexCount);
        hash = MixSignature(hash, batch.clipIndex);
        hash = MixSignature(hash, batch.textureId);
        hash = MixSignature(hash, batch.sortKey);
        hash = MixSignature(hash, batch.textureGeneration);
        hash = MixSignature(hash, batch.maskStackIndex);
        HashMaskStack(hash, source, batch.maskStackIndex);
        hash = MixSignature(hash, batch.stencilWriteRef);
        hash = MixSignature(hash, static_cast<uint64_t>(batch.stencilClear));
        hash = MixSignature(hash, static_cast<uint64_t>(batch.effect.type));
        hash = MixSignatureFloat(hash, batch.effect.radius);
        hash = MixSignatureFloat(hash, batch.effect.offsetX);
        hash = MixSignatureFloat(hash, batch.effect.offsetY);
        for (const float component : batch.effect.color)
            hash = MixSignatureFloat(hash, component);
    }
    hash = MixSignature(hash, source.textRuns.size());
    for (const auto& run : source.textRuns)
    {
        hash = MixSignature(hash, run.text.size());
        if (!run.text.empty())
            hash = XXH64(run.text.data(), run.text.size(), hash);
        hash = MixSignatureFloat(hash, run.x);
        hash = MixSignatureFloat(hash, run.y);
        hash = MixSignatureFloat(hash, run.width);
        hash = MixSignatureFloat(hash, run.height);
        hash = MixSignatureFloat(hash, run.fontSize);
        for (const float component : run.color)
            hash = MixSignatureFloat(hash, component);
        hash = MixSignature(hash, run.clipIndex);
        hash = MixSignature(hash, run.fontAssetId);
        hash = MixSignature(hash, run.sortKey);
        hash = MixSignature(hash, run.fontPixelSize);
        hash = MixSignature(hash, run.batchAnchor);
        hash = MixSignature(hash, static_cast<uint64_t>(run.geometryEmitted));
        hash = MixSignature(hash, run.maskStackIndex);
        hash = MixSignatureFloat(hash, run.letterSpacing);
        hash = MixSignatureFloat(hash, run.paragraphSpacing);
        hash = MixSignatureFloat(hash, run.wordSpacing);
        hash = MixSignature(hash, static_cast<uint64_t>(run.fontStyle));
        hash = MixSignature(hash, static_cast<uint64_t>(run.noWrap));
        hash = MixSignature(hash, static_cast<uint64_t>(run.hasTransform));
        hash = MixSignatureFloat(hash, run.transform.translation.x);
        hash = MixSignatureFloat(hash, run.transform.translation.y);
        hash = MixSignatureFloat(hash, run.transform.scale.x);
        hash = MixSignatureFloat(hash, run.transform.scale.y);
        hash = MixSignatureFloat(hash, run.transform.rotation);
        hash = MixSignatureFloat(hash, run.outlineWidth);
        for (const float component : std::array<float, 4> {
            run.outlineColor.r, run.outlineColor.g, run.outlineColor.b, run.outlineColor.a })
            hash = MixSignatureFloat(hash, component);
        hash = MixSignatureFloat(hash, run.shadowOffset.x);
        hash = MixSignatureFloat(hash, run.shadowOffset.y);
        hash = MixSignatureFloat(hash, run.shadowBlur);
        for (const float component : std::array<float, 4> {
            run.shadowColor.r, run.shadowColor.g, run.shadowColor.b, run.shadowColor.a })
            hash = MixSignatureFloat(hash, component);
        hash = MixSignature(hash, run.colorSpans.size());
        for (const auto& span : run.colorSpans)
        {
            hash = MixSignature(hash, span.first);
            for (const float component : span.second)
                hash = MixSignatureFloat(hash, component);
        }
    }
    hash = MixSignature(hash, source.maskLayers.size());
    for (const auto& maskLayer : source.maskLayers)
    {
        hash = MixSignature(hash, static_cast<uint64_t>(maskLayer.kind));
        hash = MixSignatureFloat(hash, maskLayer.rect.left);
        hash = MixSignatureFloat(hash, maskLayer.rect.top);
        hash = MixSignatureFloat(hash, maskLayer.rect.right);
        hash = MixSignatureFloat(hash, maskLayer.rect.bottom);
        hash = MixSignatureFloat(hash, maskLayer.cornerRadii.x);
        hash = MixSignatureFloat(hash, maskLayer.cornerRadii.y);
        hash = MixSignatureFloat(hash, maskLayer.cornerRadii.z);
        hash = MixSignatureFloat(hash, maskLayer.cornerRadii.w);
        hash = MixSignatureFloat(hash, maskLayer.softness);
        hash = MixSignature(hash, static_cast<uint64_t>(maskLayer.inverted));
        hash = MixSignature(hash, maskLayer.stencilDepth);
        hash = MixSignature(hash, maskLayer.textureId);
        hash = MixSignature(hash, maskLayer.textureGeneration);
    }
    hash = MixSignature(hash, source.maskStacks.size());
    for (const auto& maskStack : source.maskStacks)
    {
        hash = MixSignature(hash, static_cast<uint64_t>(maskStack.layerIndices.size()));
        for (const uint32_t layerIndex : maskStack.layerIndices)
            hash = MixSignature(hash, layerIndex);
    }
    return hash;
}

// Hashes the resolved mask stack of one batch. The stack index alone is not enough: two frames can intern the same
// index for a layer whose shape changed, and a reused command would then keep the old stencil geometry.
void HashMaskStack(uint64_t& hash, const UIDrawSnapshot& source, const uint32_t stackIndex)
{
    if (stackIndex == UIMaskStackNone || stackIndex >= source.maskStacks.size())
        return;
    const auto& stack = source.maskStacks[stackIndex];
    hash = MixSignature(hash, static_cast<uint64_t>(stack.layerIndices.size()));
    for (const uint32_t layerIndex : stack.layerIndices)
    {
        if (layerIndex >= source.maskLayers.size())
            continue;
        const auto& layer = source.maskLayers[layerIndex];
        hash = MixSignature(hash, static_cast<uint64_t>(layer.kind));
        hash = MixSignatureFloat(hash, layer.rect.left);
        hash = MixSignatureFloat(hash, layer.rect.top);
        hash = MixSignatureFloat(hash, layer.rect.right);
        hash = MixSignatureFloat(hash, layer.rect.bottom);
        hash = MixSignatureFloat(hash, layer.cornerRadii.x);
        hash = MixSignatureFloat(hash, layer.cornerRadii.y);
        hash = MixSignatureFloat(hash, layer.cornerRadii.z);
        hash = MixSignatureFloat(hash, layer.cornerRadii.w);
        hash = MixSignatureFloat(hash, layer.softness);
        hash = MixSignature(hash, static_cast<uint64_t>(layer.inverted));
        hash = MixSignature(hash, layer.stencilDepth);
        hash = MixSignature(hash, layer.textureId);
        hash = MixSignature(hash, layer.textureGeneration);
    }
}

bool StoreCommandGeometry(UIRenderDevice& device, UIRenderCommand& command)
{
    const auto allocation = device.Allocate(
        static_cast<uint32_t>(command.vertices.size()),
        static_cast<uint32_t>(command.indices.size()));
    command.allocation = allocation.value_or(UIRenderAllocation{});
    if (!allocation)
        return false;

    auto& page = device.GetPage(allocation->page);
    static_assert(std::is_trivially_copyable_v<UIDrawVertex>);
    std::memcpy(page.vertices.data() + allocation->firstVertex, command.vertices.data(), allocation->vertexCount * sizeof(UIDrawVertex));
    // Keep command indices local for reuse, including compaction into a different page range.
    auto* output = page.indices.data() + allocation->firstIndex;
    for (size_t index = 0u; index < command.indices.size(); ++index)
        output[index] = allocation->firstVertex + command.indices[index];
    return true;
}

bool BuildCommandFromBatch(const UIDrawSnapshot& source, const UIDrawBatch& batch, UIRenderCommand& command)
{
    const size_t firstVertex = batch.firstVertex;
    const size_t firstIndex = batch.firstIndex;
    if (batch.vertexCount == 0u || batch.indexCount == 0u ||
        firstVertex + batch.vertexCount > source.vertices.size() ||
        firstIndex + batch.indexCount > source.indices.size())
        return false;

    const auto* indices = source.indices.data() + firstIndex;
    if (std::any_of(indices, indices + batch.indexCount, [&](const uint32_t index)
                    { return index >= batch.vertexCount; }))
        return false;
    if (batch.clipIndex < source.clips.size())
        command.clip = source.clips[batch.clipIndex];
    else if (batch.clipIndex == UIClipIndexNone)
        command.clip = {0.0f, 0.0f, static_cast<float>(source.viewportWidth),
            static_cast<float>(source.viewportHeight)};
    else
        return false;

    command.vertices.resize(batch.vertexCount);
    command.indices.resize(batch.indexCount);
    std::memcpy(command.vertices.data(), source.vertices.data() + firstVertex, batch.vertexCount * sizeof(UIDrawVertex));
    std::memcpy(command.indices.data(), indices, batch.indexCount * sizeof(uint32_t));
    command.textureId = batch.textureId;
    command.textureGeneration = batch.textureGeneration;
    command.sortKey = batch.sortKey;
    command.effect = batch.effect;
    command.renderKey = batch.renderKey;
    command.maskStackIndex = batch.maskStackIndex;
    command.stencilWriteRef = batch.stencilWriteRef;
    command.stencilClear = batch.stencilClear;
    return true;
}

// The content hash of one batch, excluding its stable key and its position in the snapshot. A batch with the same
// key and this same content can keep its command and page allocation even when the surrounding batches change or the
// batch moves to a different offset in the snapshot's vertex/index arrays.
uint64_t ComputeBatchSignature(const UIDrawSnapshot& source, const UIDrawBatch& batch)
{
    uint64_t hash = 1469598103934665603ull;
    const size_t firstVertex = batch.firstVertex;
    const size_t firstIndex = batch.firstIndex;
    if (firstVertex + batch.vertexCount > source.vertices.size() ||
        firstIndex + batch.indexCount > source.indices.size())
    {
        return 0u;
    }

    // The batch names a clip by index; hash the resolved rect, not the index, so a batch can move to an equivalent
    // clip slot and still reuse.
    UIClipRect clip{};
    if (batch.clipIndex < source.clips.size())
        clip = source.clips[batch.clipIndex];
    else if (batch.clipIndex == UIClipIndexNone)
        clip = { 0.0f, 0.0f, static_cast<float>(source.viewportWidth),
            static_cast<float>(source.viewportHeight) };
    else
        return 0u;

    hash = HashGeometry(
        hash,
        std::span(source.vertices).subspan(firstVertex, batch.vertexCount),
        std::span(source.indices).subspan(firstIndex, batch.indexCount));

    hash = MixSignatureFloat(hash, clip.left);
    hash = MixSignatureFloat(hash, clip.top);
    hash = MixSignatureFloat(hash, clip.right);
    hash = MixSignatureFloat(hash, clip.bottom);
    hash = MixSignature(hash, batch.textureId);
    hash = MixSignature(hash, batch.textureGeneration);
    hash = MixSignature(hash, batch.sortKey);
    hash = MixSignature(hash, batch.maskStackIndex);
    HashMaskStack(hash, source, batch.maskStackIndex);
    hash = MixSignature(hash, batch.stencilWriteRef);
    hash = MixSignature(hash, static_cast<uint64_t>(batch.stencilClear));
    hash = MixSignature(hash, static_cast<uint64_t>(batch.effect.type));
    hash = MixSignatureFloat(hash, batch.effect.radius);
    hash = MixSignatureFloat(hash, batch.effect.offsetX);
    hash = MixSignatureFloat(hash, batch.effect.offsetY);
    for (const float component : batch.effect.color)
        hash = MixSignatureFloat(hash, component);
    return hash;
}

// Both jobs only read the snapshot and write distinct slots of their output vector, so the JobSystem can run them
// concurrently. The job system is bounded by its own worker count; this pass never spawns one task per batch.
struct BatchSignatureJob : NLS::Base::IJobParallelFor
{
    const UIDrawSnapshot* source = nullptr;
    std::vector<uint64_t>* signatures = nullptr;

    void Execute(const uint32_t index)
    {
        // A batch without a stable key can never be reused, so hashing it would only cost time.
        signatures->at(index) = source->batches[index].renderKey == 0u
            ? 0u
            : ComputeBatchSignature(*source, source->batches[index]);
    }
};

enum class BatchAction : uint8_t
{
    Build,
    Reuse,
    Discard
};

struct BuildCommandsJob : NLS::Base::IJobParallelFor
{
    const UIDrawSnapshot* source = nullptr;
    UIRenderCommand* commands = nullptr;
    BatchAction* actions = nullptr;

    void Execute(const uint32_t index)
    {
        if (actions[index] == BatchAction::Build && !BuildCommandFromBatch(*source, source->batches[index], commands[index]))
            actions[index] = BatchAction::Discard;
    }
};

template <typename Job>
void RunParallelFor(Job job, const uint32_t count, const char* debugName)
{
    // Each pass joins before the next one. Avoid waking workers for less than two full shards.
    constexpr uint32_t kBatchesPerShard = 256u;
    if (count < 2u * kBatchesPerShard || !NLS::Base::IsJobSystemInitialized())
    {
        for (uint32_t index = 0u; index < count; ++index)
            job.Execute(index);
        return;
    }

    NLS::Base::JobParallelForScheduleOptions options;
    options.batchSize = kBatchesPerShard;
    options.debugName = debugName;
    auto handle = NLS::Base::ScheduleParallelFor(job, count, options);
    if (handle.id == 0u)
    {
        for (uint32_t index = 0u; index < count; ++index)
            job.Execute(index);
        return;
    }
    NLS::Base::Complete(handle);
}

}

bool UIRenderTreeManager::SetSnapshot(const UIDrawSnapshot& snapshot)
{
    if (m_built && !m_dirty && m_frameId == snapshot.frameId)
        return false;

    const uint64_t signature = ComputeDrawStateSignature(snapshot);
    // Recreated elements can change owner keys without changing a pixel. Refresh the
    // keys for the next incremental rebuild only when no invalid batch was dropped.
    const bool sameDrawState = m_built && !m_dirty && m_contentSignature == signature && m_commands.GetCount() == snapshot.batches.size() && m_textRuns.size() == snapshot.textRuns.size();
    if (sameDrawState && SameGeometry(m_source.vertices, snapshot.vertices) && SameGeometry(m_source.indices, snapshot.indices))
    {
        auto& commands = m_commands.MutableCommands();
        for (size_t index = 0; index < commands.size(); ++index)
        {
            const auto& batch = snapshot.batches[index];
            auto& command = commands[index];
            if (command.renderKey == batch.renderKey)
                continue;
            if (command.renderKey == 0u)
                command.contentSignature = ComputeBatchSignature(snapshot, batch);
            command.renderKey = batch.renderKey;
            m_source.batches[index].renderKey = batch.renderKey;
        }
        for (size_t index = 0; index < m_textRuns.size(); ++index)
        {
            const auto key = snapshot.textRuns[index].renderKey;
            m_textRuns[index].renderKey = key;
            m_source.textRuns[index].renderKey = key;
        }
        m_frameId = snapshot.frameId;
        return false;
    }

    m_contentSignature = signature;
    m_source = snapshot;
    m_frameId = snapshot.frameId;
    m_dirty = true;
    return true;
}

bool UIRenderTreeManager::ProcessChanges()
{
    if (!m_dirty)
        return false;
    Rebuild();
    m_dirty = false;
    m_built = true;
    return true;
}

void UIRenderTreeManager::Invalidate()
{
    m_dirty = true;
    m_built = false;
    // Resource identities (textures, fonts, shaders) may have changed; the next pass must not reuse commands that
    // still point at old page contents or side-table indices.
    m_forceFullRebuild = true;
}

bool UIRenderTreeManager::ShouldCompact() const
{
    const uint64_t garbage = m_garbageVertices + m_garbageIndices;
    if (garbage == 0u)
        return false;

    const uint64_t live = m_liveVertices + m_liveIndices;
    constexpr uint64_t kMinimumGarbage = 4096u;
    if (garbage >= kMinimumGarbage && garbage >= live)
        return true;

    // The append-only side tables can accumulate one entry per distinct clip or shader-info over many frames even
    // when the geometry itself is stable; compact them when they dwarf the live command set.
    const size_t commandCount = m_commands.GetCount();
    return commandCount > 0u &&
        (m_shaderInfos.GetCount() > commandCount * 4u || m_clipTexture.GetCount() > commandCount * 4u);
}

void UIRenderTreeManager::Compact()
{
    m_device.Reset();
    m_shaderInfos.Reset();
    m_clipTexture.Reset();
    m_liveVertices = 0u;
    m_liveIndices = 0u;
    m_garbageVertices = 0u;
    m_garbageIndices = 0u;

    for (auto& command : m_commands.MutableCommands())
    {
        if (!StoreCommandGeometry(m_device, command))
            continue;

        const NLS::Maths::Rect clipBounds{ command.clip.left, command.clip.top,
            command.clip.right - command.clip.left, command.clip.bottom - command.clip.top };
        command.shaderInfoIndex = m_shaderInfos.Add(NLS::UI::UITransform2D{}, clipBounds, 1.0f);
        command.clipTextureIndex = m_clipTexture.Add(command.clip);
        m_liveVertices += command.allocation.vertexCount;
        m_liveIndices += command.allocation.indexCount;
    }
}

void UIRenderTreeManager::Rebuild()
{
    m_textRuns = m_source.textRuns;
    const size_t batchCount = m_source.batches.size();

    if (m_forceFullRebuild)
    {
        m_forceFullRebuild = false;
        m_device.Reset();
        m_shaderInfos.Reset();
        m_clipTexture.Reset();
        m_commands.Clear();
        m_liveVertices = 0u;
        m_liveIndices = 0u;
        m_garbageVertices = 0u;
        m_garbageIndices = 0u;
    }

    std::vector<uint64_t> signatures(batchCount, 0u);
    {
        BatchSignatureJob job;
        job.source = &m_source;
        job.signatures = &signatures;
        RunParallelFor(job, static_cast<uint32_t>(batchCount), "UI.BatchSignature");
    }

    auto commands = m_commands.TakeCommands();
    const bool sameOrder = commands.size() == batchCount && std::equal(commands.begin(), commands.end(), m_source.batches.begin(), [](const auto& command, const auto& batch)
                                                                       { return command.renderKey == batch.renderKey; });
    std::unordered_map<uint64_t, size_t> previousByKey;
    if (!sameOrder)
    {
        previousByKey.reserve(commands.size());
        for (size_t index = 0; index < commands.size(); ++index)
        {
            if (commands[index].renderKey != 0u)
                previousByKey.emplace(commands[index].renderKey, index);
        }
    }

    std::vector<std::uint8_t> claimed(commands.size(), 0u);
    std::vector<BatchAction> actions(batchCount, BatchAction::Build);
    std::vector<size_t> previousIndices(sameOrder ? 0u : batchCount);
    m_lastReusedCommands = 0u;
    for (size_t index = 0u; index < batchCount; ++index)
    {
        const uint64_t key = m_source.batches[index].renderKey;
        if (key == 0u || signatures[index] == 0u)
            continue;
        size_t previousIndex = index;
        if (!sameOrder)
        {
            const auto found = previousByKey.find(key);
            if (found == previousByKey.end())
                continue;
            previousIndex = found->second;
            previousIndices[index] = previousIndex;
        }
        if (claimed[previousIndex] || commands[previousIndex].contentSignature != signatures[index])
            continue;
        claimed[previousIndex] = 1u;
        actions[index] = BatchAction::Reuse;
        ++m_lastReusedCommands;
    }

    // Account for discarded page ranges before overwriting the command that owns them.
    for (size_t index = 0u; index < commands.size(); ++index)
    {
        if (claimed[index])
            continue;
        m_garbageVertices += commands[index].allocation.vertexCount;
        m_garbageIndices += commands[index].allocation.indexCount;
    }

    if (!sameOrder)
    {
        // Preserve all sources before writing destinations, including cyclic permutations.
        std::vector<UIRenderCommand> retained;
        retained.reserve(m_lastReusedCommands);
        for (size_t index = 0u; index < batchCount; ++index)
            if (actions[index] == BatchAction::Reuse && previousIndices[index] != index)
                retained.push_back(std::move(commands[previousIndices[index]]));
        commands.resize(batchCount);
        size_t next = 0u;
        for (size_t index = 0u; index < batchCount; ++index)
            if (actions[index] == BatchAction::Reuse && previousIndices[index] != index)
                commands[index] = std::move(retained[next++]);
    }

    if (m_lastReusedCommands < batchCount)
    {
        BuildCommandsJob job;
        job.source = &m_source;
        job.commands = commands.data();
        job.actions = actions.data();
        RunParallelFor(job, static_cast<uint32_t>(batchCount), "UI.BuildCommands");
    }

    m_lastRebuiltCommands = 0u;
    size_t output = 0u;
    for (size_t index = 0u; index < batchCount; ++index)
    {
        if (actions[index] == BatchAction::Discard)
            continue;
        auto& command = commands[index];
        if (actions[index] == BatchAction::Build)
        {
            command.contentSignature = signatures[index];
            const NLS::Maths::Rect clipBounds{command.clip.left, command.clip.top, command.clip.right - command.clip.left, command.clip.bottom - command.clip.top};
            command.shaderInfoIndex = m_shaderInfos.Add(NLS::UI::UITransform2D{}, clipBounds, 1.0f);
            command.clipTextureIndex = m_clipTexture.Add(command.clip);
            StoreCommandGeometry(m_device, command);
            ++m_lastRebuiltCommands;
        }
        if (output != index)
            commands[output] = std::move(command);
        ++output;
    }
    commands.resize(output);
    m_commands.SetCommands(std::move(commands));

    m_liveVertices = 0u;
    m_liveIndices = 0u;
    for (const auto& command : m_commands.GetCommands())
    {
        m_liveVertices += command.allocation.vertexCount;
        m_liveIndices += command.allocation.indexCount;
    }

    if (ShouldCompact())
        Compact();

    ++m_version;
}

void UIRenderTreeManager::Render(const std::function<void(const UIRenderCommand&)>& visitor) const
{
    m_commands.Replay(visitor);
}
}
