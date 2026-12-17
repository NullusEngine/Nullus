#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace NLS::Render
{
    class Driver;
}

namespace NLS::Render
{
    class Camera;
}

namespace NLS::Engine
{
    class Scene;
}

namespace NLS::Render
{
    class RHITextureView;
}

namespace NLS::Editor
{
    // A self-contained Metal fallback for editor viewports while the generic scene RHI is incomplete.
    class MetalViewportRenderer final
    {
    public:
        ~MetalViewportRenderer();

        MetalViewportRenderer(const MetalViewportRenderer&) = delete;
        MetalViewportRenderer& operator=(const MetalViewportRenderer&) = delete;

        bool Render(
            uint16_t width,
            uint16_t height,
            const NLS::Render::Camera* camera,
            const NLS::Engine::Scene* scene);
        const std::shared_ptr<NLS::Render::RHITextureView>& GetOutputTextureView() const;

    private:
        struct Impl;

        explicit MetalViewportRenderer(std::unique_ptr<Impl> impl);

        std::unique_ptr<Impl> m_impl;

        friend std::unique_ptr<MetalViewportRenderer> CreateMetalViewportRenderer(
            NLS::Render::Driver& driver,
            std::string debugName);
    };

    std::unique_ptr<MetalViewportRenderer> CreateMetalViewportRenderer(
        NLS::Render::Driver& driver,
        std::string debugName);
}
