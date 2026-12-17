#pragma once
#include "PlatformDef.h"
#include <Input/InputTypes.h>
#include <span>
#include <cstdint>
#include <string>
#include <vector>

namespace NLS::Windowing
{
struct TextInputEvent
{
    uint64_t sequence = 0;
    double timestamp = 0;
    Input::WindowId window;
    char32_t codepoint = 0;
};
    struct TextCompositionState
    {
        std::string text;
        uint32_t cursor = 0u;
        bool active = false;
    };

    enum class TextImeCompositionMode : uint8_t
    {
        Auto,
        On,
        Off
    };

struct TextInputOperation
{
    uint64_t sequence = 0;
    double timestamp = 0;
    Input::WindowId window;
    std::string text;
};

// What the current host can actually deliver. Composition and candidate
// positioning are always false in this engine: they require vendor hooks that
// no third-party windowing library exposes.
struct TextInputCapabilities
{
    bool committedText = true;
    bool composition = false;
    bool candidatePosition = false;
};

// Committed text is deliberately separate from physical keyboard controls.
//
// Only committed text is tracked. This engine does not surface IME composition
// (pre-edit) state or surrounding-text deletion: those require hooks that upstream
// third-party windowing libraries do not expose, and Nullus does not patch them.
class NLS_PLATFORM_API TextInputService final
{
public:
    bool Commit(char32_t codepoint, Input::WindowId window, uint64_t sequence, double timestamp);
    // Committed UTF-8 text from an IME result string. Kept separate from a single codepoint so a multi-glyph
    // composition commits as one operation.
    bool CommitText(std::string_view text, Input::WindowId window, uint64_t sequence, double timestamp);
    std::span<const TextInputEvent> GetEvents() const { return m_events; }
    const std::string& GetCommittedText() const { return m_text; }
    std::span<const TextInputOperation> GetOperations() const { return m_operations; }

    // The platform IME preedit. It persists across frames until the composition ends or commits.
    bool SetComposition(std::string text, uint32_t cursor);
    void ClearComposition();
    [[nodiscard]] const TextCompositionState& GetComposition() const { return m_composition; }
    void SetImeCompositionMode(TextImeCompositionMode mode) { m_imeMode = mode; }
    [[nodiscard]] TextImeCompositionMode GetImeCompositionMode() const { return m_imeMode; }
    void SetCompositionCursor(float x, float y) { m_compositionCursorX = x; m_compositionCursorY = y; }
    [[nodiscard]] float GetCompositionCursorX() const { return m_compositionCursorX; }
    [[nodiscard]] float GetCompositionCursorY() const { return m_compositionCursorY; }

    // The caret's line height, which IMECHARPOSITION.cLineHeight reports to the IME so the candidate
    // window matches the text it points at. It arrives with the caret position (the UI layer is the
    // only thing that knows the layout) and was previously forwarded to SetTextInputRect and dropped.
    void SetCompositionLineHeight(float height) { m_compositionLineHeight = height; }
    [[nodiscard]] float GetCompositionLineHeight() const { return m_compositionLineHeight; }

    // True while a pre-edit is pending. The state already lived in m_composition, but nothing exposed
    // a predicate, so the mouse-commit path had no way to ask whether there was anything to commit.
    [[nodiscard]] bool HasComposition() const { return !m_composition.text.empty(); }
    void SetImeSelected(bool selected) { m_imeSelected = selected; }
    [[nodiscard]] bool IsImeSelected() const { return m_imeSelected; }
    void EndFrame(uint64_t throughSequence = ~uint64_t{0});
private:
    std::vector<TextInputEvent> m_events;
    std::vector<TextInputOperation> m_operations;
    std::string m_text;
    TextCompositionState m_composition;
    TextImeCompositionMode m_imeMode = TextImeCompositionMode::Auto;
    float m_compositionCursorX = 0.0f;
    float m_compositionCursorY = 0.0f;
    float m_compositionLineHeight = 0.0f;
    bool m_imeSelected = false;
};
}
