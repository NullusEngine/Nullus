#include "InputRecorder.h"
#include <algorithm>

namespace NLS::Input
{
struct InputRecorder::Impl
{
    InputDomain* domain = nullptr;
    InputSystem* system = nullptr;
    std::vector<InputReplayRecord> records;
    size_t limit = 1000000;
    double clock = 0;
    bool armed = false, recording = false, failed = false;
    const char* error = "";
};
InputRecorder::InputRecorder() : m_impl(std::make_unique<Impl>()) {}
InputRecorder::~InputRecorder() { Stop(); }
bool InputRecorder::IsRecording() const { return m_impl->recording; }
bool InputRecorder::IsArmed() const { return m_impl->armed; }
bool InputRecorder::HasFailed() const { return m_impl->failed; }
std::string_view InputRecorder::GetError() const { return m_impl->error; }
std::span<const InputReplayRecord> InputRecorder::GetRecords() const { return m_impl->records; }
bool InputRecorder::Start(InputDomain& domain, size_t maximumRecords)
{
    Stop(); auto& p = *m_impl;
    if (!maximumRecords || (domain.m_system.m_recorder && domain.m_system.m_recorder != this))
    { p.error = "Another recording is active, or the record limit is zero"; return false; }
    p.records.clear(); p.limit = maximumRecords; p.failed = false; p.error = ""; p.clock = 0;
    p.records.reserve((std::min)(maximumRecords, size_t{4096}));
    p.domain = &domain; p.system = &domain.m_system; p.armed = true;
    domain.m_recorder = this; p.system->m_recorder = this;
    return true;
}
void InputRecorder::Record(InputReplayRecord record)
{
    auto& p = *m_impl; if (!p.recording) return;
    if (record.operation == ReplayOperation::AdvanceTime)
    { record.time = (std::max)(p.clock, record.time); p.clock = record.time; }
    else if (record.operation != ReplayOperation::UpdateUser && record.operation != ReplayOperation::FixedTick)
    {
        const double time = (std::max)(record.time, p.system ? p.system->m_lastTimestamp : p.clock);
        if (time > p.clock)
        { InputReplayRecord advance; advance.operation = ReplayOperation::AdvanceTime; advance.time = time; Record(advance); if (!p.recording) return; }
    }
    if (p.records.size() >= p.limit)
    { p.failed = true; p.error = "Recording limit exceeded; the journal is incomplete"; Stop(); return; }
    try { p.records.push_back(std::move(record)); }
    catch (...) { p.failed = true; p.error = "Cannot grow input recording; the journal is incomplete"; Stop(); }
}
void InputRecorder::BeginUpdate(double realTime)
{
    auto& p = *m_impl; if (!p.armed) return;
    p.armed = false; p.recording = true;
    auto* system = p.system; auto* domain = p.domain;
    const auto time = (std::max)(realTime, system->m_lastTimestamp);
    InputReplayRecord advance; advance.operation = ReplayOperation::AdvanceTime; advance.time = time; Record(advance);
    InputReplayRecord begin; begin.operation = ReplayOperation::BeginDomain; begin.object = domain->m_nextTick; begin.sequence = system->GetFrameIndex(); Record(begin);
    for (const auto& window : system->GetWindows()) if (window.registered) RecordWindow(window.id, true);
    for (const auto& device : system->GetDevices())
    {
        if (!device.connected) continue;
        if (device.id != system->GetKeyboard() && device.id != system->GetMouse())
        { InputReplayRecord add; add.operation = ReplayOperation::AddDevice; add.object = device.id.value; add.device = device.descriptor; Record(std::move(add)); }
        InputEvent seed; seed.device = device.id; seed.timestamp = time; seed.flags = InputEventFlags::Resynchronize;
        const bool aggregate = device.id == system->GetKeyboard() || device.id == system->GetMouse();
        const auto direct = system->GetDirectButtons(device.descriptor.kind);
        for (uint16_t i = 0; i < device.buttons.size(); ++i) if (aggregate ? direct[i] : device.buttons[i])
        {
            seed.type = InputEventType::ButtonDown; seed.control = i; seed.scanCode = 0; seed.logicalKey = 0;
            const auto& identities = aggregate ? device.directKeyIdentities : device.keyIdentities;
            const auto key = std::find_if(identities.begin(), identities.end(), [i](const auto& value) { return value.control == i; });
            if (key != identities.end()) { seed.scanCode = static_cast<int32_t>(key->scanCode); seed.logicalKey = key->logicalKey; }
            RecordEvent(seed);
        }
        for (uint16_t i = 0; i < device.axes.size(); ++i) if (device.axes[i] != 0)
        { seed.type = InputEventType::Axis; seed.control = i; seed.x = device.axes[i]; RecordEvent(seed); }
        if (device.hasPointerPosition)
        {
            seed.type = InputEventType::PointerMove; seed.x = device.position.x; seed.y = device.position.y;
            seed.screenX = device.screenPosition.x; seed.screenY = device.screenPosition.y;
            seed.flags = static_cast<InputEventFlags>(static_cast<uint8_t>(InputEventFlags::Resynchronize) |
                (device.hasScreenPosition ? static_cast<uint8_t>(InputEventFlags::ScreenPosition) : 0)); RecordEvent(seed);
        }
    }
    if (system->m_pumpFinished) { InputReplayRecord pump; pump.operation = ReplayOperation::FinishEventPump; Record(pump); }
    // Attach only after the initial topology and current control states exist.
    if (p.domain) for (const auto& user : p.domain->GetUsers()) AttachUser(*user);
}
void InputRecorder::AttachUser(InputUser& user)
{
    if (!IsRecording()) return;
    user.m_recorder = this;
    user.BeginRecordingEpoch(*this);
}
void InputRecorder::BeginUserUpdate(InputUser& user, double time)
{
    if (m_impl->domain && std::any_of(m_impl->domain->GetUsers().begin(), m_impl->domain->GetUsers().end(),
        [&](const auto& candidate) { return candidate.get() == &user; })) BeginUpdate(time);
}
void InputRecorder::DetachUser(InputUser& user)
{
    InputReplayRecord record; record.operation = ReplayOperation::RemoveUser; record.user = user.GetId(); Record(record);
    if (user.m_recorder == this) user.m_recorder = nullptr;
}
void InputRecorder::RecordEvent(const InputEvent& event)
{
    if (!IsRecording()) return;
    InputReplayRecord record; record.sequence = event.sequence;
    record.time = event.timestamp >= 0 ? event.timestamp : 0;
    if (event.type == InputEventType::DeviceAdded)
    {
        record.operation = ReplayOperation::AddDevice; record.object = event.device.value;
        const auto* device = m_impl->system->FindDevice(event.device); if (!device) return;
        record.device = device->descriptor;
    }
    else { record.operation = ReplayOperation::Event; record.event = event; }
    Record(std::move(record));
}
void InputRecorder::RecordWindow(WindowId id, bool added)
{
    if (!IsRecording()) return;
    InputReplayRecord record; record.operation = added ? ReplayOperation::AddWindow : ReplayOperation::RemoveWindow; record.object = id.value;
    if (added) { const auto* window = m_impl->system->GetWindowState(id); if (!window) return; record.enabled = window->focused; }
    Record(record);
}
void InputRecorder::Stop()
{
    auto& p = *m_impl;
    if (p.recording && !p.failed)
    { InputReplayRecord end; end.operation = ReplayOperation::StopDomain; Record(end); }
    p.armed = p.recording = false;
    if (p.domain)
    {
        for (const auto& user : p.domain->GetUsers()) if (user->m_recorder == this) user->m_recorder = nullptr;
        if (p.domain->m_recorder == this) p.domain->m_recorder = nullptr;
    }
    if (p.system && p.system->m_recorder == this) p.system->m_recorder = nullptr;
    p.domain = nullptr; p.system = nullptr;
}
void InputRecorder::DomainDestroyed() { Stop(); }
void InputRecorder::SystemDestroyed()
{ m_impl->failed = true; m_impl->error = "Input host destroyed before its recording domain"; Stop(); }
}
