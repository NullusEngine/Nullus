/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** MetaProperty.h
** --------------------------------------------------------------------------*/

#pragma once

#include "Object.h"

#include "Macros.h"
#include "Reflection/MetaProperty.generated.h"

namespace NLS::meta
{
    CLASS(MetaProperty) : public NLS::Object
    {
    public:
        GENERATED_BODY()
        MetaProperty() = default;
        MetaProperty(const MetaProperty&)
            : NLS::Object()
        {
        }
        MetaProperty& operator=(const MetaProperty&)
        {
            return *this;
        }
        virtual MetaProperty* CloneMetaProperty() const
        {
            return new MetaProperty(*this);
        }
    };

    template<typename PropertyType, typename ...Args>
    MetaProperty *MetaPropertyInitializer(Args&&... args);
}

#include "Impl/MetaProperty.hpp"
