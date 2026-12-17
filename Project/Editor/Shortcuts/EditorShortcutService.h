#pragma once

#include <vector>
#include <filesystem>
#include <map>
#include <optional>
#include <functional>

#include "EditorShortcutRegistry.h"
#include "EditorInputRouter.h"
#include "EditorInputActions.h"
#include <memory>
#include <Math/Vector3.h>
#include <Input/InputRebinding.h>

namespace NLS::Input { class InputSystem; class InputUser; class InputDomain; }

namespace NLS::Editor
{
    class EditorShortcutAdapter;

    // How a physical key is bound across contexts (the Shortcut Manager
    // legend states: unassigned / contextually bound / global / mixed).
    enum class EShortcutBindState
    {
        Unassigned,
        ContextuallyBound,
        Global,
        MixedBound
    };

    // A shortcut activation matched more than one command at runtime.
    struct ShortcutRuntimeConflict
    {
        std::string commandId;
        size_t slot = 0;
        std::vector<std::string> candidateIds;
        Input::BindingOverride binding;
        bool clutch = false;
    };

    class EditorShortcutService
    {
    public:
        EditorShortcutService();
        ~EditorShortcutService();
        void InitializeInput(Input::InputSystem& system);
        bool SetInputDefaults(std::shared_ptr<const Input::CompiledInput> definition);
        bool LoadDefaults(const std::filesystem::path& path, std::vector<std::string>& diagnostics);
        void UpdateInput(EditorInputRoute route);
        void PrepareInput(EditorInputRoute route);
        void DispatchInput(EditorInputRoute route);
        Maths::Vector3 GetNavigationValue() const;
        Input::ActionSnapshot GetInputState(EditorInputAction action);
        Input::InputUser* GetInputUser();
        Input::InputDomain* GetInputDomain();
        const std::filesystem::path& GetInputProfilePath() const { return m_inputProfilePath; }
        const std::vector<Input::BindingId>& GetBindingSlots(const std::string& id) const;
        CommandResult TryExecuteCommand(const std::string& id, const InvocationContext& context = {});
        std::string CaptureBindingState(const std::string& id) const;
        bool RestoreBindingState(const std::string& id, const std::string& snapshot);
        std::unique_ptr<Input::RebindingSession> BeginRebinding(const std::string& id, size_t slot);
        bool SetBindingSlot(const std::string& id, size_t slot, Input::BindingOverride value, std::string& error, bool force = false);
        // Other commands whose effective binding would collide with value.
        std::vector<std::string> GetSlotConflicts(const std::string& id, size_t slot, const Input::BindingOverride& value) const;
        bool IsSlotOverridden(const std::string& id, size_t slot) const;
        bool IsCommandOverridden(const std::string& id) const;
        std::map<Windowing::EKey, EShortcutBindState> GetKeyBindStates() const;
        std::vector<std::string> GetUnresolvedCommandIds() const;
        bool ResetAllBindings();
        std::vector<const ShortcutDescriptor*> SearchCommandsByBindingPrefix(const std::string& prefix) const;
        std::vector<const ShortcutDescriptor*> GetCommandsBoundToKey(Windowing::EKey key) const;
        int GetSlotIndexForKey(const std::string& id, Windowing::EKey key) const;
        Input::BindingOverride BuildKeyBindingOverride(const std::string& id, size_t slot,
            Windowing::EKey key, ShortcutModifiers modifiers) const;
        Input::BindingOverride BuildMouseBindingOverride(const std::string& id, size_t slot,
            uint16_t mouseButton, ShortcutModifiers modifiers) const;
        std::vector<ShortcutRuntimeConflict> DetectClutchConflicts() const;
        std::optional<ShortcutRuntimeConflict> DetectRuntimeConflict(const std::string& id) const;
        bool ExecuteCommandForced(const std::string& id, const InvocationContext& context = {});
        void SetConflictResolverCallback(std::function<void(const ShortcutRuntimeConflict&)> callback)
        {
            m_conflictResolverCallback = std::move(callback);
        }
        std::string GetBindingSlotDisplayText(const std::string& id, size_t slot) const;

        bool RegisterCommand(ShortcutCommand p_command);
        void RegisterContext(ShortcutContext p_context);
        std::vector<ShortcutConflict> ValidateBinding(
            const std::string& p_commandId,
            const ShortcutBinding& p_binding) const;
        // Legacy JSON is read only when the new profile does not exist.
        bool LoadProfile(const std::filesystem::path& p_path);
        const std::vector<std::string>& GetProfileDiagnostics() const { return m_profileDiagnostics; }
        bool SaveProfile(const std::filesystem::path& p_path) const;
        bool SetBinding(const std::string& p_commandId, const ShortcutBinding& p_binding);
        bool ClearBinding(const std::string& p_commandId);
        bool ResetBinding(const std::string& p_commandId);
        std::vector<const ShortcutDescriptor*> SearchCommands(const std::string& p_query) const;
        std::vector<const ShortcutDescriptor*> GetCommands() const;
        std::string GetBindingDisplayText(const std::string& p_commandId) const;
        ShortcutBinding GetBinding(const std::string& p_commandId) const;

        const EditorShortcutRegistry& GetRegistry() const;
        EditorShortcutRegistry& GetRegistry();

        // --- Named profiles (Shortcut Manager model) ---
        // "Default" is the read-only empty profile: editing it first creates
        // a "Default copy" and switches to it (EnsureEditableProfile).
        static constexpr const char* kDefaultProfileId = "Default";
        std::string GetActiveProfileId() const;
        bool LoadActiveProfile();
        bool SwitchProfile(const std::string& id);
        bool EnsureEditableProfile();
        bool CreateProfile(const std::string& name, std::string& newId);
        bool CreateProfile(const std::string& name, const std::string& parentId, std::string& newId);
        std::string GetProfileParent(const std::string& id) const;
        bool SetProfileParent(const std::string& id, const std::string& parentId);
        bool RenameProfile(const std::string& oldId, const std::string& newId);
        bool DeleteProfile(const std::string& id);
        bool ImportProfileFile(const std::filesystem::path& path);
        bool ExportProfileFile(const std::filesystem::path& path) const;
        std::vector<std::string> ListProfileIds() const;
        static bool IsValidProfileId(const std::string& id, std::string* reason = nullptr);

    private:
        std::filesystem::path ProfileFilePathFor(const std::string& id) const;
        std::filesystem::path ProfileModeDirectory() const;
        bool WriteProfileFile(const std::filesystem::path& path, const Input::InputProfile& profile,
            const std::string& parentId, const std::string& id) const;
        bool ReadProfileFile(const std::filesystem::path& path, Input::InputProfile& profile,
            std::string& parentId) const;
        bool WriteProfileMeta(const std::string& id, const std::string& parentId) const;
        std::vector<std::string> ResolveProfileChain(const std::string& id) const;
        Input::InputProfile StripInheritedOverrides(const Input::InputProfile& merged) const;
        void PersistActiveProfileId() const;
        const ShortcutDescriptor* FindDescriptor(const std::string& id) const;
        const ShortcutDescriptor* FindBindingDescriptor(Input::BindingId binding) const;
        bool AllowsBindingOverlap(const ShortcutDescriptor& first, const ShortcutDescriptor& second) const;
        bool AreContextsMutuallyExclusive(const ShortcutContextId& p_first, const ShortcutContextId& p_second) const;
        bool AreInputContextsMutuallyExclusive(Input::ContextId first, Input::ContextId second) const;

    private:
        EditorShortcutRegistry m_registry;
        std::vector<ShortcutContext> m_contexts;
        std::vector<std::string> m_profileDiagnostics;
        std::unique_ptr<EditorShortcutAdapter> m_adapter;
        std::filesystem::path m_inputProfilePath;
        std::filesystem::path m_defaultsPath;
        std::filesystem::file_time_type m_defaultsTime;
        double m_nextDefaultsPoll = 0;
        mutable std::string m_activeProfileId = kDefaultProfileId;
        mutable bool m_activeProfileLoaded = false;
        // Effective overrides contributed by ancestor profiles of the active
        // profile. Saving strips entries identical to these so a child only
        // persists its own deltas (parent-profile semantics).
        mutable Input::InputProfile m_inheritedProfile;
        mutable bool m_hasInheritedProfile = false;
        std::function<void(const ShortcutRuntimeConflict&)> m_conflictResolverCallback;
        std::map<std::string, bool> m_clutchPreviousState;
        bool m_clutchConflictPending = false;
    };
}
