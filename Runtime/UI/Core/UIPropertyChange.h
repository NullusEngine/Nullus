#pragma once

#include "UI/UIDef.h"

#include <cstdint>
#include <string>

namespace NLS::UI
{
// What a property change affects, so a subscriber does not have to infer it from the property name.
//
// Declared by the setter rather than derived by the reader. SetText knows it changed a string and that the
// paragraph it shapes is stale; a subscriber that saw the string change would have to know that text means a
// relayout, and every subscriber would have to know it separately.
enum class EPropertyImpact : uint8_t
{
    // The element's own visual changed but its geometry did not: a colour, an opacity, a checked mark.
    Paint = 0u,
    // The element's size may have changed, so its subtree needs laying out again.
    Layout = 1u,
    // The tree's shape changed -- a child added or removed, a list's item count.
    Structure = 2u,
    // The change belongs to the document's authored data and should be written back.
    Data = 3u,
};

// One property that changed on one element.
//
// Carries the property's name as the reflection layer spells it, because the subscriber is often the one that
// registered it: a UI Builder's property grid subscribes by name and re-reads the field it just saw change. A
// subscriber that does not know the name can still use the impact to decide whether to re-read anything.
//
// The value text is the new value rendered for display, already formatted by whoever produced the event. It is
// deliberately not a Variant: this type is carried on every setter call, and a Variant would put a heap allocation
// behind every property write in a builder that writes many.
struct UIPropertyChange
{
    // The property name, empty when the change came from something unnamed -- a bulk invalidate.
    std::string property;
    // The new value as it would be displayed, for a subscriber that shows rather than reads.
    std::string valueText;
    EPropertyImpact impact = EPropertyImpact::Paint;
    // Whose property changed. The element is not owned by the subscriber, so a handler must not keep this pointer.
    class UIElement* element = nullptr;
};

// A handle to a property subscription, so it can be removed without keeping the callback.
//
// Same shape as UIEventListenerHandle on purpose: a caller that has learnt to cancel one cancellation has learnt
// both, and a second idiom for the same job is how a codebase ends up with two.
struct UIPropertyChangeHandle
{
    uint64_t id = 0u;

    [[nodiscard]] bool IsValid() const { return id != 0u; }
    friend bool operator==(const UIPropertyChangeHandle&, const UIPropertyChangeHandle&) = default;
};

} // namespace NLS::UI
