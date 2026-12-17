#pragma once

#include "UI/Controls/TextField.h"

#include "Controls/IdFields.generated.h"
#include "Reflection/Macros.h"

namespace NLS::UI
{
    // Text entry for a 128-bit hash. The widget stores the canonical text; the
    // host owns the arithmetic.
    CLASS(NLS_UI_API Hash128Field final, ElementType("Hash128Field")) : public TextField
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new Hash128Field(std::move(name), nodeGuid); }
        explicit Hash128Field(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void SetHashValue(std::string value);
        [[nodiscard]] const std::string& GetHashValue() const { return GetText(); }
    };

    // Text entry for an asset GUID.
    CLASS(NLS_UI_API GUIDField final, ElementType("GUIDField")) : public TextField
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new GUIDField(std::move(name), nodeGuid); }
        explicit GUIDField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void SetGuidValue(std::string value);
        [[nodiscard]] const std::string& GetGuidValue() const { return GetText(); }
    };

    // Text entry for an entity identifier.
    CLASS(NLS_UI_API EntityIdField final, ElementType("EntityIdField")) : public TextField
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new EntityIdField(std::move(name), nodeGuid); }
        explicit EntityIdField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void SetEntityValue(std::string value);
        [[nodiscard]] const std::string& GetEntityValue() const { return GetText(); }
    };
}
