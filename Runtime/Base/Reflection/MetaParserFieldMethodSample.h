#pragma once

#include <string>

#include "Object.h"
#include "Macros.h"
#include "Reflection/MetaParserFieldMethodSample.generated.h"

namespace NLS::meta
{
    CLASS(MetaParserFieldMethodSample) : public NLS::Object
    {
    public:
        GENERATED_BODY()
        PROPERTY(DisplayName("Value"), Getter(GetValue), Setter(SetValue))
        int value = 7;

        PROPERTY(
            DisplayName("Inspector Value"),
            Tooltip("Exercises generated native Inspector metadata."),
            Header("Inspector Metadata"),
            Space(4.0f),
            Range(-2.5f, 3.25f),
            Min(-5.0f),
            Max(5.0f),
            Tag("ReadOnly", "Advanced"))
        float inspectorMetadataValue = 0.0f;

        PROPERTY(Tag("Multiline"))
        std::string inspectorNotes;

        PROPERTY(Tag("HideInInspector"))
        int inspectorHiddenValue = 0;

        PROPERTY(Tag("Flags"))
        int inspectorFlagValue = 0;

        PROPERTY(Tag("ColorUsage"))
        int inspectorColorValue = 0;

        PROPERTY(ReferenceTypeConstraint("NLS::Object"))
        int inspectorReferenceValue = 0;

        FUNCTION(Tooltip("Reads the reflected value."))
        int GetValue() const
        {
            return value;
        }

        FUNCTION()
        void SetValue(int v)
        {
            value = v;
        }

        FUNCTION(Tooltip("Returns a static reflected value."))
        static int GetStaticValue()
        {
            return 42;
        }
    };
}
