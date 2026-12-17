#include "UI/Rendering/UIRenderTreeCompositor.h"

#include <algorithm>
#include <array>

namespace NLS::UI
{
void UIRenderTreeCompositor::Clear()
{
    m_layers.clear();
}

void UIRenderTreeCompositor::AddLayer(const UIRenderCommandList& commands, const float opacity, const uint64_t sortKey,
    const UIRenderEffect effect)
{
    m_layers.push_back({ &commands, std::clamp(opacity, 0.0f, 1.0f), sortKey, effect });
}

void UIRenderTreeCompositor::Compose(UIRenderCommandList& output) const
{
    output.Clear();
    if (m_layers.empty())
        return;

    std::vector<const UICompositorLayer*> ordered;
    ordered.reserve(m_layers.size());
    for (const auto& layer : m_layers)
    {
        if (layer.commands != nullptr)
            ordered.push_back(&layer);
    }
    std::stable_sort(ordered.begin(), ordered.end(),
        [](const UICompositorLayer* left, const UICompositorLayer* right)
        {
            return left->sortKey < right->sortKey;
        });

    for (const auto* layer : ordered)
    {
        for (const auto& source : layer->commands->GetCommands())
        {
            UIRenderCommand command = source;
            for (auto& vertex : command.vertices)
                vertex.color[3] *= layer->opacity;
            if (layer->effect.type != UIRenderEffectType::None)
                command.effect = layer->effect;

            if (command.effect.type == UIRenderEffectType::DropShadow)
            {
                const float radius = (std::max)(0.0f, command.effect.radius);
                std::array<std::array<float, 2>, 5> samples{{
                    { 0.0f, 0.0f }, { -radius, 0.0f }, { radius, 0.0f },
                    { 0.0f, -radius }, { 0.0f, radius } }};
                const uint32_t sampleCount = radius > 0.0f ? 5u : 1u;
                for (uint32_t sample = 0u; sample < sampleCount; ++sample)
                {
                    UIRenderCommand shadow = command;
                    shadow.effect = {};
                    for (auto& vertex : shadow.vertices)
                    {
                        vertex.position[0] += command.effect.offsetX + samples[sample][0];
                        vertex.position[1] += command.effect.offsetY + samples[sample][1];
                        vertex.color[0] = command.effect.color[0];
                        vertex.color[1] = command.effect.color[1];
                        vertex.color[2] = command.effect.color[2];
                        vertex.color[3] = command.effect.color[3] * layer->opacity /
                            static_cast<float>(sampleCount);
                    }
                    output.Add(std::move(shadow));
                }
            }
            if (command.effect.type == UIRenderEffectType::Blur)
            {
                const float radius = (std::max)(0.0f, command.effect.radius);
                std::array<std::array<float, 2>, 9> samples{{
                    { -radius, -radius }, { 0.0f, -radius }, { radius, -radius },
                    { -radius, 0.0f }, { 0.0f, 0.0f }, { radius, 0.0f },
                    { -radius, radius }, { 0.0f, radius }, { radius, radius } }};
                const uint32_t sampleCount = radius > 0.0f ? 9u : 1u;
                for (uint32_t sample = 0u; sample < sampleCount; ++sample)
                {
                    UIRenderCommand blurred = command;
                    blurred.effect = {};
                    for (auto& vertex : blurred.vertices)
                    {
                        vertex.position[0] += samples[sample][0];
                        vertex.position[1] += samples[sample][1];
                        vertex.color[3] *= layer->opacity / static_cast<float>(sampleCount);
                    }
                    output.Add(std::move(blurred));
                }
                continue;
            }

            output.Add(std::move(command));
        }
    }
}
}
