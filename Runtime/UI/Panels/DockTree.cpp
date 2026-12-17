#include "UI/UIDef.h"

namespace NLS::UI
{
// The two-child dock tree was replaced by SplitView. This anchor keeps the empty translation unit
// from producing a no-public-symbols linker warning while stale build files still list it.
void DockTreeRemovedAnchor() {}
} // namespace NLS::UI
