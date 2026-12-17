#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace NLS::Render
{
class RHIDevice;
class RHITexture;
class RHITextureView;
class RHICommandBuffer;
}

namespace NLS::Editor
{
/// @brief A texture copy and readback submitted in graphics-queue order.
class TexturePreviewReadback
{
public:
    /// @brief Retires outstanding GPU resources when the request is abandoned.
    ~TexturePreviewReadback();

    /**
     * @brief Checks the submission and readback without blocking the caller.
     * @param diagnostic Receives a failure message on an unsuccessful completion.
     * @return True when the readback has finished or failed.
     */
    bool Poll(std::string& diagnostic);

    /// @brief Requeues only the copy when all asynchronous readback slots were occupied.
    /// @return True while the output is still eligible for another attempt.
    bool RetryReadback();

    /// @brief Transfers a completed image to the encoding worker.
    /// @return Tightly packed RGBA8 pixels in bottom-first order.
    std::vector<uint8_t> TakePixels();

private:
    friend class TexturePreviewBlitter;
    struct State;
    explicit TexturePreviewReadback(std::shared_ptr<State> state);
    std::shared_ptr<State> m_state;
    bool m_completed = false;
};

/// @brief Clip-space position and edge opacity for one audio envelope line endpoint.
struct WaveformVertex
{
    float x;
    float y;
    float opacity;
};

/// @brief Recorded resize pass and its sampled output. The commands retain the input and bindings.
struct TexturePreviewResolve
{
    std::shared_ptr<Render::RHICommandBuffer> commands;
    std::shared_ptr<Render::RHITexture> texture;
    std::shared_ptr<Render::RHITextureView> view;
};

/// @brief Shares the device pipeline and samplers across asynchronous previews.
class TexturePreviewBlitter
{
public:
    /// @brief Creates a preview renderer for the current graphics device.
    /// @param device Device owning the resources and graphics queue.
    explicit TexturePreviewBlitter(std::shared_ptr<Render::RHIDevice> device);

    /// @brief Returns the supported device registered with the editor.
    /// @return A ready D3D12 device, or an empty pointer for other backends and headless use.
    static std::shared_ptr<Render::RHIDevice> ActiveDevice();

    /**
     * @brief Prepares the resize shaders and pipeline before recording a preview.
     * @param shaderCache Project shader artifact directory.
     * @param diagnostic Error returned by pipeline creation.
     * @return True when the pipeline is ready to record commands.
     */
    bool Prepare(const std::filesystem::path& shaderCache, std::string& diagnostic);

    /// @brief Checks whether an existing pipeline belongs to a device.
    /// @param device Current render device.
    /// @return True when the devices match.
    bool UsesDevice(const std::shared_ptr<Render::RHIDevice>& device) const;

    /**
     * @brief Records an image upload or a waveform draw and the final LDR resize on the worker.
     * @param pixels Top-first, tightly packed RGBA8 source pixels, empty for waveforms.
     * @param width Source width.
     * @param height Source height.
     * @param targetWidth Output width.
     * @param targetHeight Output height.
     * @param shaderCache Directory for compiled preview shaders.
     * @param diagnostic Receives the reason for a rejected request.
     * @param lines Pairs of waveform vertices for the offscreen pass, empty for image uploads.
     * @return An in-flight readback, or an empty pointer when recording failed.
     */
    std::unique_ptr<TexturePreviewReadback> Submit(
        std::vector<uint8_t> pixels,
        uint32_t width,
        uint32_t height,
        uint32_t targetWidth,
        uint32_t targetHeight,
        const std::filesystem::path& shaderCache,
        std::string& diagnostic,
        std::span<const WaveformVertex> lines = {});

    /**
     * @brief Records the final HDR to UNorm pass for submission after scene drawing.
     * @param source Scene color attachment in shader-read state at the end of the scene pass.
     * @param targetWidth Width of the static preview in pixels.
     * @param targetHeight Height of the static preview in pixels.
     * @param shaderCache Project shader artifact directory.
     * @param diagnostic Reason for a recording failure.
     * @return Resolve commands and texture, or an empty result on failure.
     */
    TexturePreviewResolve RecordSceneResolve(
        const std::shared_ptr<Render::RHITexture>& source,
        uint32_t targetWidth,
        uint32_t targetHeight,
        const std::filesystem::path& shaderCache,
        std::string& diagnostic);

private:
    /**
     * @brief Records an upload, waveform or scene resolve without submitting it.
     * @param pixels Top-first RGBA8 input for a CPU-decoded image.
     * @param width Source pixel width.
     * @param height Source pixel height.
     * @param targetWidth Output pixel width.
     * @param targetHeight Output pixel height.
     * @param shaderCache Project shader artifact directory.
     * @param diagnostic Reason for a recording failure.
     * @param lines Waveform line vertices, empty for other inputs.
     * @param scene Existing scene attachment, empty for other inputs.
     * @return State retaining all recorded resources, or null on failure.
     */
    std::shared_ptr<TexturePreviewReadback::State> Record(
        std::vector<uint8_t> pixels,
        uint32_t width,
        uint32_t height,
        uint32_t targetWidth,
        uint32_t targetHeight,
        const std::filesystem::path& shaderCache,
        std::string& diagnostic,
        std::span<const WaveformVertex> lines,
        const std::shared_ptr<Render::RHITexture>& scene);

    struct Pipeline;
    std::shared_ptr<Pipeline> m_pipeline;
};
} // namespace NLS::Editor
