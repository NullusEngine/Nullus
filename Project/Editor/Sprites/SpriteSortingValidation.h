#pragma once

#if defined(NLS_ENABLE_TEST_HOOKS)
namespace NLS::Editor { class EditorActions; }
namespace NLS::Editor
{
// Runs only when explicitly enabled by the validation runner. No desktop input.
void TickSpriteSortingValidation(EditorActions& actions);
}
#endif
