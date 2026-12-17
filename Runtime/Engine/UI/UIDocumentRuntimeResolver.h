#pragma once
#include "EngineDef.h"
#include "UI/Documents/UIDocumentResourceResolver.h"

#include <memory>

namespace NLS::Engine
{
// The runtime implementation of the document resource resolver.
//
// Why this declaration lives here rather than in the UI core header: the
// implementation resolves through RuntimeAssetDatabase, TextureManager and
// DriverUIAccess, all of which sit above the UI core's target. Declaring the
// factory in the core header with NLS_UI_API made the definition compile as a
// dllimport inside NLS_Engine -- so neither library exported it and any caller
// failed to link. The factory belongs to the engine, so its export macro does too.
[[nodiscard]] NLS_ENGINE_API std::shared_ptr<NLS::UI::IUIDocumentResourceResolver>
CreateRuntimeUIDocumentResourceResolver();
}
