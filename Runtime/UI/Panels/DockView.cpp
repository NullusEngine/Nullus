#include "UI/Panels/DockView.h"

namespace NLS::UI
{
void DockView::SetRect(const NLS::Maths::Rect& rect)
{
    m_rect = rect;
    Reflow();
}
} // namespace NLS::UI
