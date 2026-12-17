#pragma once

#include <cstdint>
#include <limits>
#include <optional>

namespace NLS::Editor
{
enum class SceneViewControlOwner : uint8_t
{
    None,
    Orientation,
    Gizmo,
    Selection,
    Camera
};

struct SceneViewControlCandidate
{
    uint64_t id = 0u;
    float distance = std::numeric_limits<float>::infinity();
    uint8_t priority = 0u;
};

class SceneViewControlRegistry final
{
public:
    void Begin(uint64_t sequence);
    bool Register(uint64_t id, float distance, uint8_t priority = 0u);
    [[nodiscard]] std::optional<uint64_t> CommitHover();
    [[nodiscard]] std::optional<uint64_t> Hovered() const { return m_hovered; }
    bool TryActivate(uint64_t id, SceneViewControlOwner owner);
    [[nodiscard]] bool Owns(uint64_t id) const;
    [[nodiscard]] bool HasActive() const { return m_active.has_value(); }
    [[nodiscard]] std::optional<uint64_t> Active() const { return m_active; }
    [[nodiscard]] SceneViewControlOwner ActiveOwner() const { return m_activeOwner; }
    void Cancel();
    void Release();
    [[nodiscard]] uint64_t Sequence() const { return m_sequence; }

private:
    static bool IsBetter(const SceneViewControlCandidate& candidate, const SceneViewControlCandidate& current);
    uint64_t m_sequence = 0u;
    uint32_t m_order = 0u;
    std::optional<SceneViewControlCandidate> m_best;
    std::optional<uint64_t> m_hovered;
    std::optional<uint64_t> m_active;
    SceneViewControlOwner m_activeOwner = SceneViewControlOwner::None;
};
}
