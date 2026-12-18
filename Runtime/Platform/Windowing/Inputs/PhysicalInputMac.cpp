#ifdef __APPLE__
#include "PhysicalInputCommon.h"
#include <IOKit/hid/IOHIDLib.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>

namespace NLS::Windowing
{
namespace
{
// IOHIDCheckAccess takes IOHIDRequestType and returns IOHIDAccessType. Both are stable ABI
// enumerations, but not every SDK header exports their macros, so name the two values used
// here directly.
constexpr IOHIDRequestType kListenEventRequest = static_cast<IOHIDRequestType>(1);
constexpr IOHIDAccessType kAccessGranted = static_cast<IOHIDAccessType>(0);

CFStringRef Mode() { return CFSTR("Nullus.PhysicalInput"); }
std::string Text(CFTypeRef value)
{
    if (!value || CFGetTypeID(value) != CFStringGetTypeID()) return {};
    const auto text = static_cast<CFStringRef>(value);
    const auto size = CFStringGetMaximumSizeForEncoding(CFStringGetLength(text), kCFStringEncodingUTF8) + 1;
    std::string result(static_cast<size_t>(size), '\0');
    if (!CFStringGetCString(text, result.data(), size, kCFStringEncodingUTF8)) return {};
    result.resize(std::char_traits<char>::length(result.c_str())); return result;
}
int64_t Number(CFTypeRef value)
{ int64_t number = 0; if (value && CFGetTypeID(value) == CFNumberGetTypeID()) CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberSInt64Type, &number); return number; }
CFDictionaryRef Match(int usage)
{
    int page = kHIDPage_GenericDesktop;
    auto p = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &page);
    auto u = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &usage);
    const void* keys[]{CFSTR(kIOHIDDeviceUsagePageKey),CFSTR(kIOHIDDeviceUsageKey)};
    const void* values[]{p,u};
    auto result = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFRelease(p); CFRelease(u); return result;
}
}
struct PhysicalInputDevices::Impl : PhysicalState
{
    IOHIDManagerRef manager = nullptr;
    CFRunLoopRef loop = nullptr;
    std::unordered_map<uintptr_t,std::array<bool,Input::ButtonControlCount>> ignored;
    Impl(Input::InputSystem& input, WindowQuery query, EventSink output)
        : PhysicalState(input, std::move(query), std::move(output), Input::InputEventSource::MacHid) {}
    static void Added(void* context, IOReturn result, void*, IOHIDDeviceRef device)
    {
        if (result != kIOReturnSuccess) return;
        auto& p = *static_cast<Impl*>(context);
        const bool keyboard = IOHIDDeviceConformsTo(device,kHIDPage_GenericDesktop,kHIDUsage_GD_Keyboard);
        const bool mouse = IOHIDDeviceConformsTo(device,kHIDPage_GenericDesktop,kHIDUsage_GD_Mouse) ||
            IOHIDDeviceConformsTo(device,kHIDPage_GenericDesktop,kHIDUsage_GD_Pointer);
        if (!keyboard && !mouse) return;
        const auto token = reinterpret_cast<uintptr_t>(device);
        if (p.devices.contains(token)) return;
        const auto guid = "hid:" + std::to_string(Number(IOHIDDeviceGetProperty(device,CFSTR(kIOHIDVendorIDKey)))) + ":" +
            std::to_string(Number(IOHIDDeviceGetProperty(device,CFSTR(kIOHIDProductIDKey)))) + ":" +
            std::to_string(Number(IOHIDDeviceGetProperty(device,CFSTR(kIOHIDLocationIDKey)))) + ":" + Text(IOHIDDeviceGetProperty(device,CFSTR(kIOHIDSerialNumberKey)));
        auto name = Text(IOHIDDeviceGetProperty(device,CFSTR(kIOHIDProductKey)));
        p.Add(token,keyboard ? Input::DeviceKind::Keyboard : Input::DeviceKind::Mouse,
            name.empty() ? keyboard ? "Physical Keyboard" : "Physical Mouse" : name,guid);
        auto& ignored = p.ignored[token];
        if (auto elements = IOHIDDeviceCopyMatchingElements(device,nullptr,kIOHIDOptionsTypeNone))
        {
            for (CFIndex i = 0; i < CFArrayGetCount(elements); ++i)
            {
                auto element = static_cast<IOHIDElementRef>(const_cast<void*>(CFArrayGetValueAtIndex(elements,i)));
                const auto page = IOHIDElementGetUsagePage(element), usage = IOHIDElementGetUsage(element);
                const int key = keyboard && page == kHIDPage_KeyboardOrKeypad ? HidKey(usage) :
                    mouse && page == kHIDPage_Button && usage > 0 && usage <= 8 ? int(usage-1) : -1;
                IOHIDValueRef value = nullptr;
                if (key >= 0 && IOHIDDeviceGetValue(device,element,&value) == kIOReturnSuccess && value && IOHIDValueGetIntegerValue(value)) ignored[size_t(key)] = true;
            }
            CFRelease(elements);
        }
    }
    static void Removed(void* context, IOReturn, void*, IOHIDDeviceRef device)
    {
        auto& p = *static_cast<Impl*>(context); const auto token = reinterpret_cast<uintptr_t>(device);
        p.Remove(token); p.ignored.erase(token);
    }
    static void Value(void* context, IOReturn result, void*, IOHIDValueRef value)
    {
        if (result != kIOReturnSuccess || !value) return;
        auto& p = *static_cast<Impl*>(context); auto element = IOHIDValueGetElement(value);
        auto device = IOHIDElementGetDevice(element); const auto token = reinterpret_cast<uintptr_t>(device);
        const auto found = p.devices.find(token); if (found == p.devices.end()) return;
        const auto* state = p.system.FindDevice(found->second); if (!state || !state->connected) return;
        const auto page = IOHIDElementGetUsagePage(element), usage = IOHIDElementGetUsage(element);
        const auto integer = IOHIDValueGetIntegerValue(value);
        if (state->descriptor.kind == Input::DeviceKind::Keyboard && page == kHIDPage_KeyboardOrKeypad)
        {
            const int key = HidKey(usage); if (key < 0) return;
            if (p.ignored[token][size_t(key)]) { if (!integer) p.ignored[token][size_t(key)] = false; return; }
            // The scan code reported alongside the button is AppKit's virtual keycode, which is the
            // reverse of the same table the Cocoa window backend uses to translate them. A library used to
            // answer this; CocoaKeyMapping answers it natively now.
            p.Button(found->second, uint16_t(key), integer != 0,
                static_cast<int>(NLS::Platform::CocoaKeycodeFromKey(static_cast<int16_t>(key))));
        }
        else if (state->descriptor.kind == Input::DeviceKind::Mouse)
        {
            if (page == kHIDPage_Button && usage > 0 && usage <= 8)
            {
                if (p.ignored[token][usage-1]) { if (!integer) p.ignored[token][usage-1] = false; return; }
                p.Button(found->second,uint16_t(usage-1),integer != 0);
            }
            else if (page == kHIDPage_GenericDesktop && IOHIDElementIsRelative(element))
            {
                if (usage == kHIDUsage_GD_X) p.Motion(found->second,Input::InputEventType::PointerDelta,double(integer),0);
                else if (usage == kHIDUsage_GD_Y) p.Motion(found->second,Input::InputEventType::PointerDelta,0,double(integer));
                else if (usage == kHIDUsage_GD_Wheel) p.Motion(found->second,Input::InputEventType::Wheel,0,double(integer));
            }
            else if (page == kHIDPage_Consumer && usage == 0x238) p.Motion(found->second,Input::InputEventType::Wheel,double(integer),0);
        }
    }
};
PhysicalInputDevices::PhysicalInputDevices(Input::InputSystem& system, WindowQuery query, EventSink sink)
    : m_impl(std::make_unique<Impl>(system,std::move(query),std::move(sink))) {}
PhysicalInputDevices::~PhysicalInputDevices() { Stop(); }
const PhysicalInputStatus& PhysicalInputDevices::GetStatus() const { return m_impl->status; }
bool PhysicalInputDevices::Start(uintptr_t mainWindow)
{
    auto& p = *m_impl; if (p.manager) return true;
    if (!mainWindow) { p.status.diagnostic = "A native input window is required"; return false; }
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 101500
    if (__builtin_available(macOS 10.15,*))
        if (IOHIDCheckAccess(kListenEventRequest) != kAccessGranted)
        { p.status.diagnostic = "Input Monitoring access is unavailable; using window aggregate input"; return false; }
#endif
    p.manager = IOHIDManagerCreate(kCFAllocatorDefault,kIOHIDOptionsTypeNone);
    if (!p.manager) { p.status.diagnostic = "Cannot create macOS HID manager"; return false; }
    auto keyboard = Match(kHIDUsage_GD_Keyboard), mouse = Match(kHIDUsage_GD_Mouse), pointer = Match(kHIDUsage_GD_Pointer);
    const void* matches[]{keyboard,mouse,pointer}; auto array = CFArrayCreate(kCFAllocatorDefault,matches,3,&kCFTypeArrayCallBacks);
    IOHIDManagerSetDeviceMatchingMultiple(p.manager,array); CFRelease(array); CFRelease(keyboard); CFRelease(mouse); CFRelease(pointer);
    IOHIDManagerRegisterDeviceMatchingCallback(p.manager,Impl::Added,&p);
    IOHIDManagerRegisterDeviceRemovalCallback(p.manager,Impl::Removed,&p);
    IOHIDManagerRegisterInputValueCallback(p.manager,Impl::Value,&p);
    p.loop = CFRunLoopGetCurrent(); CFRetain(p.loop); IOHIDManagerScheduleWithRunLoop(p.manager,p.loop,Mode());
    const auto result = IOHIDManagerOpen(p.manager,kIOHIDOptionsTypeNone);
    if (result != kIOReturnSuccess) { Stop(); p.status.diagnostic = "Cannot open macOS HID devices; using window aggregate input"; return false; }
    if (auto devices = IOHIDManagerCopyDevices(p.manager))
    {
        std::vector<const void*> values(size_t(CFSetGetCount(devices))); CFSetGetValues(devices,values.data());
        for (auto value : values) Impl::Added(&p,kIOReturnSuccess,nullptr,static_cast<IOHIDDeviceRef>(const_cast<void*>(value)));
        CFRelease(devices);
    }
    p.Reset(Input::DeviceKind::Keyboard); p.Reset(Input::DeviceKind::Mouse); p.status = {true,true,{}};
    return true;
}
void PhysicalInputDevices::Stop()
{
    auto& p = *m_impl;
    if (p.manager)
    {
        IOHIDManagerUnscheduleFromRunLoop(p.manager,p.loop,Mode()); IOHIDManagerClose(p.manager,kIOHIDOptionsTypeNone);
        CFRelease(p.manager); p.manager = nullptr;
    }
    if (p.loop) { CFRelease(p.loop); p.loop = nullptr; }
    p.Clear(); p.ignored.clear();
}
void PhysicalInputDevices::PreparePoll()
{
    auto& p = *m_impl; if (!p.manager) return;
    if (__builtin_available(macOS 10.15,*))
    {
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 101500
        if (IOHIDCheckAccess(kIOHIDRequestTypeListenEvent) != kIOHIDAccessTypeGranted)
        { Stop(); p.status.diagnostic = "Input Monitoring access was revoked; using window aggregate input"; }
#endif
    }
}
void PhysicalInputDevices::Poll()
{
    if (!m_impl->manager) return;
    for (size_t batch = 0; batch < 256; ++batch)
        if (CFRunLoopRunInMode(Mode(),0,true) != kCFRunLoopRunHandledSource) break;
}
}
#endif
