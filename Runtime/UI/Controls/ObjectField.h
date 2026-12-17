#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Core/UIElement.h"

#include "Controls/ObjectField.generated.h"

#include <cstdint>
#include <functional>
#include <string>

namespace NLS::UI
{
    class Button;

    // What an object field is told to show. Which objects exist and what they are called is
    // the host's business (scene and asset registries live outside the UI module); the field
    // owns only the display button, the ping affordance and the two requests they make.
    struct ObjectFieldOptions
    {
        std::string displayText;
        bool pingEnabled = false;
        ControlOptions control{};
    };

    // An object reference field: a wide display button that asks the host to open its picker,
    // and a compact Ping button beside it. ObjectField is the same arrangement.
    CLASS(NLS_UI_API ObjectField, ElementType("ObjectField")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new ObjectField(std::move(name), nodeGuid);
        }

        explicit ObjectField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~ObjectField() override = default;

        ObjectField(const ObjectField&) = delete;
        ObjectField& operator=(const ObjectField&) = delete;

        void Synchronize(const ObjectFieldOptions& options);
        [[nodiscard]] const ObjectFieldOptions& GetOptions() const { return m_options; }

        std::function<void()> OnOpenRequested;
        std::function<void()> OnPingRequested;

    private:
        ObjectFieldOptions m_options{};
        Button* m_displayButton = nullptr;
        Button* m_pingButton = nullptr;
    };

    // An object field specialised for animation clips: same display/ping arrangement, its own
    // type so a document or host can tell a clip slot from a generic object slot.
    CLASS(NLS_UI_API AnimationClipField final, ElementType("AnimationClipField")) : public ObjectField
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new AnimationClipField(std::move(name), nodeGuid);
        }

        explicit AnimationClipField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~AnimationClipField() override = default;

        AnimationClipField(const AnimationClipField&) = delete;
        AnimationClipField& operator=(const AnimationClipField&) = delete;
    };
}
