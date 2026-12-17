#include "Assets/AudioWaveform.h"

#include "Assets/ArtifactWriter.h"
#include "Assets/LocalIdentifier.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace NLS::Core
{
namespace
{
constexpr int64_t kWaveformId = -1;
constexpr uint32_t kWaveformVersion = 1;
constexpr char kWaveformCodec[] = "audio-waveform";
constexpr uint32_t kMaxChannels = 2;
constexpr size_t kPeakBytes = 2u * sizeof(uint32_t);

void WriteWord(auto& bytes, uint32_t value)
{
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<uint8_t>(value >> shift));
}

uint32_t ReadWord(const uint8_t* bytes)
{
    return uint32_t(bytes[0]) | uint32_t(bytes[1]) << 8 | uint32_t(bytes[2]) << 16 | uint32_t(bytes[3]) << 24;
}

bool ValidPeak(const AudioPeak& peak)
{
    return std::isfinite(peak.minimum) && std::isfinite(peak.maximum) && peak.minimum <= peak.maximum;
}

const SerializedObjectInfo* FindEncodedStream(const SerializedFileMetadata& metadata, uint64_t size)
{
    if (metadata.artifactType != ArtifactType::Audio || metadata.objects.size() != 2u || metadata.types.size() != 2u)
        return nullptr;
    const auto primaryId = MakeLocalIdentifierInFile(metadata.sourceAssetId.GetGuid(), metadata.subAssetKey);
    const auto* stream = metadata.FindObject(primaryId);
    const auto* peaks = metadata.FindObject(kWaveformId);
    if (!stream || !peaks || stream->typeIndex != 0 || stream->byteStart != 0 || !stream->byteSize || stream->byteSize >= size || peaks->typeIndex != 1 || peaks->byteStart != stream->byteSize || peaks->byteSize != size - stream->byteSize)
        return nullptr;
    const auto& type = metadata.types[1];
    if (type.artifactType != ArtifactType::Audio || type.codecId != kWaveformCodec || type.schemaVersion != kWaveformVersion)
        return nullptr;
    return stream;
}
} // namespace

std::optional<AudioWaveform> BuildAudioWaveform(
    std::span<const float> samples, uint32_t channels, const std::atomic_bool* cancel)
{
    if (samples.empty() || !channels || channels > kMaxChannels || samples.size() % channels || samples.size() / channels > UINT32_MAX)
        return std::nullopt;

    constexpr uint32_t count = AudioWaveform::IntervalCount;
    const auto frames = static_cast<uint32_t>(samples.size() / channels);
    const auto step = (std::max)(1u, frames / count);
    AudioWaveform result;
    result.channels = channels;
    result.peaks.resize(count * channels, {0.005f, -0.005f});
    for (uint32_t interval = 0; interval < count; ++interval)
    {
        if (cancel && cancel->load(std::memory_order_relaxed))
            return std::nullopt;
        const auto position = static_cast<float>(interval) / count * static_cast<float>(frames - 1u);
        const auto start = static_cast<uint32_t>(position);
        if (start >= frames - step)
            break;
        for (uint32_t channel = 0; channel < channels; ++channel)
        {
            const auto* first = samples.data() + size_t(start) * channels + channel;
            AudioPeak peak{*first, *first};
            if (frames <= count)
            {
                const auto fraction = position - static_cast<float>(start);
                peak.minimum = peak.maximum = *first + (first[channels] - *first) * fraction;
            }
            else
            {
                for (uint32_t offset = 1; offset < step; ++offset)
                {
                    const auto sample = first[size_t(offset) * channels];
                    peak.minimum = (std::min)(peak.minimum, sample);
                    peak.maximum = (std::max)(peak.maximum, sample);
                }
            }
            if (!ValidPeak(peak))
                return std::nullopt;
            if (peak.maximum - peak.minimum < 0.01f)
            {
                peak.maximum += 0.005f;
                peak.minimum -= 0.005f;
            }
            result.peaks[interval * channels + channel] = peak;
        }
    }
    return result;
}

bool AppendAudioWaveform(ArtifactPayload& artifact, AssetId sourceId, const AudioWaveform& waveform)
{
    const auto id = MakeLocalIdentifierInFile(sourceId.GetGuid(), artifact.subAssetKey);
    if (!id || artifact.artifactType != ArtifactType::Audio || artifact.payload.empty() || !artifact.objects.empty() || !artifact.objectTypes.empty() || !waveform.channels || waveform.channels > kMaxChannels || waveform.peaks.size() != AudioWaveform::IntervalCount * waveform.channels || !std::all_of(waveform.peaks.begin(), waveform.peaks.end(), ValidPeak))
        return false;

    auto& bytes = artifact.payload;
    const auto encodedSize = bytes.size();
    bytes.reserve(encodedSize + sizeof(uint32_t) + waveform.peaks.size() * kPeakBytes);
    WriteWord(bytes, waveform.channels);
    for (const auto& peak : waveform.peaks)
    {
        WriteWord(bytes, std::bit_cast<uint32_t>(peak.maximum));
        WriteWord(bytes, std::bit_cast<uint32_t>(peak.minimum));
    }
    artifact.objectTypes.push_back({ArtifactType::Audio, kWaveformCodec, kWaveformVersion, kWaveformCodec, {}});
    artifact.objects.push_back({id, 0u, 0u, encodedSize});
    artifact.objects.push_back({kWaveformId, 1u, encodedSize, bytes.size() - encodedSize});
    return true;
}

std::span<const uint8_t> EncodedAudioBytes(const SerializedFile& file)
{
    if (file.metadata.artifactType != ArtifactType::Audio)
        return {};
    if (file.metadata.objects.size() <= 1u)
        return file.payload;
    const auto* stream = FindEncodedStream(file.metadata, file.payload.size());
    if (!stream)
        return {};
    return {file.payload.data(), static_cast<size_t>(stream->byteSize)};
}

std::optional<AudioWaveform> ReadAudioWaveform(
    SerializedFileFileStream& stream, const SerializedFilePayloadPrefix& prefix, const std::atomic_bool* cancel)
{
    if (!FindEncodedStream(prefix.metadata, prefix.payloadSize))
        return std::nullopt;
    constexpr size_t limit = sizeof(uint32_t) + AudioWaveform::IntervalCount * kMaxChannels * kPeakBytes;
    const auto bytes = stream.ReadObject(prefix, kWaveformId, limit, cancel);
    if (!bytes || bytes->size() < sizeof(uint32_t))
        return std::nullopt;
    AudioWaveform result;
    result.channels = ReadWord(bytes->data());
    if (!result.channels || result.channels > kMaxChannels || bytes->size() != sizeof(uint32_t) + AudioWaveform::IntervalCount * result.channels * kPeakBytes)
        return std::nullopt;

    const auto* p = bytes->data() + sizeof(uint32_t);
    result.peaks.resize(AudioWaveform::IntervalCount * result.channels);
    for (auto& peak : result.peaks)
    {
        peak = {std::bit_cast<float>(ReadWord(p)), std::bit_cast<float>(ReadWord(p + sizeof(uint32_t)))};
        if (!ValidPeak(peak))
            return std::nullopt;
        p += kPeakBytes;
    }
    return result;
}
} // namespace NLS::Core
