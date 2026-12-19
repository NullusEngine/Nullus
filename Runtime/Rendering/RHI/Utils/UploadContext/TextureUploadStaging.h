#pragma once

#include "Rendering/RHI/Utils/UploadContext/UploadContext.h"

namespace NLS::Render
{
class StagedTextureBatch;

/**
 * @brief Creates a per-device staging cache shared by frame slots.
 * @param backend Backend supporting concurrent buffer creation.
 * @return Staging context or null for unsupported devices.
 */
std::shared_ptr<UploadContext> CreateTextureStagingContext(std::shared_ptr<UploadBackend> backend);

/**
 * @brief Copies texture data into staging without accessing frame state or recording commands.
 * @param context Backend context with thread-safe staging allocation.
 * @param requests Mips whose source bytes can be released on return.
 * @param error Failure diagnostic.
 * @return An owned batch, or null when validation or staging failed.
 */
std::shared_ptr<StagedTextureBatch> StageTextureBatch(
    const std::shared_ptr<UploadContext>& context,
    std::vector<UploadTextureRequest> requests,
    std::string& error);

/**
 * @brief Records a staged batch once and transfers its buffers to the submitting frame.
 * @param context Upload context for the recording frame on the same device.
 * @param commands Graphics commands for that frame.
 * @param fence Completion fence for the submission.
 * @param batch Staged mips consumed by this call.
 * @return Whether the batch was recorded.
 */
bool RecordStagedTextureBatch(
    UploadContext& context,
    RHICommandBuffer& commands,
    const std::shared_ptr<RHIFence>& fence,
    StagedTextureBatch& batch);
} // namespace NLS::Render
