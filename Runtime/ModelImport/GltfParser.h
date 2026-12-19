#pragma once
#include "IModelParser.h"

namespace NLS::Render
{
/// @brief Decoder for glTF JSON and GLB containers.
class GltfParser final : public IModelParser
{
public:
    ModelReadResult Read(const ModelReadRequest& request) override;
};
} // namespace NLS::Render
