#pragma once
#include "PlatformDef.h"
#include "Text/NativeTextMaterial.h"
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

/** @brief Pre-edit owned by the window receiving native composition messages. */
struct TextCompositionState
{
    std::string text;
    uint32_t cursor = 0u;
    bool active = false;
    Input::WindowId window;
};

/** @brief Native composition availability requested by the input host. */
enum class TextImeCompositionMode : uint8_t
{
    Auto,
    On,
    Off
};

/** @brief A text or composition change in the same sequence as physical input. */
struct TextInputOperation
{
    uint64_t sequence = 0;
    double timestamp = 0;
    Input::WindowId window;
    std::string text;
    StandardTextEvent::Kind kind = StandardTextEvent::Kind::Commit;
};

/** @brief Text input features available on a registered native window. */
struct TextInputCapabilities
{
    bool committedText = true;
    bool composition = false;
    bool candidatePosition = false;
};

/** @brief Sequences UI text changes while keeping pre-edit out of committed input. */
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

    /**
     * @brief Starts or changes the active pre-edit without changing committed text.
     * @param text UTF-8 preview, initially empty.
     * @param cursor Byte offset within the preview.
     * @param window Native input owner.
     * @param sequence Activity sequence from the input system.
     * @param timestamp Time of the native message.
     */
    void SetComposition(std::string text, uint32_t cursor, Input::WindowId window, uint64_t sequence, double timestamp);
    /**
     * @brief Cancels a pending preview only when its owner ends the session.
     * @param window Native input owner.
     * @param sequence Activity sequence from the input system.
     * @param timestamp Time of the native message.
     */
    void ClearComposition(Input::WindowId window, uint64_t sequence, double timestamp);
    [[nodiscard]] const TextCompositionState& GetComposition() const { return m_composition; }
    void SetImeCompositionMode(TextImeCompositionMode mode) { m_imeMode = mode; }
    [[nodiscard]] TextImeCompositionMode GetImeCompositionMode() const { return m_imeMode; }
    void SetCompositionCursor(float x, float y) { m_compositionCursorX = x; m_compositionCursorY = y; }
    [[nodiscard]] float GetCompositionCursorX() const { return m_compositionCursorX; }
    [[nodiscard]] float GetCompositionCursorY() const { return m_compositionCursorY; }

    // Native line height in screen pixels.
    void SetCompositionLineHeight(float height) { m_compositionLineHeight = height; }
    [[nodiscard]] float GetCompositionLineHeight() const { return m_compositionLineHeight; }

    /**
     * @brief Checks whether a window owns the live composition.
     * @param window Native input owner.
     * @return True from composition start until commit or cancellation.
     */
    [[nodiscard]] bool HasComposition(Input::WindowId window) const { return m_composition.active && m_composition.window == window; }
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
