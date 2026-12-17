#include "InputReplay.h"
#include <cmath>
#include <stdexcept>
#include <unordered_map>

namespace NLS::Input
{
class InputReplayAccess
{
public:
    static void Rebinding(InputUser& user, bool acquire, uint64_t sequence) { user.SuspendForRebinding(acquire, sequence); }
};
static bool ReplayInputInternal(std::span<const InputReplayRecord> records,
    std::vector<InputReplayBatch>* result, const std::function<void(const InputReplayBatch&)>& visit, std::vector<std::string>& diagnostics)
{
    double time = 0;
    InputSystem system([&] { return time; });
    std::unique_ptr<InputDomain> domain;
    std::unordered_map<uint64_t, DeviceId> devices{
        {system.GetKeyboard().value, system.GetKeyboard()}, {system.GetMouse().value, system.GetMouse()}};
    std::unordered_map<uint64_t, WindowId> windows;
    std::unordered_map<uint64_t, uint64_t> deviceKeys{
        {system.GetKeyboard().value, system.GetKeyboard().value}, {system.GetMouse().value, system.GetMouse().value}};
    std::unordered_map<uint64_t, uint64_t> windowKeys;
    std::unordered_map<uint64_t, std::shared_ptr<InputUser>> users;
    std::unordered_map<uint64_t, uint64_t> sequences;
    std::unordered_map<uint64_t, uint64_t> collected;
    struct Origin { uint64_t epoch = 0, replayEpoch = 0, sequence = 0, replaySequence = 0; };
    std::unordered_map<uint64_t, Origin> origins;
    std::vector<InputReplayBatch> output;
    uint64_t frameOffset = 0;
    const auto device = [&](uint64_t key) -> DeviceId
    {
        const auto it = devices.find(key);
        if (it == devices.end()) throw std::invalid_argument("Replay references an unknown device");
        return it->second;
    };
    const auto user = [&](uint64_t key) -> InputUser&
    {
        const auto it = users.find(key);
        if (it == users.end()) throw std::invalid_argument("Replay references an unknown user");
        return *it->second;
    };
    const auto remapPath = [&](ControlPath& path)
    {
        if (auto it = devices.find(path.deviceId.value); path.deviceId && it != devices.end()) path.deviceId = it->second;
    };
    const auto remapChord = [&](Chord& chord) { for (auto& path : chord.controls) remapPath(path); };
    const auto collect = [&](UpdateMode mode, uint64_t selectedUser = 0)
    {
        // Preserve user creation order rather than unordered-map iteration order.
        for (const auto& current : domain->GetUsers())
        {
            InputReplayBatch batch; batch.inputFrame = system.GetFrameIndex() + frameOffset; batch.mode = mode;
            for (const auto& [key, value] : users) if (value == current) { batch.user = key; break; }
            if (selectedUser && batch.user != selectedUser) continue;
            if (mode == UpdateMode::Fixed) batch.frame = current->GetFixedFrame();
            else
            {
                batch.frame.epoch = current->GetEpoch();
                for (const auto& event : current->GetActionEvents())
                    if (event.sequence > collected[batch.user]) batch.frame.events.push_back(event);
                if (!batch.frame.events.empty()) collected[batch.user] = batch.frame.events.back().sequence;
                if (auto definition = current->GetDefinition())
                    for (const auto& action : definition->GetDefinition().actions)
                        batch.frame.actions.push_back(current->GetActionState(current->FindAction(action.id)));
            }
            for (auto& event : batch.frame.events)
            {
                if (auto it = sequences.find(event.sourceSequence); it != sequences.end()) event.sourceSequence = it->second;
                if (auto it = deviceKeys.find(event.device.value); it != deviceKeys.end()) event.device = {it->second};
                if (auto it = windowKeys.find(event.window.value); it != windowKeys.end()) event.window = {it->second};
                if (const auto it = origins.find(batch.user); it != origins.end())
                {
                    const auto& origin = it->second;
                    event.epoch = origin.epoch + event.epoch - origin.replayEpoch;
                    event.sequence = origin.sequence + event.sequence - origin.replaySequence;
                }
            }
            if (const auto it = origins.find(batch.user); it != origins.end())
                batch.frame.epoch = it->second.epoch + batch.frame.epoch - it->second.replayEpoch;
            if (visit) visit(batch); else output.push_back(std::move(batch));
        }
    };
    size_t index = 0;
    try
    {
        for (const auto& record : records)
        {
            ++index;
            if (record.operation > ReplayOperation::RebindingSuspension) throw std::invalid_argument("Unknown replay operation");
            switch (record.operation)
            {
            case ReplayOperation::BeginDomain:
                if (domain) throw std::invalid_argument("Replay domain already exists");
                domain = std::make_unique<InputDomain>(system, "Replay");
                if (record.object) domain->InitializeFixedTick(record.object);
                if (record.sequence) frameOffset = record.sequence - system.GetFrameIndex();
                break;
            case ReplayOperation::StopDomain:
                if (!domain) throw std::invalid_argument("Replay domain does not exist");
                domain->Cancel(CancelReason::Stop); domain->DispatchDynamicEvents(); collect(UpdateMode::Dynamic);
                users.clear(); collected.clear(); origins.clear(); domain.reset(); break;
            case ReplayOperation::AddDevice:
                if (!record.object || devices.contains(record.object)) throw std::invalid_argument("Duplicate replay device");
                devices.emplace(record.object, system.RegisterDevice(record.device));
                if (record.sequence) sequences[system.GetLastSequence()] = record.sequence;
                deviceKeys[devices.at(record.object).value] = record.object; break;
            case ReplayOperation::RemoveDevice:
                if (!system.RemoveDevice(device(record.object))) throw std::invalid_argument("Cannot remove replay device");
                devices.erase(record.object); break;
            case ReplayOperation::AddWindow:
                if (!record.object || windows.contains(record.object)) throw std::invalid_argument("Duplicate replay window");
                windows.emplace(record.object, system.RegisterWindow(static_cast<uintptr_t>(record.object), IngressKind::Virtual, record.enabled));
                windowKeys[windows.at(record.object).value] = record.object; break;
            case ReplayOperation::RemoveWindow:
                if (!windows.contains(record.object) || !system.UnregisterWindow(windows.at(record.object))) throw std::invalid_argument("Cannot remove replay window");
                windows.erase(record.object); break;
            case ReplayOperation::Event:
            {
                auto event = record.event;
                if (event.device) event.device = device(event.device.value);
                if (event.window)
                {
                    if (!windows.contains(event.window.value)) throw std::invalid_argument("Replay references an unknown window");
                    event.window = windows.at(event.window.value);
                }
                event.ingress = IngressKind::Virtual;
                if (!system.SubmitEvent(event)) throw std::invalid_argument("Invalid replay device event");
                if (record.event.sequence) sequences[system.GetLastSequence()] = record.event.sequence;
                break;
            }
            case ReplayOperation::Definition:
            {
                if (!domain || !record.user) throw std::invalid_argument("Definition requires a replay user/domain");
                if (!users.contains(record.user)) users.emplace(record.user, domain->CreateUser());
                auto compiled = record.definition;
                if (compiled)
                {
                    auto data = compiled->GetDefinition();
                    for (auto& action : data.actions) remapChord(action.chord);
                    for (auto& context : data.contexts) for (auto& binding : context.bindings)
                    {
                        for (auto& part : binding.parts) remapPath(part.path);
                        remapChord(binding.chord);
                    }
                    compiled = CompiledInput::Compile(std::move(data), diagnostics);
                    if (!compiled) throw std::invalid_argument("Invalid remapped replay definition");
                }
                user(record.user).SetDefinition(std::move(compiled)); break;
            }
            case ReplayOperation::Profile:
            {
                auto profile = record.profile;
                for (auto* entries : {&profile.overrides, &profile.unresolved})
                    for (auto& entry : *entries)
                    {
                        for (auto& part : entry.parts) remapPath(part.path);
                        if (entry.chord) remapChord(*entry.chord);
                    }
                user(record.user).SetProfile(std::move(profile)); break;
            }
            case ReplayOperation::PushContext:
                if (!user(record.user).PushContext(record.context, record.priority)) throw std::invalid_argument("Unknown replay context"); break;
            case ReplayOperation::PopContext:
                if (!user(record.user).PopContext(record.context)) throw std::invalid_argument("Inactive replay context"); break;
            case ReplayOperation::EnableContext:
                if (!user(record.user).EnableContext(record.context)) throw std::invalid_argument("Unknown replay context"); break;
            case ReplayOperation::DisableContext:
                if (!user(record.user).DisableContext(record.context)) throw std::invalid_argument("Unknown replay context"); break;
            case ReplayOperation::PairDevice: user(record.user).PairDevice(device(record.object)); break;
            case ReplayOperation::UnpairDevice: user(record.user).UnpairDevice(device(record.object)); break;
            case ReplayOperation::BlockDevice: user(record.user).SetDeviceBlocked(record.deviceKind, record.enabled); break;
            case ReplayOperation::SuspendUser: user(record.user).SetSuspended(record.enabled, record.reason); break;
            case ReplayOperation::EnableUser: user(record.user).SetEnabled(record.enabled); break;
            case ReplayOperation::CancelUser: user(record.user).Cancel(record.reason, record.reacquire); break;
            case ReplayOperation::SuspendDomain:
                if (!domain) throw std::invalid_argument("Replay domain does not exist");
                domain->SetSuspended(record.enabled, record.reason); break;
            case ReplayOperation::AdvanceTime:
            case ReplayOperation::Update:
                if (!std::isfinite(record.time) || record.time < system.Now()) throw std::invalid_argument("Invalid replay time");
                time = record.time;
                if (record.operation == ReplayOperation::Update)
                {
                    if (!domain) throw std::invalid_argument("Replay domain does not exist");
                    domain->Update(time); collect(UpdateMode::Dynamic);
                }
                break;
            case ReplayOperation::FixedTick:
                if (!domain) throw std::invalid_argument("Replay domain does not exist");
                domain->BeginFixedTick(record.object, record.time); collect(UpdateMode::Fixed); break;
            case ReplayOperation::EndFrame: system.EndFrame(); break;
            case ReplayOperation::FinishEventPump: system.FinishEventPump(); break;
            case ReplayOperation::UpdateUser:
                if (!std::isfinite(record.time) || record.time < 0) throw std::invalid_argument("Invalid replay user time");
                time = (std::max)(time, record.time);
                user(record.user).Update(record.time, false); collect(UpdateMode::Dynamic, record.user); break;
            case ReplayOperation::DispatchDynamic:
                if (!domain) throw std::invalid_argument("Replay domain does not exist");
                if (record.user) user(record.user).DispatchDynamicEvents(); else domain->DispatchDynamicEvents();
                collect(UpdateMode::Dynamic, record.user); break;
            case ReplayOperation::RemoveUser:
                if (!domain || !users.contains(record.user)) throw std::invalid_argument("Unknown removed replay user");
                domain->RemoveUser(user(record.user).GetId()); users.erase(record.user); collected.erase(record.user); origins.erase(record.user); break;
            case ReplayOperation::PrimaryModifier: user(record.user).SetPrimaryModifier(static_cast<Modifier>(record.object)); break;
            case ReplayOperation::FixedBuffer: user(record.user).SetFixedBufferEnabled(record.enabled); break;
            case ReplayOperation::UserEpoch:
                origins[record.user] = {record.object, user(record.user).GetEpoch(), record.sequence, user(record.user).GetLastActionSequence()}; break;
            case ReplayOperation::RebindingSuspension:
            {
                uint64_t through = 0;
                for (const auto& [actual, original] : sequences) if (original <= record.object) through = (std::max)(through, actual);
                InputReplayAccess::Rebinding(user(record.user), record.enabled, through); break;
            }
            }
        }
    }
    catch (const std::exception& error)
    {
        diagnostics.push_back("Replay record " + std::to_string(index) + ": " + error.what()); return false;
    }
    if (result) *result = std::move(output);
    return true;
}
bool ReplayInput(std::span<const InputReplayRecord> records, std::vector<InputReplayBatch>& result, std::vector<std::string>& diagnostics)
{ return ReplayInputInternal(records, &result, {}, diagnostics); }
bool VisitInputReplay(std::span<const InputReplayRecord> records,
    const std::function<void(const InputReplayBatch&)>& visit, std::vector<std::string>& diagnostics)
{
    if (!visit) { diagnostics.emplace_back("A replay visitor is required"); return false; }
    return ReplayInputInternal(records, nullptr, visit, diagnostics);
}
}
