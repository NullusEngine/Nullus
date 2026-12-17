#include "Shortcuts/EditorShortcutBindingEdits.h"
#include "Shortcuts/EditorShortcutService.h"
#include "Undo/EditorUndoService.h"
#include <ServiceLocator.h>

namespace NLS::Editor
{
namespace
{
class BindingCommand final : public IEditorUndoCommand
{
public:
    BindingCommand(std::string id, std::string before, std::string after)
        : m_id(std::move(id)), m_before(std::move(before)), m_after(std::move(after))
    {
    }
    UndoCommandInfo GetInfo() const override
    {
        UndoCommandInfo info;
        info.label = "Change shortcut " + m_id;
        info.sourceModule = "Properties";
        info.scopes = {{UndoScopeKind::ProjectSettings, "EditorShortcuts", 0}};
        info.affected = {m_id};
        info.estimatedBytes = sizeof(*this) + m_id.size() + m_before.size() + m_after.size();
        return info;
    }
    UndoValidationResult Validate(UndoDirection direction,
                                        const UndoExecutionContext&) const override
    {
        if (!NLS::Core::ServiceLocator::Contains<EditorShortcutService>())
            return UndoValidationResult::Stale("Shortcut service is closed");
        const auto current = NLS::Core::ServiceLocator::Get<EditorShortcutService>().CaptureBindingState(m_id);
        return current == (direction == UndoDirection::Undo ? m_after : m_before) || (direction == UndoDirection::Redo && current == m_after) ? UndoValidationResult::Ready() : UndoValidationResult::Conflict("Shortcut changed outside this edit");
    }
    UndoStartResult Apply(UndoDirection direction, const UndoExecutionContext&,
                                UndoCompletion) override
    {
        return NLS::Core::ServiceLocator::Get<EditorShortcutService>().RestoreBindingState(
                   m_id, direction == UndoDirection::Undo ? m_before : m_after) ?
                   UndoStartResult::Completed() :
                   UndoStartResult::Failed("Shortcut is no longer available");
    }
    bool TryMergeFrom(const IEditorUndoCommand&) override
    {
        return false;
    }

private:
    std::string m_id;
    std::string m_before, m_after;
};
}

bool ApplyShortcutBinding(const std::string& commandId, const ShortcutBinding& binding, std::string& error)
{
    if (!NLS::Core::ServiceLocator::Contains<EditorShortcutService>())
        return false;
    auto& service = NLS::Core::ServiceLocator::Get<EditorShortcutService>();
    const auto before = service.GetBinding(commandId);
    const auto beforeState = service.CaptureBindingState(commandId);
    if (before == binding)
        return true;
    const auto conflicts = service.ValidateBinding(commandId, binding);
    if (!conflicts.empty())
    {
        error = conflicts.front().message;
        return false;
    }
    if (!service.SetBinding(commandId, binding))
        return false;
    if (NLS::Core::ServiceLocator::Contains<EditorUndoService>())
    {
        const auto result = NLS::Core::ServiceLocator::Get<EditorUndoService>().RecordApplied(
            std::make_unique<BindingCommand>(commandId, beforeState, service.CaptureBindingState(commandId)));
        if (!result.Succeeded())
        {
            service.RestoreBindingState(commandId, beforeState);
            error = result.message;
            return false;
        }
    }
    return true;
}
bool ApplyShortcutSlot(const std::string& commandId, size_t slot, Input::BindingOverride value, std::string& error, bool force)
{
    if (!NLS::Core::ServiceLocator::Contains<EditorShortcutService>()) return false;
    auto& service = NLS::Core::ServiceLocator::Get<EditorShortcutService>();
    const auto before = service.CaptureBindingState(commandId);
    if (!service.SetBindingSlot(commandId, slot, std::move(value), error, force)) return false;
    const auto after = service.CaptureBindingState(commandId);
    if (before == after) return true;
    if (NLS::Core::ServiceLocator::Contains<EditorUndoService>())
    {
        const auto result = NLS::Core::ServiceLocator::Get<EditorUndoService>().RecordApplied(std::make_unique<BindingCommand>(commandId, before, after));
        if (!result.Succeeded()) { service.RestoreBindingState(commandId, before); error = result.message; return false; }
    }
    return service.SaveProfile({});
}
}
