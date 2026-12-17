#if defined(__linux__)
#include "PhysicalInputCommon.h"
#include <linux/input.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <tuple>

namespace NLS::Windowing
{
namespace
{
constexpr size_t WordBits = sizeof(unsigned long) * 8;
template<size_t N> bool Bit(const std::array<unsigned long,N>& bits, unsigned code)
{ return code / WordBits < N && ((bits[code / WordBits] >> (code % WordBits)) & 1ul) != 0; }
}
struct PhysicalInputDevices::Impl : PhysicalState
{
    struct Entry
    {
        int fd = -1; std::string path; Input::DeviceId id; Input::DeviceKind kind{};
        std::array<unsigned long,(KEY_MAX + WordBits) / WordBits> ignored{};
        bool dropping = false; double wheelX = 0, wheelY = 0, highX = 0, highY = 0; bool haveHighX = false, haveHighY = false;
    };
    struct Packet { Entry* entry; input_event event; uint64_t order; };
    std::vector<std::unique_ptr<Entry>> entries;
    std::vector<std::string> paths;
    std::vector<Packet> pending;
    std::chrono::steady_clock::time_point nextScan{};
    bool requested = false;
    uint64_t order = 0;
    Impl(Input::InputSystem& input, WindowQuery query, EventSink output)
        : PhysicalState(input, std::move(query), std::move(output), Input::InputEventSource::LinuxEvdev) { pending.reserve(512); }
    void Close()
    {
        for (const auto& entry : entries) close(entry->fd);
        entries.clear(); paths.clear(); Clear();
    }
    void Scan()
    {
        const auto now = std::chrono::steady_clock::now(); if (!requested || now < nextScan) return;
        nextScan = now + std::chrono::seconds(1);
        std::vector<std::string> discovered; std::error_code error;
        for (std::filesystem::directory_iterator it("/dev/input", error), end; !error && it != end; it.increment(error))
        {
            const auto name = it->path().filename().string();
            if (name.starts_with("event") && name.size() > 5 && std::all_of(name.begin()+5, name.end(), [](char c){return c >= '0' && c <= '9';}))
                discovered.push_back(it->path().string());
        }
        std::sort(discovered.begin(), discovered.end());
        if (discovered == paths && (status.keyboard || status.mouse)) return;
        for (size_t i = 0; i < entries.size();)
        {
            if (std::find(discovered.begin(), discovered.end(), entries[i]->path) != discovered.end()) { ++i; continue; }
            Remove(uintptr_t(entries[i]->fd)); close(entries[i]->fd); entries.erase(entries.begin()+i);
        }
        bool denied = bool(error);
        for (const auto& path : discovered)
        {
            if (std::any_of(entries.begin(), entries.end(), [&](const auto& entry){return entry->path == path;})) continue;
            int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) { denied = true; continue; }
            std::array<unsigned long,(EV_MAX + WordBits) / WordBits> events{};
            std::array<unsigned long,(KEY_MAX + WordBits) / WordBits> keys{};
            std::array<unsigned long,(REL_MAX + WordBits) / WordBits> relative{};
            ioctl(fd, EVIOCGBIT(0, sizeof(events)), events.data());
            ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys.data());
            ioctl(fd, EVIOCGBIT(EV_REL, sizeof(relative)), relative.data());
            const bool keyboard = Bit(events, EV_KEY) && (Bit(keys, KEY_A) || Bit(keys, KEY_KPENTER) || Bit(keys, KEY_LEFTCTRL));
            const bool mouse = Bit(events, EV_REL) && Bit(relative, REL_X) && Bit(relative, REL_Y) && Bit(keys, BTN_LEFT);
            if (!keyboard && !mouse) { close(fd); continue; }
            auto entry = std::make_unique<Entry>(); entry->fd = fd; entry->path = path;
            entry->kind = keyboard ? Input::DeviceKind::Keyboard : Input::DeviceKind::Mouse;
            std::array<char,256> name{}, physical{}, unique{}; input_id identity{};
            ioctl(fd, EVIOCGNAME(name.size()), name.data()); ioctl(fd, EVIOCGPHYS(physical.size()), physical.data());
            ioctl(fd, EVIOCGUNIQ(unique.size()), unique.data()); ioctl(fd, EVIOCGID, &identity);
            const auto guid = "evdev:" + std::to_string(identity.vendor) + ":" + std::to_string(identity.product) + ":" +
                std::string(physical.data()) + ":" + std::string(unique.data()) + (physical[0] || unique[0] ? "" : ":" + path);
            entry->id = Add(uintptr_t(fd), entry->kind, name[0] ? name.data() : keyboard ? "Physical Keyboard" : "Physical Mouse", guid);
            ioctl(fd, EVIOCGKEY(sizeof(entry->ignored)), entry->ignored.data()); // Require neutral on acquisition.
            entries.push_back(std::move(entry));
        }
        paths = std::move(discovered);
        if (denied)
        {
            // A partial raw collection would duplicate readable devices through
            // the legacy aggregate while silently omitting the others.
            Close(); status.diagnostic = "evdev device access is unavailable; using window aggregate input"; return;
        }
        const bool keyboard = std::any_of(entries.begin(), entries.end(), [](const auto& entry){return entry->kind == Input::DeviceKind::Keyboard;});
        const bool mouse = std::any_of(entries.begin(), entries.end(), [](const auto& entry){return entry->kind == Input::DeviceKind::Mouse;});
        if (keyboard != status.keyboard) Reset(Input::DeviceKind::Keyboard);
        if (mouse != status.mouse) Reset(Input::DeviceKind::Mouse);
        status.keyboard = keyboard; status.mouse = mouse;
        status.diagnostic = keyboard || mouse ? "" : "No evdev keyboard or relative mouse is available";
    }
    void Process(Entry& entry, const input_event& event)
    {
        if (event.type == EV_SYN && event.code == SYN_DROPPED)
        {
            Input::InputEvent reset; reset.device = entry.id; reset.type = Input::InputEventType::DeviceReset; reset.source = source; system.SubmitEvent(reset);
            entry.dropping = true; status.diagnostic = "evdev queue overflow: device canceled and waiting for neutral"; return;
        }
        if (entry.dropping)
        {
            if (event.type == EV_SYN && event.code == SYN_REPORT)
            { ioctl(entry.fd, EVIOCGKEY(sizeof(entry.ignored)), entry.ignored.data()); entry.dropping = false; }
            return;
        }
        if (event.type == EV_KEY && event.code <= KEY_MAX)
        {
            if (Bit(entry.ignored, event.code))
            {
                if (!event.value) entry.ignored[event.code / WordBits] &= ~(1ul << (event.code % WordBits));
                return;
            }
            if (entry.kind == Input::DeviceKind::Keyboard)
            {
                // The +8 offset an X11 windowing library applied to evdev codes came from its own
                // scan-code normalisation. The engine no longer goes through that library on Linux, so the
                // table is indexed by the raw evdev code the kernel reports.
                const unsigned scan = event.code;
                if (scan < scanKeys.size() && scanKeys[scan] >= 0) Button(entry.id, uint16_t(scanKeys[scan]), event.value != 0, int(scan));
            }
            else if (event.code >= BTN_LEFT && event.code <= BTN_TASK) Button(entry.id, uint16_t(event.code - BTN_LEFT), event.value != 0);
        }
        if (entry.kind == Input::DeviceKind::Mouse && event.type == EV_REL)
        {
            if (event.code == REL_X) Motion(entry.id, Input::InputEventType::PointerDelta, event.value, 0);
            else if (event.code == REL_Y) Motion(entry.id, Input::InputEventType::PointerDelta, 0, event.value);
            else if (event.code == REL_WHEEL) entry.wheelY += event.value;
            else if (event.code == REL_HWHEEL) entry.wheelX += event.value;
#ifdef REL_WHEEL_HI_RES
            else if (event.code == REL_WHEEL_HI_RES) { entry.haveHighY = true; entry.highY += double(event.value) / 120; }
            else if (event.code == REL_HWHEEL_HI_RES) { entry.haveHighX = true; entry.highX += double(event.value) / 120; }
#endif
        }
        if (event.type == EV_SYN && event.code == SYN_REPORT)
        {
            Motion(entry.id, Input::InputEventType::Wheel, entry.haveHighX ? entry.highX : entry.wheelX, entry.haveHighY ? entry.highY : entry.wheelY);
            entry.wheelX = entry.wheelY = entry.highX = entry.highY = 0; entry.haveHighX = entry.haveHighY = false;
        }
    }
};
PhysicalInputDevices::PhysicalInputDevices(Input::InputSystem& system, WindowQuery query, EventSink sink)
    : m_impl(std::make_unique<Impl>(system, std::move(query), std::move(sink))) {}
PhysicalInputDevices::~PhysicalInputDevices() { Stop(); }
const PhysicalInputStatus& PhysicalInputDevices::GetStatus() const { return m_impl->status; }
bool PhysicalInputDevices::Start(uintptr_t mainWindow)
{
    auto& p = *m_impl;
    // A native window is required for the pointer/window queries this backend performs. There is no
    // "no platform" state to check any more: the engine's X11 backend owns the window, so the only
    // question is whether a window handle was provided at all.
    if (!mainWindow) { p.status.diagnostic = "A native window is required"; return false; }
    p.requested = true; p.nextScan = {}; p.Scan(); return p.status.keyboard || p.status.mouse;
}
void PhysicalInputDevices::Stop() { m_impl->requested = false; m_impl->Close(); }
void PhysicalInputDevices::PreparePoll() { m_impl->Scan(); }
void PhysicalInputDevices::Poll()
{
    auto& p = *m_impl; p.pending.clear(); std::vector<int> removed;
    for (const auto& entry : p.entries)
    {
        input_event events[64]; ssize_t bytes;
        while ((bytes = read(entry->fd, events, sizeof(events))) > 0)
            for (size_t i = 0; i < size_t(bytes) / sizeof(input_event); ++i) p.pending.push_back({entry.get(), events[i], ++p.order});
        if (!bytes || (bytes < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) removed.push_back(entry->fd);
    }
    std::sort(p.pending.begin(), p.pending.end(), [](const auto& a, const auto& b)
    { return std::tie(a.event.time.tv_sec,a.event.time.tv_usec,a.order) < std::tie(b.event.time.tv_sec,b.event.time.tv_usec,b.order); });
    for (const auto& packet : p.pending) p.Process(*packet.entry, packet.event);
    for (auto fd : removed)
    {
        p.Remove(uintptr_t(fd)); close(fd);
        std::erase_if(p.entries, [fd](const auto& entry){return entry->fd == fd;}); p.paths.clear(); p.nextScan = {};
    }
}
}
#endif
