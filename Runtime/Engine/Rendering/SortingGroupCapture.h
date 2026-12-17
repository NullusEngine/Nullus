#pragma once
#include "EngineDef.h"
#include <Rendering/Sprites/SpriteSorting.h>
#include <Assets/SpriteSortingLayers.h>
#include <unordered_map>

namespace NLS::Engine { class GameObject; }
namespace NLS::Engine
{
// Lives for one owner-thread extraction; only immutable value paths escape.
class NLS_ENGINE_API SortingGroupCaptureContext
{
public:
    explicit SortingGroupCaptureContext(std::shared_ptr<const Core::SpriteSortingLayers> layers={});
    Render::SpriteSortingScopesPtr Capture(GameObject& owner);
private:
    std::shared_ptr<const Core::SpriteSortingLayers> m_layers;
    std::unordered_map<uint64_t,Render::SpriteSortingScopesPtr> m_captured;
};
}
