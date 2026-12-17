#include "UI/Text/UITextEditorEngine.h"
#include <utility>

namespace NLS::UI
{
UITextEditorEngine::UITextEditorEngine(FocusChanged focusChanged, IndexChanged indexChanged)
    : m_focusChanged(std::move(focusChanged))
    , m_indexChanged(std::move(indexChanged))
{
}

void UITextEditorEngine::SetCallbacks(FocusChanged focusChanged, IndexChanged indexChanged)
{
    m_focusChanged = std::move(focusChanged);
    m_indexChanged = std::move(indexChanged);
}

void UITextEditorEngine::SetHasFocus(const bool hasFocus)
{
    if (m_hasFocus == hasFocus)
        return;
    m_hasFocus = hasFocus;
    if (m_focusChanged)
        m_focusChanged();
}

void UITextEditorEngine::OnCursorIndexChange()
{
    if (m_indexChanged)
        m_indexChanged();
}

void UITextEditorEngine::OnSelectIndexChange()
{
    if (m_indexChanged)
        m_indexChanged();
}
}
