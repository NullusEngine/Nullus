#pragma once

#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"

#include "Reflection/Type.h"

#include <memory>
#include <string>
#include <vector>

namespace NLS::UI
{
class UIElement;

// Controls declare the document type name(s) they answer for on their own CLASS line with
// the ElementType meta property (NLS::meta::ElementType), the same way controls
// declare [UxmlElement]. The factory discovers controls by scanning the reflection
// registry for that declaration, so adding a control is declaring it -- there is no
// registration table to keep in step, and the callers do not change.

// Creates the element a type tag names.
//
// ---- Why this exists --------------------------------------------------------
//
// UIDocument, the demo tree, the editor panels and a dozen tests all created elements the same way:
//
//     std::make_unique<UIElement>(UIElementType::TextField, "search");
//
// and then set properties on the result. That worked while a type tag was the whole of what a control was -- the
// behaviour lived in UIElement's switches, keyed by the tag. It stopped working the moment TextField became a class:
// an element created that way is a plain UIElement carrying the tag TextField, which has no text editing, no caret,
// no undo, and answers AcceptsTextInput with false. The tag says "field" and the object is not one.
//
// So creation has to go through one place that knows which class a tag means. This is that place, and it is the
// only place: two creation paths -- one by tag, one by class -- is how the old design ended up with a tag that
// described a control nobody had.
//
// ---- How controls register ---------------------------------------------------
//
// Each control declares the tag(s) it answers for on its own CLASS line with the ElementType
// meta property above, the same way controls declare [UxmlElement]. The factory scans
// the reflection registry for that declaration, so adding a control is writing its class --
// there is no central table to keep in step, and a tag without a declaring class (Panel and
// layout-only tags) builds a plain element. One class may declare two tags (Image also
// answers NineSlice); the first declaration wins if two classes ever claim the same tag.
//
// ---- What it does not own -------------------------------------------------
//
// One element. It does not attach it to a tree, does not set its layout beyond the explicit size it was given, and
// does not know who will own it. A factory that created a unit of ownership would have to decide whether the caller
// gets a raw pointer, a handle or a shared one, and the answer differs per caller.
[[nodiscard]] NLS_UI_API std::unique_ptr<UIElement> CreateElement(UIElementType type,
    std::string name = {},
    const NLS::Guid& nodeGuid = NLS::Guid::Empty());

// The same, from a type name.
//
// Documents store types as strings, because a `.ui` file written today has to survive a rename of an enum value
// tomorrow. The name is what the document format and the type tag agree on, and that agreement is already written
// down: UICommon.h's ToString and ElementTypeFromString. This function does not restate it -- it calls it.
//
// Returns null for a name the framework does not know, which a document loader reports as a diagnostic rather than
// silently producing a container. An unknown control type that loaded as a plain panel would look like a layout bug
// in the document, not like a missing control.
[[nodiscard]] NLS_UI_API std::unique_ptr<UIElement> CreateElementByName(const std::string& typeName,
    std::string name = {},
    const NLS::Guid& nodeGuid = NLS::Guid::Empty());

// Constructs registered controls through Reflection. Ordinary layout nodes still use UIElement.
[[nodiscard]] NLS_UI_API std::unique_ptr<UIElement> CreateDocumentElement(UIElementType type, std::string name,
    const NLS::Guid& nodeGuid);

// The reflected class behind a control tag. Invalid for a tag without a class.
[[nodiscard]] NLS_UI_API meta::Type GetControlReflectionType(UIElementType type);

// Property names a NXML element may accept for this tag, derived from the
// reflected fields rather than a hand-maintained attribute table.
[[nodiscard]] NLS_UI_API std::vector<std::string> GetControlNxmlPropertyNames(UIElementType type);

// Applies one NXML attribute to a control through its reflected field. The
// attribute name is matched against the same names reported by
// GetControlNxmlPropertyNames; values are converted to the field's type.
[[nodiscard]] NLS_UI_API bool ApplyControlNxmlProperty(UIElementType type, UIElement& element,
    const std::string& name, const std::string& value);

// Whether a control class exists for this tag, as opposed to a plain container carrying it.
//
// A document that asks for a TextField and gets a plain UIElement has a field that cannot be typed into; this is what
// lets a loader say so instead.
[[nodiscard]] NLS_UI_API bool HasControlClass(UIElementType type);
} // namespace NLS::UI
