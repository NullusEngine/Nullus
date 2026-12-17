#include "Shortcuts/EditorShortcutService.h"
#include "EditorShortcutAdapter.h"
#include "Settings/EditorPrefs.h"
#include <Input/InputRebinding.h>
#include <Core/Inputs/InputSerialization.h>
#include <Platform/Windowing/Inputs/InputDisplay.h>

#include <algorithm>
#include <fstream>
#include <set>

#include <cctype>
#include <unordered_set>
#include "Core/Filesystem/FileSystemQuery.h"

namespace NLS::Editor
{
    namespace { Input::BindingOverride ToInput(const std::string&, const ShortcutBinding&, size_t slot = 0); ShortcutBinding FromInput(const Input::InputUser&, Input::BindingId); }
    EditorShortcutService::EditorShortcutService() = default;
    EditorShortcutService::~EditorShortcutService() = default;
    void EditorShortcutService::InitializeInput(Input::InputSystem& system)
    {

        m_adapter = std::make_unique<EditorShortcutAdapter>(system, m_registry);

        m_adapter->Rebuild(m_contexts);

    }
    bool EditorShortcutService::SetInputDefaults(std::shared_ptr<const Input::CompiledInput> definition)
    {
        if (!m_adapter || !definition) return false;
        m_adapter->SetDefaults(std::move(definition));
        m_adapter->Rebuild(m_contexts);
        return true;
    }
    const std::vector<Input::BindingId>& EditorShortcutService::GetBindingSlots(const std::string& id) const
    {
        static const std::vector<Input::BindingId> empty;
        return m_adapter && FindDescriptor(id) ? m_adapter->GetBindingSlots(id) : empty;
    }
    bool EditorShortcutService::LoadDefaults(const std::filesystem::path& path, std::vector<std::string>& diagnostics)
    {
        if (!m_adapter) return false;
        Input::InputDefinition definition;
        if (!NLS::Core::LoadInputDefinition(path, definition, diagnostics)) return false;
        auto compiled = Input::CompiledInput::Compile(std::move(definition), diagnostics);
        if (!compiled) return false;
        SetInputDefaults(std::move(compiled));
        m_defaultsPath = path;
        std::error_code ec; m_defaultsTime = std::filesystem::last_write_time(path, ec);
        return true;
    }
    void EditorShortcutService::UpdateInput(EditorInputRoute route) { if (m_adapter) m_adapter->Update(m_contexts, route); }
    void EditorShortcutService::PrepareInput(EditorInputRoute route)
    {
        if (!m_adapter) return;
        const auto now = m_adapter->GetSystem().Now();
        if (!m_defaultsPath.empty() && now >= m_nextDefaultsPoll)
        {
            m_nextDefaultsPoll = now + .5;
            std::error_code ec; const auto stamp = std::filesystem::last_write_time(m_defaultsPath, ec);
            if (!ec && stamp != m_defaultsTime)
            { std::vector<std::string> diagnostics; LoadDefaults(m_defaultsPath, diagnostics); }
        }
        m_adapter->Prepare(m_contexts, route);
        if (m_conflictResolverCallback && !m_clutchConflictPending)
        {
            // Clutch (continuous) activations have no discrete callback to
            // intercept, so watch for their rising edge here: the first frame
            // a continuous action actuates, route conflicts to the resolver
            // (Rebind-only) instead of silently picking a winner.
            const auto settings = EditorShortcutAdapter::ContinuousSettings();
            for (size_t index = 0; index < settings.size() && !m_clutchConflictPending; ++index)
            {
                const auto& descriptor = settings[index];
                const bool actuated = GetInputState(static_cast<EditorInputAction>(index)).actuated;
                const bool previously = m_clutchPreviousState[descriptor.id];
                m_clutchPreviousState[descriptor.id] = actuated;
                if (actuated && !previously)
                {
                    if (auto conflict = DetectRuntimeConflict(descriptor.id))
                    {
                        conflict->clutch = true;
                        m_clutchConflictPending = true;
                        m_conflictResolverCallback(*conflict);
                    }
                }
            }
        }
        else if (m_clutchConflictPending)
        {
            const auto settings = EditorShortcutAdapter::ContinuousSettings();
            const bool anyActuated = std::any_of(settings.begin(), settings.end(),
                [this](const ShortcutDescriptor& descriptor) {
                    const auto index = static_cast<size_t>(std::find_if(
                        EditorShortcutAdapter::ContinuousSettings().begin(), EditorShortcutAdapter::ContinuousSettings().end(),
                        [&](const ShortcutDescriptor& item) { return item.id == descriptor.id; }) -
                        EditorShortcutAdapter::ContinuousSettings().begin());
                    return GetInputState(static_cast<EditorInputAction>(index)).actuated;
                });
            if (!anyActuated)
                m_clutchConflictPending = false;
        }
    }
    void EditorShortcutService::DispatchInput(EditorInputRoute route) { if (m_adapter) m_adapter->Dispatch(route); }
    Maths::Vector3 EditorShortcutService::GetNavigationValue() const
    {
        if (!m_adapter) return {};
        return m_adapter->GetNavigationValue().vector;
    }
    Input::InputUser* EditorShortcutService::GetInputUser() { return m_adapter ? &m_adapter->GetUser() : nullptr; }
    Input::InputDomain* EditorShortcutService::GetInputDomain() { return m_adapter ? &m_adapter->GetDomain() : nullptr; }
    Input::ActionSnapshot EditorShortcutService::GetInputState(EditorInputAction action)
    { return m_adapter ? m_adapter->GetInputState(action) : Input::ActionSnapshot{}; }
    std::unique_ptr<Input::RebindingSession> EditorShortcutService::BeginRebinding(const std::string& id, size_t slot)
    {
        const auto* command = FindDescriptor(id);
        if (!m_adapter || !command || slot >= GetBindingSlots(id).size()) return {};
        Input::RebindingOptions options;
        return std::make_unique<Input::RebindingSession>(m_adapter->GetSystem(), m_adapter->GetUser(), GetBindingSlots(id)[slot], options);
    }
    bool EditorShortcutService::SetBindingSlot(const std::string& id, size_t slot, Input::BindingOverride value, std::string& error, bool force)
    {
        const auto* command = FindDescriptor(id);
        if (!m_adapter || !command || slot >= GetBindingSlots(id).size()) return false;
        if (command->requiredBinding && value.state == Input::OverrideState::ExplicitlyUnbound)
        { error = "This command requires a binding"; return false; }
        value.binding = GetBindingSlots(id)[slot];
        if (value.state != Input::OverrideState::ExplicitlyUnbound)
        {
            auto parts = value.parts;
            auto chord = value.chord.value_or(Input::Chord{});
            if (value.state == Input::OverrideState::Default)
                for (const auto& context : m_adapter->GetUser().GetDefinition()->GetDefinition().contexts)
                    for (const auto& binding : context.bindings) if (binding.id == value.binding) { parts = binding.parts; chord = binding.chord; }
            for (const auto& conflict : FindBindingConflicts(m_adapter->GetUser(), value.binding, parts, chord,
                [this](auto first, auto second) { return AreInputContextsMutuallyExclusive(first, second); }))
            {
                const auto* other = FindBindingDescriptor(conflict.binding);
                if (other && AllowsBindingOverlap(*command, *other)) continue;
                if (force) continue;
                const auto otherName = other != nullptr ? other->displayName : conflict.binding.ToString();
                error = "The key is already assigned to \"" + otherName + "\". Reassign it, or cancel.";
                return false;
            }
        }
        m_adapter->GetUser().SetBindingOverride(std::move(value));
        return true;
    }
    std::string EditorShortcutService::GetBindingSlotDisplayText(const std::string& id, size_t slot) const
    {
        if (!m_adapter) return slot == 0 ? GetBindingDisplayText(id) : std::string{};
        const auto& slots = GetBindingSlots(id);
        return slot < slots.size() ? Windowing::GetBindingDisplayName(m_adapter->GetUser(), slots[slot]) : std::string{};
    }
    std::vector<std::string> EditorShortcutService::GetSlotConflicts(const std::string& id, size_t slot, const Input::BindingOverride& value) const
    {
        std::vector<std::string> result;
        const auto* command = FindDescriptor(id);
        if (!m_adapter || !command || slot >= GetBindingSlots(id).size() || value.state == Input::OverrideState::ExplicitlyUnbound)
            return result;
        auto parts = value.parts;
        auto chord = value.chord.value_or(Input::Chord{});
        Input::BindingId binding = GetBindingSlots(id)[slot];
        if (value.state == Input::OverrideState::Default)
            for (const auto& context : m_adapter->GetUser().GetDefinition()->GetDefinition().contexts)
                for (const auto& defBinding : context.bindings)
                    if (defBinding.id == binding) { parts = defBinding.parts; chord = defBinding.chord; }
        if (parts.empty())
            return result;
        for (const auto& conflict : FindBindingConflicts(m_adapter->GetUser(), binding, parts, chord,
            [this](auto first, auto second) { return AreInputContextsMutuallyExclusive(first, second); }))
        {
            const auto* other = FindBindingDescriptor(conflict.binding);
            if (!other || AllowsBindingOverlap(*command, *other))
                continue;
            if (std::find(result.begin(), result.end(), other->id) == result.end())
                result.push_back(other->id);
        }
        return result;
    }
    bool EditorShortcutService::IsSlotOverridden(const std::string& id, size_t slot) const
    {
        if (!m_adapter || slot >= GetBindingSlots(id).size())
            return false;
        const auto binding = GetBindingSlots(id)[slot];
        const auto& profile = m_adapter->GetUser().GetProfile();
        return std::any_of(profile.overrides.begin(), profile.overrides.end(),
            [&](const Input::BindingOverride& item) { return item.binding == binding && item.state != Input::OverrideState::Default; });
    }
    bool EditorShortcutService::IsCommandOverridden(const std::string& id) const
    {
        for (size_t slot = 0; slot < GetBindingSlots(id).size(); ++slot)
            if (IsSlotOverridden(id, slot))
                return true;
        return false;
    }
    std::map<Windowing::EKey, EShortcutBindState> EditorShortcutService::GetKeyBindStates() const
    {
        struct Occupancy { bool global = false; std::set<std::string> contexts; };
        std::map<Windowing::EKey, Occupancy> occupancy;
        if (m_adapter)
        {
            for (const auto* descriptor : GetCommands())
            {
                for (const auto bindingId : GetBindingSlots(descriptor->id))
                {
                    const auto binding = FromInput(m_adapter->GetUser(), bindingId);
                    if (!binding.IsValid())
                        continue;
                    auto& entry = occupancy[binding.primaryKey];
                    entry.contexts.insert(descriptor->context);
                    if (descriptor->context == ShortcutContexts::Global)
                        entry.global = true;
                }
            }
        }
        std::map<Windowing::EKey, EShortcutBindState> result;
        for (const auto& [key, entry] : occupancy)
        {
            if (entry.contexts.size() > 1)
                result[key] = EShortcutBindState::MixedBound;
            else if (entry.global)
                result[key] = EShortcutBindState::Global;
            else
                result[key] = EShortcutBindState::ContextuallyBound;
        }
        return result;
    }
    std::vector<std::string> EditorShortcutService::GetUnresolvedCommandIds() const
    {
        std::vector<std::string> result;
        if (!m_adapter)
            return result;
        for (const auto& item : m_adapter->GetUser().GetProfile().unresolved)
        {
            if (const auto* descriptor = FindBindingDescriptor(item.binding))
            {
                if (std::find(result.begin(), result.end(), descriptor->id) == result.end())
                    result.push_back(descriptor->id);
            }
        }
        return result;
    }
    std::vector<const ShortcutDescriptor*> EditorShortcutService::GetCommandsBoundToKey(Windowing::EKey key) const
    {
        std::vector<const ShortcutDescriptor*> result;
        if (!m_adapter)
            return result;
        for (const auto* descriptor : GetCommands())
        {
            for (const auto bindingId : GetBindingSlots(descriptor->id))
            {
                const auto binding = FromInput(m_adapter->GetUser(), bindingId);
                if (binding.IsValid() && binding.primaryKey == key)
                {
                    result.push_back(descriptor);
                    break;
                }
            }
        }
        return result;
    }
    int EditorShortcutService::GetSlotIndexForKey(const std::string& id, Windowing::EKey key) const
    {
        if (!m_adapter)
            return -1;
        const auto& slots = GetBindingSlots(id);
        for (size_t slot = 0; slot < slots.size(); ++slot)
        {
            const auto binding = FromInput(m_adapter->GetUser(), slots[slot]);
            if (binding.IsValid() && binding.primaryKey == key)
                return static_cast<int>(slot);
        }
        return -1;
    }
    bool EditorShortcutService::ResetAllBindings()
    {
        if (!m_adapter)
            return false;
        m_adapter->GetUser().SetProfile(Input::InputProfile{});
        return SaveProfile({});
    }
    std::vector<const ShortcutDescriptor*> EditorShortcutService::SearchCommandsByBindingPrefix(const std::string& prefix) const
    {
        std::vector<const ShortcutDescriptor*> result;
        if (prefix.empty())
            return GetCommands();
        auto normalize = [](std::string value) {
            std::transform(value.begin(), value.end(), value.begin(),
                [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            return value;
        };
        const auto wanted = normalize(prefix);
        for (const auto* descriptor : GetCommands())
        {
            for (size_t slot = 0; slot < GetBindingSlots(descriptor->id).size(); ++slot)
            {
                const auto text = normalize(GetBindingSlotDisplayText(descriptor->id, slot));
                // GetBindingDisplayText joins slots with " / "; match per slot
                // and also its first segment text (the prefix matches the
                // binding's display string).
                if (text.rfind(wanted, 0) == 0)
                {
                    result.push_back(descriptor);
                    break;
                }
            }
        }
        return result;
    }
    Input::BindingOverride EditorShortcutService::BuildKeyBindingOverride(const std::string& id, size_t slot,
        Windowing::EKey key, ShortcutModifiers modifiers) const
    {
        const auto binding = ShortcutBinding::FromKey(key, modifiers);
        auto value = ToInput(id, binding, slot);
        if (slot < GetBindingSlots(id).size())
            value.binding = GetBindingSlots(id)[slot];
        return value;
    }

    Input::BindingOverride EditorShortcutService::BuildMouseBindingOverride(const std::string& id, size_t slot,
        uint16_t mouseButton, ShortcutModifiers modifiers) const
    {
        Input::BindingOverride value;
        if (slot < GetBindingSlots(id).size())
            value.binding = GetBindingSlots(id)[slot];
        value.state = Input::OverrideState::Override;
        Input::ControlPart part;
        part.path.device = Input::DeviceKind::Mouse;
        part.path.kind = Input::ControlKind::Button;
        part.path.control = mouseButton;
        part.contribution = Input::InputValue{1};
        if (id.starts_with("scene-view.fly-"))
            part.contribution = EditorShortcutAdapter::NavigationContribution(id);
        value.parts = {part};
        const auto keyChord = EditorShortcutAdapter::ConvertChord(ShortcutBinding::FromKey(Windowing::EKey::KEY_A, modifiers));
        value.chord = keyChord;
        if (id.starts_with("scene-view.fly-"))
            value.chord = EditorShortcutAdapter::NavigationChord(ShortcutBinding::FromKey(Windowing::EKey::KEY_A, modifiers));
        return value;
    }

    std::vector<ShortcutRuntimeConflict> EditorShortcutService::DetectClutchConflicts() const
    {
        std::vector<ShortcutRuntimeConflict> result;
        for (const auto& descriptor : EditorShortcutAdapter::ContinuousSettings())
        {
            if (auto conflict = DetectRuntimeConflict(descriptor.id))
            {
                conflict->clutch = true;
                result.push_back(std::move(*conflict));
            }
        }
        for (const auto& descriptor : EditorShortcutAdapter::NavigationSettings())
        {
            if (auto conflict = DetectRuntimeConflict(descriptor.id))
            {
                conflict->clutch = true;
                result.push_back(std::move(*conflict));
            }
        }
        return result;
    }

    std::optional<ShortcutRuntimeConflict> EditorShortcutService::DetectRuntimeConflict(const std::string& id) const
    {
        const auto* command = FindDescriptor(id);
        if (!m_adapter || !command)
            return std::nullopt;
        const auto& slots = GetBindingSlots(id);
        for (size_t slot = 0; slot < slots.size(); ++slot)
        {
            const auto parts = m_adapter->GetUser().GetEffectiveBinding(slots[slot]);
            if (parts.empty())
                continue;
            const auto conflicts = FindBindingConflicts(m_adapter->GetUser(), slots[slot], parts,
                m_adapter->GetUser().GetEffectiveChord(slots[slot]),
                [this](auto first, auto second) { return AreInputContextsMutuallyExclusive(first, second); });
            ShortcutRuntimeConflict result;
            result.commandId = id;
            result.slot = slot;
            result.binding.binding = slots[slot];
            result.binding.state = Input::OverrideState::Override;
            result.binding.parts.assign(parts.begin(), parts.end());
            result.binding.chord = m_adapter->GetUser().GetEffectiveChord(slots[slot]);
            for (const auto& conflict : conflicts)
            {
                const auto* other = FindBindingDescriptor(conflict.binding);
                if (!other || other->id == id || AllowsBindingOverlap(*command, *other))
                    continue;
                if (std::find(result.candidateIds.begin(), result.candidateIds.end(), other->id) == result.candidateIds.end())
                    result.candidateIds.push_back(other->id);
            }
            if (!result.candidateIds.empty())
            {
                result.candidateIds.insert(result.candidateIds.begin(), id);
                return result;
            }
        }
        return std::nullopt;
    }

    bool EditorShortcutService::ExecuteCommandForced(const std::string& id, const InvocationContext& context)
    {
        return m_registry.TryExecuteCommand(id, context) == CommandResult::Completed;
    }

    CommandResult EditorShortcutService::TryExecuteCommand(const std::string& id, const InvocationContext& context)
    {
        if (context.source == CommandSource::Shortcut && m_conflictResolverCallback)
        {
            if (const auto conflict = DetectRuntimeConflict(id))
            {
                m_conflictResolverCallback(*conflict);
                return CommandResult::Pending;
            }
        }
        return m_registry.TryExecuteCommand(id, context);
    }
    namespace
    {
        ShortcutBinding FromInput(const Input::InputUser& user, Input::BindingId id)
        {
            const auto parts = user.GetEffectiveBinding(id);
            if (parts.empty() || parts[0].path.device != Input::DeviceKind::Keyboard || parts[0].path.kind != Input::ControlKind::Button) return ShortcutBinding::Unassigned();
            const auto chord = user.GetEffectiveChord(id);
            ShortcutModifiers modifiers = 0;
            const auto bits = static_cast<uint8_t>(chord.modifiers);
            if (bits & 1u) modifiers |= ToModifierMask(EShortcutModifier::Shift);
            if (bits & 2u) modifiers |= ToModifierMask(EShortcutModifier::Ctrl);
            if (bits & 4u) modifiers |= ToModifierMask(EShortcutModifier::Alt);
            if (bits & 8u) modifiers |= ToModifierMask(EShortcutModifier::Super);
            if (bits & 16u) modifiers |= ToModifierMask(EShortcutModifier::Primary);
            return ShortcutBinding::FromKey(static_cast<Windowing::EKey>(parts[0].path.control), modifiers);
        }
        Input::BindingOverride ToInput(const std::string& id, const ShortcutBinding& binding, size_t slot)
        {
            Input::BindingOverride result;
            result.binding = EditorShortcutAdapter::BindingForCommand(id, slot);
            result.state = binding.IsValid() ? Input::OverrideState::Override : Input::OverrideState::ExplicitlyUnbound;
            if (binding.IsValid())
            {
                result.parts = {{{Input::DeviceKind::Keyboard, Input::ControlKind::Button, static_cast<uint16_t>(binding.primaryKey)}, {1}}};
                result.chord = EditorShortcutAdapter::ConvertChord(binding);
                if (id.starts_with("scene-view.fly-"))
                {
                    result.chord = EditorShortcutAdapter::NavigationChord(binding);
                    result.parts[0].contribution = EditorShortcutAdapter::NavigationContribution(id);
                }
            }
            return result;
        }
    }

    bool EditorShortcutService::RegisterCommand(ShortcutCommand p_command)
    {
        return m_registry.RegisterCommand(std::move(p_command));
    }

    void EditorShortcutService::RegisterContext(ShortcutContext p_context)
    {
        m_contexts.emplace_back(std::move(p_context));
    }

    std::vector<ShortcutConflict> EditorShortcutService::ValidateBinding(
        const std::string& p_commandId,
        const ShortcutBinding& p_binding) const
    {
        const auto* target = FindDescriptor(p_commandId);
        const auto& slots = GetBindingSlots(p_commandId);
        if (!m_adapter || !target || slots.empty()) return {};
        if (!p_binding.IsValid()) return {{EShortcutConflictType::InvalidBinding, p_binding, {p_commandId}, "Shortcut binding is invalid.", true}};
        auto converted = ToInput(p_commandId, p_binding);
        converted.binding = slots.front();
        const auto collisions = FindBindingConflicts(m_adapter->GetUser(), converted.binding, converted.parts, *converted.chord,
            [this](auto first, auto second) { return AreInputContextsMutuallyExclusive(first, second); });
        std::vector<ShortcutConflict> result;
        for (const auto& collision : collisions)
            for (const auto* other : GetCommands())
            {
                const auto& bindings = GetBindingSlots(other->id);
                if (std::find(bindings.begin(), bindings.end(), collision.binding) == bindings.end() || AllowsBindingOverlap(*target, *other)) continue;
                const auto type = target->context == other->context ? (target->context == ShortcutContexts::Global ? EShortcutConflictType::DuplicateGlobal : EShortcutConflictType::DuplicateContext) : EShortcutConflictType::GlobalContextCollision;
                result.push_back({type, p_binding, {p_commandId, other->id}, "Shortcut conflicts with " + other->displayName, true});
            }
        return result;
    }

    bool EditorShortcutService::LoadProfile(const std::filesystem::path& path)
    {
        if (!m_adapter || path.extension() != ".shortcut") return false;
        m_profileDiagnostics.clear();
        const NLS::Core::StatusResult exists = NLS::Core::FilesystemQuery::Exists(path);
        if (!exists.Ok() && exists.error != NLS::Core::kFileSystemErrorNotFound) return false;
        if (exists.value)
        {
            Input::InputProfile profile;
            std::string parent;
            if (!ReadProfileFile(path, profile, parent)) return false;
            m_adapter->GetUser().SetProfile(std::move(profile));
        }
        else
        {
            const auto previous = m_adapter->GetUser().GetProfile();
            m_adapter->GetUser().SetProfile(Input::InputProfile{});
            if (!WriteProfileFile(path, Input::InputProfile{}, {}, path.stem().string()))
            {
                m_adapter->GetUser().SetProfile(previous);
                return false;
            }
        }
        m_inputProfilePath = path;
        return true;
    }

    bool EditorShortcutService::SaveProfile(const std::filesystem::path& path) const
    {
        if (!m_adapter) return false;
        const auto& destination = path.empty() ? m_inputProfilePath : path;
        if (destination.empty() || destination.extension() != ".shortcut") return false;
        auto profile = m_adapter->GetUser().GetProfile();
        if (m_hasInheritedProfile)
            profile = StripInheritedOverrides(profile);
        const std::string active = GetActiveProfileId();
        const std::string parent = active == kDefaultProfileId ? std::string{} : GetProfileParent(active);
        return WriteProfileFile(destination, profile, parent, active);
    }

    namespace
    {
        void StoreOverride(Input::InputProfile& profile, Input::BindingOverride value, bool resolved = true)
        {
            if (resolved) std::erase_if(profile.unresolved, [&](const auto& item) { return item.binding == value.binding; });
            const auto found = std::find_if(profile.overrides.begin(), profile.overrides.end(), [&](const auto& item) { return item.binding == value.binding; });
            if (found == profile.overrides.end()) profile.overrides.push_back(std::move(value)); else *found = std::move(value);
        }
    }

    bool EditorShortcutService::SetBinding(const std::string& id, const ShortcutBinding& binding)
    {
        const auto& slots = GetBindingSlots(id);
        if (!m_adapter || !FindDescriptor(id) || slots.empty() || !ValidateBinding(id, binding).empty()) return false;
        auto profile = m_adapter->GetUser().GetProfile();
        auto value = ToInput(id, binding); value.binding = slots.front();
        StoreOverride(profile, std::move(value));
        // Command-wide assignment keeps the legacy replacement-of-all-aliases
        // contract. Independent slots use SetBindingSlot instead.
        for (size_t slot = 1; slot < slots.size(); ++slot)
            StoreOverride(profile, {slots[slot], Input::OverrideState::ExplicitlyUnbound});
        m_adapter->GetUser().SetProfile(std::move(profile));
        return true;
    }

    bool EditorShortcutService::ClearBinding(const std::string& id)
    {
        const auto* descriptor = FindDescriptor(id);
        const auto& slots = GetBindingSlots(id);
        if (!m_adapter || !descriptor || descriptor->requiredBinding || slots.empty()) return false;
        auto profile = m_adapter->GetUser().GetProfile();
        for (auto binding : slots) StoreOverride(profile, {binding, Input::OverrideState::ExplicitlyUnbound});
        m_adapter->GetUser().SetProfile(std::move(profile));
        return true;
    }

    bool EditorShortcutService::ResetBinding(const std::string& id)
    {
        const auto& slots = GetBindingSlots(id);
        if (!m_adapter || slots.empty()) return false;
        // Validate the entire reset before committing any slot.
        const auto* descriptor = FindDescriptor(id);
        for (const auto& context : m_adapter->GetUser().GetDefinition()->GetDefinition().contexts)
            for (const auto& binding : context.bindings)
                if (std::find(slots.begin(), slots.end(), binding.id) != slots.end())
                    for (const auto& conflict : FindBindingConflicts(m_adapter->GetUser(), binding.id, binding.parts, binding.chord,
                        [this](auto first, auto second) { return AreInputContextsMutuallyExclusive(first, second); }))
                    {
                        const auto* other = FindBindingDescriptor(conflict.binding);
                        if (!other || !AllowsBindingOverlap(*descriptor, *other)) return false;
                    }
        auto profile = m_adapter->GetUser().GetProfile();
        for (auto binding : slots)
        {
            std::erase_if(profile.overrides, [&](const auto& item) { return item.binding == binding; });
            std::erase_if(profile.unresolved, [&](const auto& item) { return item.binding == binding; });
        }
        m_adapter->GetUser().SetProfile(std::move(profile));
        return true;
    }

    std::vector<const ShortcutDescriptor*> EditorShortcutService::SearchCommands(const std::string& p_query) const
    {
        auto normalize = [](std::string value)
        {
            std::transform(
                value.begin(),
                value.end(),
                value.begin(),
                [](unsigned char ch)
                {
                    return static_cast<char>(std::tolower(ch));
                });
            return value;
        };

        const auto query = normalize(p_query);
        std::vector<const ShortcutDescriptor*> result;
        for (const auto* descriptor : GetCommands())
        {
            const auto& command = *descriptor;
            const auto haystack = normalize(
                command.id + " " +
                command.displayName + " " +
                command.category + " " +
                command.context + " " +
                GetBindingDisplayText(command.id));

            if (query.empty() || haystack.find(query) != std::string::npos)
                result.push_back(&command);
        }

        return result;
    }

    std::vector<const ShortcutDescriptor*> EditorShortcutService::GetCommands() const
    {
        std::vector<const ShortcutDescriptor*> result;
        for (const auto& command : m_registry.GetCommands()) result.push_back(&command);
        for (const auto& setting : EditorShortcutAdapter::NavigationSettings())
            if (!GetBindingSlots(setting.id).empty()) result.push_back(&setting);
        for (const auto& setting : EditorShortcutAdapter::ContinuousSettings())
            if (!m_registry.FindCommand(setting.id) && !GetBindingSlots(setting.id).empty()) result.push_back(&setting);
        return result;
    }

    const ShortcutDescriptor* EditorShortcutService::FindDescriptor(const std::string& id) const
    {
        if (const auto* command = m_registry.FindCommand(id)) return command;
        for (const auto& setting : EditorShortcutAdapter::NavigationSettings()) if (setting.id == id) return &setting;
        for (const auto& setting : EditorShortcutAdapter::ContinuousSettings()) if (setting.id == id) return &setting;
        return nullptr;
    }

    bool EditorShortcutService::AllowsBindingOverlap(const ShortcutDescriptor& first, const ShortcutDescriptor& second) const
    {
        return first.context != second.context &&
            ((first.context != ShortcutContexts::Global && second.context != ShortcutContexts::Global) ||
             first.allowContextOverride || second.allowContextOverride);
    }

    const ShortcutDescriptor* EditorShortcutService::FindBindingDescriptor(Input::BindingId binding) const
    {
        for (const auto* descriptor : GetCommands())
        {
            const auto& slots = GetBindingSlots(descriptor->id);
            if (std::find(slots.begin(), slots.end(), binding) != slots.end()) return descriptor;
        }
        return nullptr;
    }

    std::string EditorShortcutService::GetBindingDisplayText(const std::string& id) const
    {
        std::string result;
        if (m_adapter) for (auto binding : GetBindingSlots(id))
        {
            if (m_adapter->GetUser().GetEffectiveBinding(binding).empty()) continue;
            if (!result.empty()) result += " / ";
            result += Windowing::GetBindingDisplayName(m_adapter->GetUser(), binding);
        }
        return result.empty() ? "Unassigned" : result;
    }

    ShortcutBinding EditorShortcutService::GetBinding(const std::string& id) const
    {
        const auto& slots = GetBindingSlots(id);
        return m_adapter && !slots.empty() ? FromInput(m_adapter->GetUser(), slots.front()) : ShortcutBinding::Unassigned();
    }

    std::string EditorShortcutService::CaptureBindingState(const std::string& id) const
    {
        const auto& slots = GetBindingSlots(id);
        if (!m_adapter || slots.empty()) return {};
        Input::InputProfile snapshot;
        const auto& profile = m_adapter->GetUser().GetProfile();
        for (auto binding : slots)
        {
            const auto found = std::find_if(profile.overrides.begin(), profile.overrides.end(), [&](const auto& item) { return item.binding == binding; });
            snapshot.overrides.push_back(found == profile.overrides.end() ? Input::BindingOverride{binding} : *found);
            for (const auto& item : profile.unresolved) if (item.binding == binding) snapshot.unresolved.push_back(item);
        }
        return NLS::Core::SerializeInputProfile(snapshot);
    }
    bool EditorShortcutService::RestoreBindingState(const std::string& id, const std::string& snapshot)
    {
        const auto& slots = GetBindingSlots(id);
        if (!m_adapter || slots.empty()) return false;
        Input::InputProfile state;
        std::vector<std::string> diagnostics;
        if (!NLS::Core::ParseInputProfile(snapshot, state, diagnostics)) return false;
        const auto valid = [&](const auto& item) { return std::find(slots.begin(), slots.end(), item.binding) != slots.end(); };
        if (state.overrides.size() != slots.size() || !std::all_of(state.overrides.begin(), state.overrides.end(), valid) ||
            !std::all_of(state.unresolved.begin(), state.unresolved.end(), valid)) return false;
        auto profile = m_adapter->GetUser().GetProfile();
        for (auto binding : slots)
        {
            std::erase_if(profile.overrides, [&](const auto& item) { return item.binding == binding; });
            std::erase_if(profile.unresolved, [&](const auto& item) { return item.binding == binding; });
        }
        profile.overrides.insert(profile.overrides.end(), state.overrides.begin(), state.overrides.end());
        profile.unresolved.insert(profile.unresolved.end(), state.unresolved.begin(), state.unresolved.end());
        m_adapter->GetUser().SetProfile(std::move(profile));
        return true;
    }

    const EditorShortcutRegistry& EditorShortcutService::GetRegistry() const
    {
        return m_registry;
    }

    EditorShortcutRegistry& EditorShortcutService::GetRegistry()
    {
        return m_registry;
    }

    bool EditorShortcutService::AreInputContextsMutuallyExclusive(Input::ContextId first, Input::ContextId second) const
    {
        if (!m_adapter) return false;
        std::string a, b;
        if (first == EditorShortcutAdapter::ContextForScope(ShortcutContexts::Global)) a = ShortcutContexts::Global;
        if (second == EditorShortcutAdapter::ContextForScope(ShortcutContexts::Global)) b = ShortcutContexts::Global;
        for (const auto& context : m_contexts)
        {
            const auto id = EditorShortcutAdapter::ContextForScope(context.id);
            if (id == first) a = context.id;
            if (id == second) b = context.id;
        }
        // Owned documents disable the ordinary Global context in the router.
        // Their Save/Undo defaults can therefore share bindings with Global.
        const auto ownsGlobal = [](const std::string& scope)
        {
            return scope == "ui-designer" || scope == "vfx-editor" || scope == "vfx-library" ||
                scope == "animation-workbench" || scope == "input-editor" || scope == "node-graph" || scope == "node-graph-clipboard";
        };
        if ((a == ShortcutContexts::Global && ownsGlobal(b)) || (b == ShortcutContexts::Global && ownsGlobal(a))) return true;
        return AreContextsMutuallyExclusive(a, b);
    }

    bool EditorShortcutService::AreContextsMutuallyExclusive(
        const ShortcutContextId& p_first,
        const ShortcutContextId& p_second) const
    {
        if (p_first == p_second)
            return false;
        if ((p_first == ShortcutContexts::SceneViewFlyMode && p_second == ShortcutContexts::SceneView) ||
            (p_second == ShortcutContexts::SceneViewFlyMode && p_first == ShortcutContexts::SceneView)) return true;
        if (p_first == ShortcutContexts::Global || p_second == ShortcutContexts::Global)
            return false;

        const ShortcutContext* first = nullptr;
        const ShortcutContext* second = nullptr;
        for (const auto& context : m_contexts)
        {
            if (context.id == p_first)
                first = &context;
            if (context.id == p_second)
                second = &context;
        }

        return first != nullptr &&
            second != nullptr &&
            !first->exclusiveGroup.empty() &&
            first->exclusiveGroup == second->exclusiveGroup;
    }

    namespace
    {
        constexpr const char* kLastProfileKey = "ShortcutManagement_LastUsedShortcutProfileId";
        std::string Trimmed(const std::string& value)
        {
            const auto isSpace = [](unsigned char ch) { return std::isspace(ch) != 0; };
            const auto begin = std::find_if_not(value.begin(), value.end(), isSpace);
            const auto end = std::find_if_not(value.rbegin(), value.rend(), isSpace).base();
            return begin == value.end() ? std::string{} : std::string(begin, end);
        }
        std::string LowerAscii(std::string value)
        {
            std::transform(value.begin(), value.end(), value.begin(),
                [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            return value;
        }
    }

    bool EditorShortcutService::IsValidProfileId(const std::string& id, std::string* reason)
    {
        const std::string trimmed = Trimmed(id);
        auto fail = [&](const char* message) { if (reason) *reason = message; return false; };
        if (trimmed.empty())
            return fail("Profile name is empty.");
        if (trimmed.size() > 127)
            return fail("Profile name is too long (127 characters maximum).");
        if (trimmed != id)
            return fail("Profile name must not have leading or trailing spaces.");
        if (LowerAscii(trimmed) == LowerAscii(kDefaultProfileId))
            return fail("\"Default\" is a reserved profile name.");
        constexpr const char* illegal = "\\/:*?\"<>|%#^_`";
        if (trimmed.find_first_of(illegal) != std::string::npos)
            return fail("Profile name contains an illegal character.");
        return true;
    }

    std::filesystem::path EditorShortcutService::ProfileModeDirectory() const
    {
        std::string mode = EditorPrefs::Instance().GetString("ShortcutManagement_ModeId", "default");
        const bool valid = !mode.empty() && std::all_of(mode.begin(), mode.end(), [](unsigned char ch) {
            return std::isalnum(ch) != 0 || ch == '-' || ch == '_';
        });
        if (!valid)
            mode = "default";
        return EditorPrefs::StateDirectory() / "shortcuts" / mode;
    }

    std::filesystem::path EditorShortcutService::ProfileFilePathFor(const std::string& id) const
    {
        return ProfileModeDirectory() / (id + ".shortcut");
    }

    bool EditorShortcutService::WriteProfileFile(const std::filesystem::path& path, const Input::InputProfile& profile,
        const std::string& parentId, const std::string& id) const
    {
        std::error_code ec;
        if (path.has_parent_path())
            std::filesystem::create_directories(path.parent_path(), ec);
        if (ec)
            return false;
        std::string parseError;
        const Json inner = Json::parse(NLS::Core::SerializeInputProfile(profile), parseError);
        if (!parseError.empty())
            return false;
        const Json root = Json::object{{"version", 2}, {"id", id.empty() ? path.stem().string() : id},
            {"parentId", parentId == kDefaultProfileId ? std::string{} : parentId}, {"profile", inner}};
        const auto tempPath = path.string() + ".tmp";
        {
            std::ofstream file(tempPath, std::ios::trunc);
            if (!file.is_open())
                return false;
            file << root.dump();
            if (!file.good())
                return false;
        }
        std::filesystem::rename(tempPath, path, ec);
        if (ec)
        {
            std::filesystem::remove(path, ec);
            ec.clear();
            std::filesystem::rename(tempPath, path, ec);
        }
        return !ec;
    }

    bool EditorShortcutService::ReadProfileFile(const std::filesystem::path& path, Input::InputProfile& profile,
        std::string& parentId) const
    {
        parentId.clear();
        std::ifstream file(path);
        if (!file.is_open())
            return false;
        const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        std::string error;
        const Json root = Json::parse(content, error);
        if (error.empty() && root.is_object() && root["profile"].is_object())
        {
            std::vector<std::string> diagnostics;
            if (!NLS::Core::ParseInputProfile(root["profile"].dump(), profile, diagnostics))
                return false;
            parentId = root["parentId"].string_value();
            if (parentId == kDefaultProfileId)
                parentId.clear();
            return true;
        }
        return false;
    }

    bool EditorShortcutService::WriteProfileMeta(const std::string& id, const std::string& parentId) const
    {
        // Single-file format: rewrite the profile file with its new parent.
        Input::InputProfile own;
        std::string ignoredParent;
        const auto source = ProfileFilePathFor(id);
        if (std::filesystem::exists(source) && !ReadProfileFile(source, own, ignoredParent))
            return false;
        const auto destination = ProfileModeDirectory() / (id + ".shortcut");
        if (!WriteProfileFile(destination, own, parentId, id))
            return false;
        return true;
    }

    std::string EditorShortcutService::GetProfileParent(const std::string& id) const
    {
        if (id == kDefaultProfileId)
            return {};
        Input::InputProfile ignored;
        std::string parent;
        if (ReadProfileFile(ProfileFilePathFor(id), ignored, parent))
            return parent;
        return {};
    }

    std::vector<std::string> EditorShortcutService::ResolveProfileChain(const std::string& id) const
    {
        std::vector<std::string> reversed;
        std::string current = id;
        std::set<std::string> seen;
        while (!current.empty() && current != kDefaultProfileId && !seen.contains(current))
        {
            seen.insert(current);
            reversed.push_back(current);
            current = GetProfileParent(current);
        }
        std::reverse(reversed.begin(), reversed.end());
        return reversed;
    }

    Input::InputProfile EditorShortcutService::StripInheritedOverrides(const Input::InputProfile& merged) const
    {
        if (!m_hasInheritedProfile)
            return merged;
        const auto keyOf = [](const Input::BindingOverride& item) {
            Input::InputProfile single;
            single.overrides = {item};
            return NLS::Core::SerializeInputProfile(single);
        };
        std::set<std::string> inheritedKeys;
        for (const auto& item : m_inheritedProfile.overrides)
            inheritedKeys.insert(keyOf(item));
        Input::InputProfile own = merged;
        std::erase_if(own.overrides, [&](const Input::BindingOverride& item) { return inheritedKeys.contains(keyOf(item)); });
        std::set<std::string> inheritedUnresolved;
        for (const auto& item : m_inheritedProfile.unresolved)
            inheritedUnresolved.insert(keyOf(item));
        std::erase_if(own.unresolved, [&](const Input::BindingOverride& item) { return inheritedUnresolved.contains(keyOf(item)); });
        return own;
    }

    bool EditorShortcutService::SetProfileParent(const std::string& id, const std::string& parentIdRaw)
    {
        if (id == kDefaultProfileId || !IsValidProfileId(id))
            return false;
        const std::string parentId = parentIdRaw == kDefaultProfileId ? std::string{} : parentIdRaw;
        if (!parentId.empty())
        {
            if (LowerAscii(parentId) == LowerAscii(id))
                return false;
            const auto profiles = ListProfileIds();
            const bool exists = std::any_of(profiles.begin(), profiles.end(),
                [&](const std::string& other) { return LowerAscii(other) == LowerAscii(parentId); });
            if (!exists)
                return false;
            // Reject cycles: walking up from the new parent must not reach id.
            std::string current = parentId;
            std::set<std::string> seen;
            while (!current.empty() && !seen.contains(current))
            {
                if (LowerAscii(current) == LowerAscii(id))
                    return false;
                seen.insert(current);
                current = GetProfileParent(current);
            }
        }
        if (!WriteProfileMeta(id, parentId))
            return false;
        if (GetActiveProfileId() == id)
            return SwitchProfile(id);
        return true;
    }

    void EditorShortcutService::PersistActiveProfileId() const
    {
        EditorPrefs::Instance().SetString(kLastProfileKey, m_activeProfileId);
    }

    std::string EditorShortcutService::GetActiveProfileId() const
    {
        if (!m_activeProfileLoaded)
        {
            m_activeProfileLoaded = true;
            const auto stored = EditorPrefs::Instance().GetString(kLastProfileKey, kDefaultProfileId);
            if (!stored.empty())
                m_activeProfileId = stored;
        }
        return m_activeProfileId;
    }

    bool EditorShortcutService::LoadActiveProfile()
    {
        const std::string id = GetActiveProfileId();
        if (id == kDefaultProfileId)
            return true;
        const auto path = ProfileFilePathFor(id);
        std::error_code ec;
        if (!std::filesystem::exists(path, ec))
            return false;
        return SwitchProfile(id);
    }

    bool EditorShortcutService::SwitchProfile(const std::string& id)
    {
        if (!m_adapter || id.empty())
            return false;
        // Edits persist on every change (ApplyShortcutSlot), so switching only
        // needs to load the target profile's overrides.
        if (id == kDefaultProfileId)
        {
            m_inheritedProfile = Input::InputProfile{};
            m_hasInheritedProfile = false;
            m_adapter->GetUser().SetProfile(Input::InputProfile{});
            m_activeProfileId = id;
            m_activeProfileLoaded = true;
            PersistActiveProfileId();
            return true;
        }
        // Merge the ancestor chain root-first; later profiles win per binding.
        const auto chain = ResolveProfileChain(id);
        Input::InputProfile merged;
        Input::InputProfile inherited;
        for (const auto& chainId : chain)
        {
            Input::InputProfile own;
            std::string ignoredParent;
            if (!ReadProfileFile(ProfileFilePathFor(chainId), own, ignoredParent))
            {
                m_profileDiagnostics.push_back("Could not load shortcut profile "" + chainId + "" in the chain of "" + id + "".");
                continue;
            }
            const bool isTarget = chainId == id;
            for (const auto& item : own.overrides)
            {
                StoreOverride(merged, item, false);
                if (!isTarget)
                    StoreOverride(inherited, item, false);
            }
            for (const auto& item : own.unresolved)
            {
                merged.unresolved.push_back(item);
                if (!isTarget)
                    inherited.unresolved.push_back(item);
            }
        }
        m_inheritedProfile = inherited;
        m_hasInheritedProfile = chain.size() > 1;
        m_adapter->GetUser().SetProfile(std::move(merged));
        m_inputProfilePath = ProfileFilePathFor(id);
        m_activeProfileId = id;
        m_activeProfileLoaded = true;
        PersistActiveProfileId();
        return true;
    }

    bool EditorShortcutService::EnsureEditableProfile()
    {
        if (GetActiveProfileId() != kDefaultProfileId)
            return true;
        const auto existing = ListProfileIds();
        std::string candidate = "Default copy";
        for (int n = 1; existing.end() != std::find(existing.begin(), existing.end(), candidate); ++n)
            candidate = "Default copy (" + std::to_string(n) + ")";
        std::string created;
        if (!CreateProfile(candidate, created))
            return false;
        // The current (Default) overrides become the copy's content.
        const auto path = ProfileFilePathFor(created);
        if (!SaveProfile(path))
            return false;
        m_inputProfilePath = path;
        m_activeProfileId = created;
        m_activeProfileLoaded = true;
        PersistActiveProfileId();
        return true;
    }

    bool EditorShortcutService::CreateProfile(const std::string& name, std::string& newId)
    {
        return CreateProfile(name, {}, newId);
    }

    bool EditorShortcutService::CreateProfile(const std::string& name, const std::string& parentIdRaw, std::string& newId)
    {
        if (!IsValidProfileId(name))
            return false;
        const std::string trimmed = Trimmed(name);
        for (const auto& existing : ListProfileIds())
            if (LowerAscii(existing) == LowerAscii(trimmed))
                return false;
        if (!m_adapter && m_inputProfilePath.empty())
        {
            // New profiles are persisted by the editor runtime; in pure
            // service tests there may be no adapter yet, still accept the name.
        }
        const std::string parentId = parentIdRaw == kDefaultProfileId ? std::string{} : parentIdRaw;
        if (!parentId.empty())
        {
            const auto profiles = ListProfileIds();
            const bool parentExists = std::any_of(profiles.begin(), profiles.end(),
                [&](const std::string& other) { return LowerAscii(other) == LowerAscii(parentId); });
            if (!parentExists || LowerAscii(parentId) == LowerAscii(trimmed))
                return false;
        }
        if (!WriteProfileFile(ProfileModeDirectory() / (trimmed + ".shortcut"), Input::InputProfile{}, parentId, trimmed))
            return false;
        newId = trimmed;
        return true;
    }

    bool EditorShortcutService::RenameProfile(const std::string& oldId, const std::string& newIdRaw)
    {
        if (oldId == kDefaultProfileId || !IsValidProfileId(newIdRaw))
            return false;
        const std::string newId = Trimmed(newIdRaw);
        if (LowerAscii(oldId) == LowerAscii(newId))
            return true;
        for (const auto& existing : ListProfileIds())
            if (LowerAscii(existing) == LowerAscii(newId))
                return false;
        {
            Input::InputProfile own;
            std::string parent;
            if (!ReadProfileFile(ProfileFilePathFor(oldId), own, parent))
                return false;
            if (!WriteProfileFile(ProfileModeDirectory() / (newId + ".shortcut"), own, parent, newId))
                return false;
            std::error_code ec;
            std::filesystem::remove(ProfileFilePathFor(oldId), ec);
            for (const auto& other : ListProfileIds())
            {
                if (GetProfileParent(other) == oldId)
                    WriteProfileMeta(other, newId);
            }
        }
        if (GetActiveProfileId() == oldId)
        {
            m_activeProfileId = newId;
            m_inputProfilePath = ProfileFilePathFor(newId);
            PersistActiveProfileId();
        }
        return true;
    }

    bool EditorShortcutService::DeleteProfile(const std::string& id)
    {
        if (id == kDefaultProfileId || GetActiveProfileId() == id)
            return false;
        for (const auto& other : ListProfileIds())
            if (GetProfileParent(other) == id)
                return false;
        std::error_code ec;
        return std::filesystem::remove(ProfileModeDirectory() / (id + ".shortcut"), ec);
    }

    bool EditorShortcutService::ImportProfileFile(const std::filesystem::path& path)
    {
        Input::InputProfile profile;
        std::string parentId;
        if (!ReadProfileFile(path, profile, parentId))
            return false;
        const std::string id = path.stem().string();
        std::string reason;
        if (!IsValidProfileId(id, &reason))
            return false;
        if (!WriteProfileFile(ProfileModeDirectory() / (id + ".shortcut"), profile, parentId, id))
            return false;
        if (!parentId.empty())
        {
            if (!SetProfileParent(id, parentId))
                m_profileDiagnostics.push_back("Imported profile parent \"" + parentId +
                    "\" is not available locally; imported without a parent.");
        }
        return SwitchProfile(id);
    }

    bool EditorShortcutService::ExportProfileFile(const std::filesystem::path& path) const
    {
        if (!m_adapter || GetActiveProfileId() == kDefaultProfileId)
            return false;
        std::error_code ec;
        if (path.has_parent_path())
            std::filesystem::create_directories(path.parent_path(), ec);
        // Export contains only this profile's own deltas,
        // in the single-file wrapper that also carries its parentId.
        auto profile = m_adapter->GetUser().GetProfile();
        if (m_hasInheritedProfile)
            profile = StripInheritedOverrides(profile);
        return WriteProfileFile(path, profile, GetProfileParent(GetActiveProfileId()), GetActiveProfileId());
    }

    std::vector<std::string> EditorShortcutService::ListProfileIds() const
    {
        std::set<std::string> ids;
        const auto collect = [&ids](const std::filesystem::path& directory, const char* extension) {
            std::error_code ec;
            if (!std::filesystem::exists(directory, ec))
                return;
            for (const auto& entry : std::filesystem::directory_iterator(directory, ec))
            {
                if (entry.is_regular_file() && entry.path().extension() == extension)
                    ids.insert(entry.path().stem().string());
            }
        };
        collect(ProfileModeDirectory(), ".shortcut");
        std::vector<std::string> result(ids.begin(), ids.end());
        std::sort(result.begin(), result.end(), [](const std::string& a, const std::string& b) {
            return LowerAscii(a) < LowerAscii(b);
        });
        return result;
    }
}
