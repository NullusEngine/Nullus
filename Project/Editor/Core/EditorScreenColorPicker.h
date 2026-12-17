#pragma once

#include <Math/Color.h>

#include <optional>

namespace NLS::Editor
{
// Screen-space eyedropper used by the Inspector color picker.
//
// The sampler reads the composited desktop pixel under the OS cursor. Platforms without a
// screen sampler report unsupported and the Inspector hides the pick button. The
// button-state helpers let the picker complete a pick from a click that the
// editor window itself does not receive (for example over the Scene view or another window).
[[nodiscard]] bool IsScreenColorPickingSupported();
[[nodiscard]] std::optional<NLS::Maths::Color> SampleScreenColorUnderCursor();
// True when the primary button was clicked since the previous call. A quick click that starts
// and ends between two frames is still reported, so the eyedropper never misses a pick.
[[nodiscard]] bool WasPrimaryMouseButtonClicked();
[[nodiscard]] bool IsEscapeKeyDown();
} // namespace NLS::Editor
