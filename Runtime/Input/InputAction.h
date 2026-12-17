#pragma once
#include "InputTypes.h"
#include <Base/Guid.h>
#include <Math/Vector3.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#if !defined(NLS_INPUT_NO_REFLECTION)
#include <Reflection/RuntimeMetaProperties.h>
#endif
#if !defined(__REFLECTION_PARSER__) && !defined(NLS_INPUT_NO_REFLECTION)
#include "InputAction.generated.h"
#endif

namespace NLS::Input
{
using ActionId = Guid;
using ContextId = Guid;
using BindingId = Guid;
ENUM(ValueType) : uint8_t { Button, Axis, Vector2, Vector3 };
ENUM(ValueNature) : uint8_t { State, Delta, Rate };
ENUM(Aggregation) : uint8_t { MaximumMagnitude, Sum };
ENUM(ControlKind) : uint8_t { Button, Axis, PointerPosition, PointerDelta, Wheel, ScanCode, LogicalKey };
ENUM(Modifier, Tag("SerializeAsNumber")) : uint8_t { None = 0, Shift = 1, Control = 2, Alt = 4, Super = 8, Primary = 16 };
ENUM(ModifierMatch) : uint8_t { Exact, RequiredSubset };
ENUM(Composite) : uint8_t { Direct, Axis, Vector2, Vector3 };
ENUM(ProcessorKind) : uint8_t { Scale, Invert, Deadzone, Normalize, Clamp };
ENUM(InteractionKind) : uint8_t { Press, Release, Hold, Tap, MultiTap, Repeat };
ENUM(Consumption) : uint8_t { Never, OnActuated, OnStarted, OnPerformed };
ENUM(Reacquire) : uint8_t { RequireRelease, ResumeImmediately };
ENUM(OverrideState) : uint8_t { Default, Override, ExplicitlyUnbound };
enum class ActionPhase : uint8_t { Started, Pressed, Released, Performed, Canceled, ValueChanged };
enum class CancelReason : uint8_t { None, FocusLost, DeviceLost, ContextDisabled, RoutingChanged, Rebinding, DefinitionChanged, Pause, Stop };
enum class UpdateMode : uint8_t { Dynamic, Fixed };

constexpr Modifier operator|(Modifier a, Modifier b) { return static_cast<Modifier>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b)); }

STRUCT(NLS_INPUT_API InputValue)
{
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    PROPERTY() Maths::Vector3 vector;
    InputValue(float x = 0, float y = 0, float z = 0) : vector(x, y, z) {}
    bool AsButton(float threshold = 0.5f) const;
    float AsAxis() const { return vector.x; }
    Maths::Vector2 AsVector2() const { return {vector.x, vector.y}; }
    float MagnitudeSquared() const;
    friend bool operator==(const InputValue& a, const InputValue& b) { return a.vector == b.vector; }
};

STRUCT(ControlPath)
{
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    PROPERTY() DeviceKind device = DeviceKind::Keyboard;
    PROPERTY() ControlKind kind = ControlKind::Button;
    PROPERTY() uint16_t control = 0;
    // Optional exact device, scancode, or Unicode logical identity.
    DeviceId deviceId;
    PROPERTY() uint32_t code = 0;
    friend bool operator==(const ControlPath&, const ControlPath&) = default;
};
STRUCT(ControlPart)
{
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    PROPERTY() ControlPath path;
    // Composite contributions: W=(0,1), S=(0,-1), A=(-1,0), D=(1,0).
    PROPERTY() InputValue contribution{1};
};
STRUCT(Processor)
{
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    PROPERTY() ProcessorKind kind = ProcessorKind::Scale;
    PROPERTY() Maths::Vector3 scale{1, 1, 1};
    PROPERTY() float minimum = 0.125f;
    PROPERTY() float maximum = 1.0f;
};
STRUCT(Interaction)
{
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    PROPERTY() InteractionKind kind = InteractionKind::Press;
    PROPERTY() double duration = 0.5;
    PROPERTY() double interval = 0.2;
    PROPERTY() uint32_t count = 2;
};
STRUCT(Chord)
{
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    PROPERTY() std::vector<ControlPath> controls;
    PROPERTY() Modifier modifiers = Modifier::None;
    PROPERTY() Modifier forbiddenModifiers = Modifier::None;
    PROPERTY(FormerlySerializedAs("match")) ModifierMatch modifierMatch = ModifierMatch::RequiredSubset;
    PROPERTY() bool matchModifiers = false;
};
STRUCT(ActionDefinition)
{
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    PROPERTY() ActionId id;
    PROPERTY() std::string name;
    PROPERTY() ValueType type = ValueType::Button;
    PROPERTY() ValueNature nature = ValueNature::State;
    PROPERTY() Aggregation aggregation = Aggregation::MaximumMagnitude;
    PROPERTY() float pressThreshold = 0.5f;
    PROPERTY() float releaseThreshold = 0.4f;
    PROPERTY() std::vector<Processor> processors;
    PROPERTY() Chord chord;
    PROPERTY() Interaction interaction;
};
STRUCT(BindingDefinition)
{
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    PROPERTY() BindingId id;
    PROPERTY() ActionId action;
    PROPERTY() Composite composite = Composite::Direct;
    PROPERTY() ValueNature nature = ValueNature::State;
    PROPERTY() std::vector<ControlPart> parts;
    PROPERTY() std::vector<Processor> processors;
    PROPERTY() Chord chord;
    PROPERTY() bool hasInteraction = false;
    PROPERTY() Interaction interaction;
};
STRUCT(ContextDefinition)
{
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    PROPERTY() ContextId id;
    PROPERTY() std::string name;
    PROPERTY() int priority = 0;
    PROPERTY() Consumption consumption = Consumption::OnActuated;
    PROPERTY() Reacquire reacquire = Reacquire::RequireRelease;
    PROPERTY() std::vector<BindingDefinition> bindings;
};
STRUCT(InputDefinition)
{
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    PROPERTY() uint32_t version = 1;
    PROPERTY() Guid id;
    PROPERTY() ContextId defaultContext;
    PROPERTY() std::vector<ActionDefinition> actions;
    PROPERTY() std::vector<ContextDefinition> contexts;
};
STRUCT(BindingOverride)
{
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    PROPERTY() BindingId binding;
    PROPERTY() OverrideState state = OverrideState::Default;
    PROPERTY() std::vector<ControlPart> parts;
    std::optional<Chord> chord;
};
STRUCT(InputProfile)
{
#if !defined(NLS_INPUT_NO_REFLECTION)
    GENERATED_BODY()
#endif
    PROPERTY() uint32_t version = 1;
    PROPERTY() std::vector<BindingOverride> overrides;
    PROPERTY() float pointerSensitivity = 1.0f;
    PROPERTY() float gamepadSensitivity = 1.0f;
    // Retained for user resolution; never evaluated until explicitly applied.
    PROPERTY() std::vector<BindingOverride> unresolved;
};

NLS_INPUT_API bool ValidateInputProfile(const InputProfile& profile, std::vector<std::string>& diagnostics);

struct ActionHandle
{
    uint32_t index = UINT32_MAX;
    uint32_t generation = 0;
    explicit operator bool() const { return index != UINT32_MAX; }
};
struct ActionSnapshot
{
    InputValue value;
    bool actuated = false;
    bool pressed = false;
    bool released = false;
    bool performed = false;
    bool canceled = false;
};
struct ActionEvent
{
    uint64_t sequence = 0;
    uint64_t sourceSequence = 0;
    uint64_t epoch = 0;
    uint64_t tick = 0;
    double timestamp = 0;
    double realTimestamp = 0;
    ActionId action;
    ActionPhase phase = ActionPhase::ValueChanged;
    InputValue value;
    DeviceId device;
    WindowId window;
    uint16_t control = 0;
    uint32_t modifiers = 0;
    CancelReason reason = CancelReason::None;
};

class NLS_INPUT_API CompiledInput final
{
public:
    // Copies definition once. Runtime maps contain no mutable player state.
    static std::shared_ptr<const CompiledInput> Compile(InputDefinition definition, std::vector<std::string>& diagnostics);
    const InputDefinition& GetDefinition() const { return m_definition; }
    size_t FindAction(ActionId id) const;
    // Initialization-time lookup. Ambiguous names return SIZE_MAX; persist IDs.
    size_t FindAction(std::string_view nameOrPath) const;
    size_t FindContext(ContextId id) const;
    bool HasBinding(BindingId id) const;
    bool IsOverrideCompatible(const BindingOverride& value) const;
private:
    InputDefinition m_definition;
    std::unordered_map<ActionId, size_t> m_actions;
    std::unordered_map<ContextId, size_t> m_contexts;
    std::unordered_map<BindingId, bool> m_bindings;
};
NLS_INPUT_API InputValue ProcessValue(InputValue value, std::span<const Processor> processors, ValueType type);
}
