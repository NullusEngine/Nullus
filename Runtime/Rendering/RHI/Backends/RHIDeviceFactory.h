#pragma once

#include <memory>

#include "RenderDef.h"

namespace NLS::Render
{
	class RHIDevice;
	class UploadContext;
}

namespace NLS::Render
{
	struct DriverSettings;
}

namespace NLS::Render
{
	// Unified factory: creates RHIDevice directly from settings
	NLS_RENDER_API std::shared_ptr<NLS::Render::RHIDevice> CreateRhiDevice(const NLS::Render::DriverSettings& settings);
	NLS_RENDER_API std::shared_ptr<NLS::Render::UploadContext> CreateUploadContextForRhiDevice(
		const std::shared_ptr<NLS::Render::RHIDevice>& device);
}
