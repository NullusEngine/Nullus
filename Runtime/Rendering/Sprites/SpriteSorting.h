#pragma once

#include "SpriteBatcher.h"
#include <Rendering/RenderDef.h>
#include <array>

namespace NLS::Render { class Camera; }
namespace NLS::Render
{
struct SpriteSortingScope
{
    int32_t layer=0,order=0;
    uint64_t stableId=0;
    std::array<float,3> worldPosition{};
    bool operator==(const SpriteSortingScope&) const = default;
};
using SpriteSortingScopes=std::vector<SpriteSortingScope>;
using SpriteSortingScopesPtr=std::shared_ptr<const SpriteSortingScopes>;
inline bool SpriteSortingScopesEqual(const SpriteSortingScopesPtr& a,const SpriteSortingScopesPtr& b)
{return a==b||(a&&b&&*a==*b);}
NLS_RENDER_API SpriteSortKey BuildSpriteSortKey(const SpriteSortNode& leaf,
    const SpriteSortingScopesPtr& scopes,const Camera& camera);
}
