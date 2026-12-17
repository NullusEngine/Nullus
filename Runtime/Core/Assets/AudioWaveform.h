#pragma once

#include "Assets/SerializedFile.h"

#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace NLS::Core
{
struct ArtifactPayload;

/// @brief The maximum and minimum of one channel in a waveform interval.
struct AudioPeak
{
    float maximum;
    float minimum;
};

/// @brief Fixed-width audio envelope, interleaved by interval and then by channel.
struct AudioWaveform
{
    static constexpr uint32_t IntervalCount = 2048u;
    uint32_t channels = 0u;
    std::vector<AudioPeak> peaks;
};

/**
 * @brief Computes a display envelope from interleaved PCM data during import.
 * @param samples Normalized interleaved samples.
 * @param channels Number of channels in one frame.
 * @param cancel Optional signal to stop the scan.
 * @return The envelope, or no value for invalid data or cancellation.
 */
NLS_CORE_API std::optional<AudioWaveform> BuildAudioWaveform(
    std::span<const float> samples, uint32_t channels, const std::atomic_bool* cancel = nullptr);

/**
 * @brief Indexes an encoded audio stream and its independently readable waveform.
 * @param artifact Primary audio payload before serialization.
 * @param sourceId Source identity of the clip.
 * @param waveform Interleaved display peaks from the same input.
 * @return True if both objects were recorded.
 */
NLS_CORE_API bool AppendAudioWaveform(ArtifactPayload& artifact, AssetId sourceId, const AudioWaveform& waveform);

/**
 * @brief Locates the playable bytes in a validated audio container, including legacy files.
 * @param file Audio container with verified metadata and payload.
 * @return The encoded audio range, or an empty span for a malformed index.
 */
NLS_CORE_API std::span<const uint8_t> EncodedAudioBytes(const SerializedFile& file);

/**
 * @brief Checks and reads just the indexed waveform from an already opened clip.
 * @param stream Stream used to read the prefix.
 * @param prefix Validated audio file prefix.
 * @param cancel Optional signal to abandon the read.
 * @return Verified waveform, or no value if unavailable, corrupt or cancelled.
 */
NLS_CORE_API std::optional<AudioWaveform> ReadAudioWaveform(
    SerializedFileFileStream& stream, const SerializedFilePayloadPrefix& prefix, const std::atomic_bool* cancel = nullptr);
} // namespace NLS::Core
