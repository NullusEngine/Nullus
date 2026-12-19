#pragma once
#include "IModelParser.h"

namespace NLS::Render
{
/// @brief Autodesk FBX reader. An unavailable SDK is reported explicitly.
class NLS_MODEL_IMPORT_API FbxSdkParser final : public IModelParser
{
public:
    ModelReadResult Read(const ModelReadRequest& request) override;
};
} // namespace NLS::Render
