#pragma once
#include "InputReplay.h"

namespace NLS::Input
{
// One optional recording per host. Arming starts at the next Domain.Update
// boundary with a fresh input epoch, leaving physical device state intact.
class NLS_INPUT_API InputRecorder final
{
public:
    InputRecorder();
    ~InputRecorder();
    InputRecorder(const InputRecorder&) = delete;
    InputRecorder& operator=(const InputRecorder&) = delete;
    bool Start(InputDomain& domain, size_t maximumRecords = 1000000);
    void Stop();
    bool IsRecording() const;
    bool IsArmed() const;
    bool HasFailed() const;
    std::string_view GetError() const;
    std::span<const InputReplayRecord> GetRecords() const;
private:
    friend class InputSystem;
    friend class InputDomain;
    friend class InputUser;
    void BeginUpdate(double realTime);
    void BeginUserUpdate(InputUser& user, double realTime);
    void Record(InputReplayRecord record);
    void RecordEvent(const InputEvent& event);
    void RecordWindow(WindowId id, bool added);
    void AttachUser(InputUser& user);
    void DetachUser(InputUser& user);
    void DomainDestroyed();
    void SystemDestroyed();
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
}
