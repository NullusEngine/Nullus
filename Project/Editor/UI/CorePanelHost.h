#pragma once

#include <UI/Events/KeyboardRouter.h>
#include <UI/Events/PointerRouter.h>
#include <UI/Core/VisualPanel.h>
#include <UI/Rendering/UIDrawSnapshot.h>

#include <cstdint>
#include <memory>

namespace NLS::Editor
{
/** @brief Hosts a retained panel driven by explicit surface and input samples. */
class CorePanelHost final
{
public:
    /** @brief Sets the scale for subsequent frames.
     * @param pixelsPerPoint Physical pixels per logical point.
     */
    void SetDPI(float pixelsPerPoint) { m_dpi = pixelsPerPoint > 0.0f ? pixelsPerPoint : 1.0f; }

    /** @brief Reads the surface scale.
     * @return Physical pixels per logical point.
     */
    [[nodiscard]] float GetDPI() const { return m_dpi; }

    /** @brief Configures the panel viewport.
     * @param width Surface width.
     * @param height Surface height.
     * @param frameId Host frame number.
     * @return Whether the extent was valid.
     */
    bool SetSurface(float width, float height, uint64_t frameId = 0u);
    /** @brief Reads the configured width.
     * @return Viewport width.
     */
    [[nodiscard]] float Width() const { return m_settings.width; }
    /** @brief Reads the configured height.
     * @return Viewport height.
     */
    [[nodiscard]] float Height() const { return m_settings.height; }

    /** @brief Replaces the tree and rebinds live input by control identity.
     * @param root New panel tree.
     */
    void SetRoot(std::unique_ptr<UI::UIElement> root);
    /** @brief Reads the current tree.
     * @return Root valid until replacement, or null before initialization.
     */
    [[nodiscard]] UI::UIElement* GetRoot() const;
    /** @brief Lays out and paints the current tree.
     * @param snapshot Destination draw data.
     * @return Whether a frame was built.
     */
    bool BuildFrame(UI::UIDrawSnapshot& snapshot);
    /** @brief Routes a sampled primary pointer.
     * @param pointerDown Current button state.
     * @param x Horizontal position in panel coordinates.
     * @param y Vertical position in panel coordinates.
     * @return Hit and gesture outcome.
     */
    UI::PointerOutcome RoutePointerAt(bool pointerDown, float x, float y);
    /** @brief Routes a key to keyboard focus.
     * @param type Press or release.
     * @param keyCode Control-facing key code.
     * @param modifiers Active modifier keys.
     * @param isRepeat Whether the sample is a repeated press.
     * @return Delivery and editing outcome.
     */
    UI::KeyboardOutcome RouteKey(UI::UIEventType type, uint32_t keyCode, uint32_t modifiers, bool isRepeat = false);
    /** @brief Routes committed text to the focused editor.
     * @param text Committed UTF-8 text.
     * @return Delivery and editing outcome.
     */
    UI::KeyboardOutcome RouteTextInput(std::string text);
    /** @brief Checks the active control's text-input policy.
     * @return Whether the active control accepts text.
     */
    [[nodiscard]] bool WantsTextInput() const { return UI::KeyboardRouter::WantsTextInput(m_pointerRouter.GetFocusManager()); }
    /** @brief Advances focus in tab order.
     * @return Whether focus moved.
     */
    bool FocusNext();
    /** @brief Reads the shared keyboard and pointer focus.
     * @return Focused control or null.
     */
    [[nodiscard]] UI::UIElement* GetFocused() const { return m_pointerRouter.GetFocusManager().GetFocused(); }

private:
    std::unique_ptr<UI::VisualPanel> m_panel;
    UI::PointerRouter m_pointerRouter;
    UI::KeyboardRouter m_keyboard;
    UI::PanelSettings m_settings;
    float m_dpi = 1.0f;
};
} // namespace NLS::Editor
