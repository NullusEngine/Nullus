#include "Icons/IconPainter.h"
#include "UI/EditorUiScale.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "Core/ServiceLocator.h"
#include "UI/Controls/Image.h"
#include <Windowing/Window.h>

namespace NLS::Editor
{
namespace
{
    // Unpacks the theme's packed colour into the core's float channels.
    //
    // The theme packs as 0xAABBGGRR and the core stores r,g,b,a as four floats. This
    // conversion is kept out of the core: teaching a shared header the host's byte order
    // would make every future host speak it.
    NLS::Maths::Color UnpackThemeColor(const std::uint32_t p_packed)
    {
        return NLS::Maths::Color {
            static_cast<float>(p_packed & 0xffu) / 255.0f,
            static_cast<float>((p_packed >> 8u) & 0xffu) / 255.0f,
            static_cast<float>((p_packed >> 16u) & 0xffu) / 255.0f,
            static_cast<float>((p_packed >> 24u) & 0xffu) / 255.0f };
    }
}

IconMetrics CurrentIconMetrics()
{
    IconMetrics metrics;
    if (NLS::Core::ServiceLocator::Contains<NLS::Windowing::Window>())
    {
        const auto& window = NLS_SERVICE(NLS::Windowing::Window);
        metrics.framebufferScale = EditorUiScale::FromWindow(window).pixelsPerPoint;
    }
    return metrics;
}

std::uint32_t ComputeIconTargetPixels(const float p_logicalPixels, const IconMetrics& p_metrics)
{
    const float uiScale = p_metrics.uiScale > 0.0f ? p_metrics.uiScale : 1.0f;
    const float framebufferScale = p_metrics.framebufferScale > 0.0f ? p_metrics.framebufferScale : 1.0f;
    const long computed = std::lround(p_logicalPixels * uiScale * framebufferScale);
    return static_cast<std::uint32_t>((std::max)(computed, 1L));
}

IconPainter::IconPainter(IconService& p_service)
    : m_service(p_service)
{
}

NLS::UI::IconButtonSpec IconPainter::ResolveForCore(
    const IconId p_icon,
    const IconToken p_token,
    const IconState p_state,
    const bool p_danger)
{
    m_metrics = CurrentIconMetrics();

    NLS::UI::IconButtonSpec spec;

    const std::uint32_t targetPixels = ComputeIconTargetPixels(
        static_cast<float>(IconTokenToLogicalPixels(p_token)), m_metrics);
    const IconLoadResult resolved = m_service.Resolve(p_icon, targetPixels);

    // A missing icon leaves the texture id at zero, which is what BuildIconButton refuses.
    // Reporting it here rather than drawing a blank cell keeps the decision in one place.
    if (!resolved.icon.texture.IsValid())
        return spec;

    const IconState state = p_danger ? IconState::Danger : p_state;
    const std::uint32_t packedTint = IconStateColor(state, resolved.icon.tintable);

    spec.textureId = resolved.icon.texture.value;
    spec.textureGeneration = resolved.icon.texture.generation;
    spec.textureWidth = static_cast<std::uint32_t>(resolved.icon.pixelSize);
    spec.textureHeight = static_cast<std::uint32_t>(resolved.icon.pixelSize);
    spec.uvMin = { resolved.icon.uvMin.x, resolved.icon.uvMin.y };
    spec.uvMax = { resolved.icon.uvMax.x, resolved.icon.uvMax.y };
    spec.tint = UnpackThemeColor(packedTint);
    return spec;
}

std::unique_ptr<::NLS::UI::UIElement> IconPainter::MakeIconElement(
    const std::string& identity,
    const IconId p_icon,
    const ::NLS::Maths::Vector2& size,
    const IconState p_state)
{
    m_metrics = CurrentIconMetrics();

    if (size.x <= 0.0f || size.y <= 0.0f)
        return nullptr;

    // The raster tier follows the larger logical dimension: an icon is square, and a caller
    // asking for a non-square cell still wants the sharper of the two tiers.
    const float logicalSize = (std::max)(size.x, size.y);
    const float framebufferScale = m_metrics.framebufferScale > 0.0f ? m_metrics.framebufferScale : 1.0f;
    const auto targetPixels = static_cast<std::uint32_t>((std::max)(
        1L, std::lround(logicalSize * m_metrics.uiScale * framebufferScale)));

    const IconLoadResult resolved = m_service.Resolve(p_icon, targetPixels);
    if (!resolved.icon.texture.IsValid())
        return nullptr;

    auto image = std::make_unique<::NLS::UI::Image>(identity);

    ::NLS::UI::UILayoutParams layout;
    layout.mode = ::NLS::UI::UILayoutMode::Absolute;
    layout.size = size;
    layout.offsetMin = { 0.0f, 0.0f };
    layout.anchorMin = { 0.0f, 0.0f };
    layout.anchorMax = { 0.0f, 0.0f };
    image->SetLayout(layout);

    ::NLS::UI::ImageOptions options;
    options.textureId = resolved.icon.texture.value;
    options.textureGeneration = resolved.icon.texture.generation;
    options.textureWidth = static_cast<uint32_t>(resolved.icon.pixelSize);
    options.textureHeight = options.textureWidth;
    options.tint = UnpackThemeColor(IconStateColor(p_state, resolved.icon.tintable));
    (void)image->Synchronize(options);
    image->SetTextureUv({ resolved.icon.uvMin.x, resolved.icon.uvMin.y },
        { resolved.icon.uvMax.x, resolved.icon.uvMax.y });
    image->SetBackgroundColor({0.0f, 0.0f, 0.0f, 0.0f});
    return image;
}
}
