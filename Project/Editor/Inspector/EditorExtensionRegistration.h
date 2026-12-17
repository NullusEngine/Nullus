#pragma once

namespace NLS::Editor
{
class InspectorRegistry;

// Registers the generated editor-extension descriptors (component editors and their
// factories) exactly once for this process. The Inspector calls this before resolving a
// custom editor, so a panel does not have to know which generated target owns them.
void EnsureEditorExtensionsRegistered();
} // namespace NLS::Editor

namespace NLS::meta_generated
{
void RegisterEditorExtensions_EditorProject(NLS::Editor::InspectorRegistry& registry);
}
