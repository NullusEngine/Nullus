/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** VariantBase.h
** --------------------------------------------------------------------------*/

#pragma once

#include "BaseDef.h"
#include <string>

#include "JsonConfig.h"

namespace NLS { class Object; }

namespace NLS::meta
{
    class Type;
    class ArrayWrapper;

    class NLS_BASE_API VariantBase
    {
    public:
        virtual ~VariantBase(void) { }

        virtual Type GetType(void) const = 0;

        virtual void *GetPtr(void) const = 0;

        // A borrowed object view, when this container holds an Object.
        virtual NLS::Object *GetObjectPointer(void) const { return nullptr; }

        virtual int ToInt(void) const = 0;
        virtual bool ToBool(void) const = 0;
        virtual float ToFloat(void) const = 0;
        virtual double ToDouble(void) const = 0;
        virtual std::string ToString(void) const = 0;

        // Assigns a same-type decoded value into this type-erased view. Borrowed
        // VariantContainers implement the operation so Archive readers can
        // update fields without knowing their concrete C++ type.
        virtual bool AssignFrom(const VariantBase& value) { (void)value; return false; }

        virtual bool IsArray(void) const;
        virtual ArrayWrapper GetArray(void) const;

        virtual VariantBase *Clone(void) const = 0;

        virtual void OnSerialize(Json::object &output) const { }
        virtual void OnDeserialize(const Json &input) { }
    };
}
