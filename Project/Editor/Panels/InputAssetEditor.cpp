#include "InputAssetEditor.h"
#include "Panels/EditorPanelPrimitives.h"
#include "Shortcuts/EditorShortcutService.h"
#include "Shortcuts/EditorCommandInvocation.h"
#include "Inputs/InputCodeGenerator.h"
#include "Core/EditorActions.h"
#include <Core/Inputs/InputSerialization.h>
#include <Core/Inputs/InputReplaySerialization.h>
#include <Windowing/Inputs/InputManager.h>
#include <Scripting/RuntimePlaySession.h>
#include <Input/InputDomain.h>
#include <ServiceLocator.h>
#include "Inspector/InspectorValueField.h"
#include <UI/Controls/Button.h>
#include <UI/Controls/Label.h>
#include <UI/Controls/ScrollView.h>
#include <UI/Controls/TextField.h>
#include <UI/Core/IdentityScope.h>
#include <algorithm>
#include <array>

namespace NLS::Editor
{
InputAssetEditor::InputAssetEditor(const std::string& title, bool opened)
    : UI::Panel({.name = title, .identity = "input-editor", .dock = UI::EPanelDock::Center, .opened = opened})
{
}

bool InputAssetEditor::OpenDocument(const std::filesystem::path& path)
{
    Open(); Focus();
    if (m_dirty && path != m_path) { m_diagnostics = {"Save the current input asset before opening another."}; return false; }
    Input::InputDefinition candidate; m_diagnostics.clear();
    if (!NLS::Core::LoadInputDefinition(path, candidate, m_diagnostics)) return false;
    m_definition = std::move(candidate); m_path = path; m_dirty = false; ++m_revision; return true;
}
bool InputAssetEditor::Save()
{
    m_diagnostics.clear();
    if (m_path.empty() || !Input::CompiledInput::Compile(m_definition, m_diagnostics)) return false;
    std::string error;
    if (!NLS::Core::SaveInputDefinition(m_path, m_definition, error)) { m_diagnostics.push_back(error); return false; }
    auto generated = m_path; generated += ".g.cs";
    if (std::filesystem::exists(generated) && !WriteInputCSharp(m_path, m_definition, error))
    { m_diagnostics.push_back(error); return false; }
    m_dirty = false; ++m_revision; return true;
}
std::span<const Input::InputReplayRecord> InputAssetEditor::Recording() const
{ return m_useLoadedReplay ? std::span<const Input::InputReplayRecord>(m_loadedReplay) : m_recorder.GetRecords(); }
Input::InputDomain* InputAssetEditor::RecordingDomain() const
{
    if (m_recordSource == 0 && NLS::Core::ServiceLocator::Contains<EditorShortcutService>())
        return NLS::Core::ServiceLocator::Get<EditorShortcutService>().GetInputDomain();
    if (m_recordSource == 1 && NLS::Core::ServiceLocator::Contains<Input::InputDomain>())
        return &NLS::Core::ServiceLocator::Get<Input::InputDomain>();
    if (m_recordSource == 2 && NLS::Core::ServiceLocator::Contains<EditorActions>())
        if (auto* ui = NLS::Core::ServiceLocator::Get<EditorActions>().GetRuntimePlaySession().GetUIInput()) return &ui->GetDomain();
    return nullptr;
}
bool InputAssetEditor::StartRecording(Input::InputDomain& domain)
{
    m_replayDiagnostics.clear();
    if (!m_recorder.Start(domain)) { m_replayDiagnostics.emplace_back(m_recorder.GetError()); return false; }
    m_useLoadedReplay = false; m_loadedReplay.clear(); m_replaySnapshots.clear();
    m_replayBatches = m_replayDynamicEvents = m_replayFixedEvents = 0; return true;
}
bool InputAssetEditor::SaveRecording(const std::filesystem::path& path)
{
    m_replayDiagnostics.clear();
    if (m_recorder.IsRecording() || m_recorder.IsArmed() || (!m_useLoadedReplay && m_recorder.HasFailed()) || Recording().empty())
    { m_replayDiagnostics.emplace_back("Stop a complete recording before saving."); return false; }
    std::string error;
    if (!NLS::Core::SaveInputReplay(path, Recording(), error)) { m_replayDiagnostics.push_back(error); return false; }
    return true;
}
bool InputAssetEditor::LoadRecording(const std::filesystem::path& path)
{
    m_replayDiagnostics.clear();
    if (m_recorder.IsRecording() || m_recorder.IsArmed()) { m_replayDiagnostics.emplace_back("Stop recording before loading a file."); return false; }
    std::vector<Input::InputReplayRecord> candidate;
    if (!NLS::Core::LoadInputReplay(path, candidate, m_replayDiagnostics)) return false;
    MarkContentDirty();
    m_loadedReplay = std::move(candidate); m_useLoadedReplay = true; m_replaySnapshots.clear();
    m_replayBatches = m_replayDynamicEvents = m_replayFixedEvents = 0; return true;
}
bool InputAssetEditor::ReplayRecording()
{
    MarkContentDirty();
    m_replayDiagnostics.clear(); m_replaySnapshots.clear(); m_replayBatches = m_replayDynamicEvents = m_replayFixedEvents = 0;
    if (m_recorder.IsRecording() || m_recorder.IsArmed() || Recording().empty())
    { m_replayDiagnostics.emplace_back("Stop or load a recording before replaying."); return false; }
    const bool success = VisitInputReplay(Recording(), [this](const auto& batch)
    {
        ++m_replayBatches;
        (batch.mode == Input::UpdateMode::Fixed ? m_replayFixedEvents : m_replayDynamicEvents) += batch.frame.events.size();
        auto found = std::find_if(m_replaySnapshots.begin(), m_replaySnapshots.end(), [&](const auto& old) { return old.user == batch.user && old.mode == batch.mode; });
        if (found != m_replaySnapshots.end()) *found = batch;
        else if (m_replaySnapshots.size() < 64) m_replaySnapshots.push_back(batch);
    }, m_replayDiagnostics);
    if (!success) m_replaySnapshots.clear();
    return success;
}
void InputAssetEditor::PrepareContent()
{
    ObserveContent(m_currentTab, m_revision, m_diagnostics);
    if (m_currentTab == 1)
    {
        const auto devices = [this](const Input::InputSystem& system)
        {
            ObserveContent(system.GetEvents().size(), system.GetRejectedEventCount());
            for (const auto& device : system.GetDevices())
                ObserveContent(device.id.value, device.descriptor.name, device.connected);
        };
        const auto userState = [this](Input::InputUser& user)
        {
            const auto definition = user.GetDefinition();
            ObserveContent(user.GetId(), user.GetFixedFrame().tick, user.GetProfileRevision(), definition.get());
            if (!definition)
                return;
            for (const auto& context : definition->GetDefinition().contexts)
                ObserveContent(user.IsContextEnabled(context.id));
            for (const auto& action : definition->GetDefinition().actions)
            {
                const auto state = user.GetActionState(user.FindAction(action.id));
                ObserveContent(state.value.vector.x, state.value.vector.y, state.value.vector.z, state.pressed, state.released);
            }
            for (const auto& event : user.GetActionEvents())
                ObserveContent(event.sequence);
        };
        if (NLS::Core::ServiceLocator::Contains<Windowing::InputManager>())
        {
            auto& manager = NLS_SERVICE(Windowing::InputManager);
            auto& backend = manager.GetPlatformBackend();
            ObserveContent(backend.ArePhysicalDevicesEnabled(), backend.GetPhysicalInputStatus().diagnostic);
            devices(manager.GetInputSystem());
        }
        if (NLS::Core::ServiceLocator::Contains<EditorShortcutService>())
            if (auto* user = NLS_SERVICE(EditorShortcutService).GetInputUser())
                userState(*user);
        if (NLS::Core::ServiceLocator::Contains<Input::InputDomain>())
        {
            auto& domain = NLS_SERVICE(Input::InputDomain);
            for (const auto& user : domain.GetUsers())
                userState(*user);
            devices(domain.GetInputSystem());
        }
    }
    if (m_currentTab == 2)
    {
        ObserveContent(m_recordSource, RecordingDomain(), m_recorder.IsRecording(), m_recorder.IsArmed());
        ObserveContent(m_recorder.HasFailed(), m_recorder.GetError(), Recording().size(), m_replayDiagnostics);
    }
}

std::unique_ptr<UI::UIElement> InputAssetEditor::BuildContent(float width, float height)
{
    UI::IdentityScopeGuard panelIdentity(GetContentIdentity());
    auto root = std::make_unique<UI::UIElement>(UI::UIElementType::Panel, "input-editor");
    constexpr float padding = 4;
    constexpr float rowHeight = 25;
    auto place = [](UI::UIElement& element, float x, float y, float w, float h) {
        UI::UILayoutParams layout;
        layout.mode = UI::UILayoutMode::Absolute;
        layout.offsetMin = {x, y};
        layout.size = {(std::max)(0.0f, w), (std::max)(0.0f, h)};
        layout.clipChildren = true;
        element.SetLayout(layout);
    };
    place(*root, 0, 0, width, height);
    ApplyPanelSurface(*root);
    const auto addButton = [&](UI::UIElement& parent, std::string id, std::string title, std::function<void()> action,
        float x, float y, float w, bool enabled = true, bool selected = false) {
        auto button = std::make_unique<UI::Button>(std::move(id));
        button->SetText(std::move(title));
        button->SetEnabled(enabled);
        button->SetSelected(selected);
        ApplyPanelControl(*button);
        if (enabled) button->AddEventListener(UI::UIEventType::Click, [action = std::move(action)](UI::UIEvent&) { action(); });
        place(*button, x, y, w, rowHeight);
        parent.AddChild(std::move(button));
    };
    constexpr std::array tabs{"Asset", "Debugger", "Recording"};
    for (unsigned index = 0; index < tabs.size(); ++index)
        addButton(*root, tabs[index], tabs[index], [this, index] { m_currentTab = index; },
            padding + index * width / 3.0f, padding, width / 3.0f - 2 * padding, true, m_currentTab == index);

    auto list = std::make_unique<UI::ScrollView>("input-content/" + std::to_string(m_currentTab));
    UI::ScrollViewOptions scroll;
    scroll.region.size = {width, (std::max)(1.0f, height - 34)};
    scroll.region.offset = {0, 34};
    scroll.region.border = false;
    list->Synchronize(scroll);
    float y = padding;
    unsigned labelId = 0;
    const auto row = [&] { y += rowHeight + padding; };
    const auto label = [&](std::string text) {
        auto element = std::make_unique<UI::Label>("input-label/" + std::to_string(labelId++));
        element->SetText(std::move(text));
        place(*element, padding, y, width - 2 * padding, rowHeight);
        list->AddChild(std::move(element));
        row();
    };
    const auto button = [&](std::string id, std::string title, std::function<void()> action, bool enabled = true) {
        addButton(*list, std::move(id), std::move(title), std::move(action), padding, y, width - 2 * padding, enabled);
        row();
    };
    const auto edit = [this, revision = m_revision](auto mutator) {
        return [this, revision, mutator = std::move(mutator)](auto&&... values) {
            if (revision != m_revision) return;
            mutator(std::forward<decltype(values)>(values)...);
            ++m_revision;
            m_dirty = true;
        };
    };
    const auto field = [&]<class T>(const std::string& id, const std::string& title, T value, InspectorPropertyKind kind, auto apply,
        std::initializer_list<const char*> options = {}) {
        auto text = std::make_unique<UI::Label>("label/" + id);
        text->SetText(title);
        place(*text, padding, y, width * 0.41f, rowHeight);
        list->AddChild(std::move(text));
        PropertyNode property;
        property.path = PropertyPath(id);
        property.kind = options.size() ? InspectorPropertyKind::Choice : kind;
        int32_t optionIndex = 0;
        for (const auto* option : options)
        {
            InspectorPropertyChoice choice;
            choice.label = option;
            choice.typedValue = meta::Variant(optionIndex++);
            property.choices.push_back(std::move(choice));
        }
        auto control = BuildInspectorValueField(property, meta::Variant(value), false,
            [apply = std::move(apply)](meta::Variant changed, uint64_t) { apply(changed.GetValue<T>()); });
        place(*control, width * 0.43f, y, width * 0.57f - padding, rowHeight);
        list->AddChild(std::move(control));
        row();
    };
    const auto value = [&]<class T>(const std::string& parent, const char* title, T& current) {
        constexpr auto kind = [] {
            if constexpr (std::is_same_v<T, std::string>) return InspectorPropertyKind::String;
            if constexpr (std::is_same_v<T, bool>) return InspectorPropertyKind::Boolean;
            if constexpr (std::is_same_v<T, float>) return InspectorPropertyKind::Float;
            if constexpr (std::is_same_v<T, double>) return InspectorPropertyKind::Double;
            if constexpr (std::is_same_v<T, Maths::Vector3>) return InspectorPropertyKind::Vector3;
            if constexpr (std::is_unsigned_v<T> && sizeof(T) == 2) return InspectorPropertyKind::UnsignedInteger16;
            if constexpr (std::is_unsigned_v<T>) return InspectorPropertyKind::UnsignedInteger32;
            return InspectorPropertyKind::SignedInteger32;
        }();
        field(parent + '/' + title, title, current, kind, edit([&current](T updated) { current = std::move(updated); }));
    };
    const auto choice = [&]<class Enum>(const std::string& parent, const char* title, Enum& current, std::initializer_list<const char*> options) {
        field(parent + '/' + title, title, static_cast<int32_t>(current), InspectorPropertyKind::Choice,
            edit([&current](int32_t updated) { current = static_cast<Enum>(updated); }), options);
    };
    const auto group = [&](const std::string& id, const std::string& title) {
        const bool open = m_expanded.contains(id);
        button("section/" + id, (open ? "- " : "+ ") + title, [this, id] {
            MarkContentDirty();
            if (m_expanded.erase(id) == 0) m_expanded.insert(id);
        });
        return open;
    };
    const auto interaction = [&](const std::string& id, Input::Interaction& item) {
        choice(id, "Interaction", item.kind, {"Press", "Release", "Hold", "Tap", "Multi Tap", "Repeat"});
        value(id, "Duration", item.duration);
        value(id, "Interval", item.interval);
        field(id + "/count", "Tap count", item.count, InspectorPropertyKind::UnsignedInteger32,
            edit([&item](uint32_t count) { item.count = (std::max)(1u, count); }));
    };
    const auto processors = [&](const std::string& id, std::vector<Input::Processor>& items) {
        if (!group(id + "/processors", "Processors")) return;
        for (size_t index = 0; index < items.size(); ++index)
        {
            const auto key = id + "/processor/" + std::to_string(index);
            auto& item = items[index];
            choice(key, "Kind", item.kind, {"Scale", "Invert", "Deadzone", "Normalize", "Clamp"});
            value(key, "Scale", item.scale);
            value(key, "Minimum", item.minimum);
            value(key, "Maximum", item.maximum);
            button(key + "/remove", "Remove processor", edit([&items, index] {
                items.erase(items.begin() + static_cast<std::ptrdiff_t>(index));
            }));
        }
        button(id + "/processor/add", "Add processor", edit([&items] { items.emplace_back(); }));
    };
    const auto chord = [&](const std::string& id, Input::Chord& item) {
        if (!group(id + "/chord", "Chord")) return;
        value(id, "Match modifiers", item.matchModifiers);
        choice(id, "Match", item.modifierMatch, {"Exact", "Required subset"});
        field(id + "/chord/required", "Required modifiers", static_cast<int32_t>(item.modifiers), InspectorPropertyKind::SignedInteger32,
            edit([&item](int32_t mask) { item.modifiers = static_cast<Input::Modifier>(std::clamp(mask, 0, 31)); }));
        field(id + "/chord/forbidden", "Forbidden modifiers", static_cast<int32_t>(item.forbiddenModifiers), InspectorPropertyKind::SignedInteger32,
            edit([&item](int32_t mask) { item.forbiddenModifiers = static_cast<Input::Modifier>(std::clamp(mask, 0, 31)); }));
    };

    if (m_currentTab == 0 && m_path.empty()) label("Open an .inputactions asset from the Asset Browser.");
    if (m_currentTab == 0 && !m_path.empty())
    {
        UI::IdentityScopeGuard assetRevision(m_revision);
        label(m_path.generic_string() + (m_dirty ? " *" : ""));
        button("save-input", "Save", [this] {
            if (NLS::Core::ServiceLocator::Contains<EditorShortcutService>()) InvokeEditorCommand("input-editor.save", CommandSource::Toolbar, "input-editor");
            else Save();
        });
        button("validate-input", "Validate", [this] { m_diagnostics.clear(); (void)Input::CompiledInput::Compile(m_definition, m_diagnostics); });
        button("generate-csharp", "Generate C# class", [this] {
            std::string error;
            if (Save() && !WriteInputCSharp(m_path, m_definition, error)) m_diagnostics.push_back(error);
        });
        for (auto& action : m_definition.actions)
        {
            const auto id = action.id.ToString();
            if (!group(id, "Action " + action.name)) continue;
            value(id, "Name", action.name);
            choice(id, "Value", action.type, {"Button", "Axis", "Vector2", "Vector3"});
            choice(id, "Nature", action.nature, {"State", "Delta", "Rate"});
            choice(id, "Aggregation", action.aggregation, {"Maximum magnitude", "Sum"});
            value(id, "Press threshold", action.pressThreshold);
            value(id, "Release threshold", action.releaseThreshold);
            processors(id, action.processors);
            chord(id, action.chord);
            interaction(id, action.interaction);
        }
        button("add-action", "Add action", edit([this] {
            Input::ActionDefinition action;
            action.id = Guid::New();
            action.name = "New Action";
            m_expanded.insert(action.id.ToString());
            m_definition.actions.push_back(std::move(action));
        }));
        for (auto& context : m_definition.contexts)
        {
            const auto id = context.id.ToString();
            if (!group(id, "Context " + context.name)) continue;
            value(id, "Name", context.name);
            value(id, "Priority", context.priority);
            choice(id, "Consumption", context.consumption, {"Never", "On Actuated", "On Started", "On Performed"});
            choice(id, "Reactivation", context.reacquire, {"Require release", "Resume immediately"});
            button(id + "/default", m_definition.defaultContext == context.id ? "Default context" : "Set default context",
                edit([this, id = context.id] { m_definition.defaultContext = id; }));
            for (size_t index = 0; index < context.bindings.size(); ++index)
            {
                auto& binding = context.bindings[index];
                const auto key = binding.id.ToString();
                if (!group(key, "Binding " + key)) continue;
                for (const auto& action : m_definition.actions)
                    button(key + '/' + action.id.ToString(), action.name + (binding.action == action.id ? " (assigned)" : ""),
                        edit([&binding, actionId = action.id, nature = action.nature] { binding.action = actionId; binding.nature = nature; }));
                choice(key, "Composite", binding.composite, {"Direct", "Axis", "Vector2", "Vector3"});
                choice(key, "Nature", binding.nature, {"State", "Delta", "Rate"});
                for (size_t partIndex = 0; partIndex < binding.parts.size(); ++partIndex)
                {
                    auto& part = binding.parts[partIndex];
                    const auto partId = key + "/part/" + std::to_string(partIndex);
                    choice(partId, "Device", part.path.device, {"Keyboard", "Mouse", "Gamepad"});
                    choice(partId, "Control", part.path.kind, {"Button", "Axis", "Pointer position", "Pointer delta", "Wheel", "Scan code", "Logical key"});
                    field(partId + "/index", "Control index", part.path.control, InspectorPropertyKind::UnsignedInteger16,
                        edit([&part](uint16_t updated) { part.path.control = (std::min)(updated, uint16_t{511}); }));
                    if (part.path.kind == Input::ControlKind::ScanCode || part.path.kind == Input::ControlKind::LogicalKey)
                        value(partId, "Scan code or Unicode", part.path.code);
                    value(partId, "Contribution", part.contribution.vector);
                    button(partId + "/remove", "Remove control", edit([&binding, partIndex] {
                        binding.parts.erase(binding.parts.begin() + static_cast<std::ptrdiff_t>(partIndex));
                    }));
                }
                button(key + "/part/add", "Add control", edit([&binding] { binding.parts.push_back({{}, {1}}); }));
                processors(key, binding.processors);
                chord(key, binding.chord);
                value(key, "Binding interaction", binding.hasInteraction);
                if (binding.hasInteraction) interaction(key, binding.interaction);
                button(key + "/remove", "Remove binding", edit([&context, index] {
                    context.bindings.erase(context.bindings.begin() + static_cast<std::ptrdiff_t>(index));
                }));
            }
            button(id + "/binding/add", "Add binding", edit([this, &context] {
                if (m_definition.actions.empty()) return;
                Input::BindingDefinition binding;
                binding.id = Guid::New();
                binding.action = m_definition.actions.front().id;
                binding.nature = m_definition.actions.front().nature;
                context.bindings.push_back(std::move(binding));
            }), !m_definition.actions.empty());
        }
        button("add-context", "Add context", edit([this] {
            Input::ContextDefinition context;
            context.id = Guid::New();
            context.name = "New Context";
            m_expanded.insert(context.id.ToString());
            m_definition.contexts.push_back(std::move(context));
        }));
    }
    if (m_currentTab == 1)
    {
        const auto showDevices = [&](const Input::InputSystem& system) {
            for (const auto& device : system.GetDevices())
                label("Device " + std::to_string(device.id.value) + " " + device.descriptor.name +
                    (device.connected ? " (connected)" : " (disconnected)"));
            label("Frame events " + std::to_string(system.GetEvents().size()) + " | Rejected " + std::to_string(system.GetRejectedEventCount()));
        };
        const auto showUser = [&](Input::InputUser& user) {
            const auto definition = user.GetDefinition();
            label("User " + std::to_string(user.GetId()) + " | Fixed tick " + std::to_string(user.GetFixedFrame().tick));
            if (!definition) return;
            for (const auto& context : definition->GetDefinition().contexts)
                label(context.name + (user.IsContextEnabled(context.id) ? " (active)" : " (inactive)"));
            for (const auto& action : definition->GetDefinition().actions)
            {
                const auto state = user.GetActionState(user.FindAction(action.id));
                label(action.name + " " + std::to_string(state.value.vector.x) + ", " + std::to_string(state.value.vector.y) +
                    ", " + std::to_string(state.value.vector.z) + (state.pressed ? " pressed" : state.released ? " released" : ""));
            }
            for (const auto& id : user.GetUnappliedOverrides()) label("Unapplied binding " + id.ToString());
            for (const auto& event : user.GetActionEvents())
                label(std::to_string(event.sequence) + " " + event.action.ToString() + " phase " + std::to_string(unsigned(event.phase)));
        };
        if (NLS::Core::ServiceLocator::Contains<Windowing::InputManager>())
        {
            auto& manager = NLS_SERVICE(Windowing::InputManager);
            auto& backend = manager.GetPlatformBackend();
            button("physical-devices", backend.ArePhysicalDevicesEnabled() ? "Use window input" : "Collect physical keyboards and mice", [&backend] {
                backend.EnablePhysicalDevices(!backend.ArePhysicalDevicesEnabled());
            });
            const auto& status = backend.GetPhysicalInputStatus();
            label(status.diagnostic);
            showDevices(manager.GetInputSystem());
        }
        if (NLS::Core::ServiceLocator::Contains<EditorShortcutService>())
            if (auto* user = NLS_SERVICE(EditorShortcutService).GetInputUser()) showUser(*user);
        if (NLS::Core::ServiceLocator::Contains<Input::InputDomain>())
        {
            auto& domain = NLS_SERVICE(Input::InputDomain);
            for (const auto& user : domain.GetUsers()) showUser(*user);
            showDevices(domain.GetInputSystem());
        }
    }
    if (m_currentTab == 2)
    {
        const bool active = m_recorder.IsRecording() || m_recorder.IsArmed();
        if (!active) field("record-source", "Source", int32_t(m_recordSource), InspectorPropertyKind::Choice,
            [this](int32_t updated) { m_recordSource = updated; }, {"Editor", "Gameplay", "Runtime UI"});
        button("record", "Record", [this] { if (auto* domain = RecordingDomain()) StartRecording(*domain); }, !active && RecordingDomain());
        button("stop", "Stop", [this] { StopRecording(); }, active);
        label(std::to_string(Recording().size()) + " records" + (active ? " (recording)" : ""));
        if (m_recorder.HasFailed()) label(std::string(m_recorder.GetError()));
        if (m_recordingPath.empty())
        {
            std::filesystem::path directory = "UserSettings";
            if (NLS::Core::ServiceLocator::Contains<EditorShortcutService>())
                if (const auto& profile = NLS_SERVICE(EditorShortcutService).GetInputProfilePath(); !profile.empty()) directory = profile.parent_path();
            const auto path = (directory / "input-session.inputreplay").generic_u8string();
            m_recordingPath.assign(reinterpret_cast<const char*>(path.data()), path.size());
        }
        field("recording-path", "Recording file", m_recordingPath, InspectorPropertyKind::String,
            [this](std::string updated) { m_recordingPath = std::move(updated); });
        button("save-recording", "Save recording", [this] { SaveRecording(std::filesystem::u8path(m_recordingPath)); }, !active);
        button("load-recording", "Load recording", [this] { LoadRecording(std::filesystem::u8path(m_recordingPath)); }, !active);
        button("replay-recording", "Replay", [this] { ReplayRecording(); }, !active);
        label("Batches " + std::to_string(m_replayBatches) + " | Dynamic " + std::to_string(m_replayDynamicEvents) +
            " | Fixed " + std::to_string(m_replayFixedEvents));
        for (const auto& batch : m_replaySnapshots)
        {
            const auto key = "snapshot/" + std::to_string(batch.user) + '/' + std::to_string(unsigned(batch.mode));
            if (!group(key, "User " + std::to_string(batch.user) + " | Frame " + std::to_string(batch.inputFrame))) continue;
            for (const auto& event : batch.frame.events)
                label(std::to_string(event.sequence) + " " + event.action.ToString() + " phase " + std::to_string(unsigned(event.phase)));
        }
        for (const auto& diagnostic : m_replayDiagnostics) label(diagnostic);
    }
    for (const auto& diagnostic : m_diagnostics) label(diagnostic);
    list->SetContentExtent({width, y});
    root->AddChild(std::move(list));
    return root;
}
}
