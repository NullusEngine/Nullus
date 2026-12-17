/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** TypeCreator.cpp
** --------------------------------------------------------------------------*/

#include "Precompiled.h"

#include "TypeCreator.h"

namespace NLS::meta
{
    Variant TypeCreator::CreateVariadic(const Type &type, const ArgumentList &arguments)
    {
        InvokableSignature signature;

        for (auto &argument : arguments)
            signature.emplace_back( argument.GetType( ) );

        auto &constructor = type.GetConstructor( signature );

        return constructor.InvokeVariadic( arguments );
    }

    Variant TypeCreator::CreateDynamicVariadic(const Type &type, const ArgumentList &arguments)
    {
        InvokableSignature signature;

        for (auto &argument : arguments)
            signature.emplace_back( argument.GetType( ) );

        auto &constructor = type.GetDynamicConstructor( signature );

        return constructor.InvokeVariadic( arguments );
    }

    std::unique_ptr<NLS::Object> TypeCreator::CreateOwnedObject(const Type &type)
    {
        if (!type.IsObject())
            return {};
        const auto& constructor = type.GetDynamicConstructor();
        if (!constructor.IsValid())
            return {};
        auto value = constructor.Invoke();
        return std::unique_ptr<NLS::Object>(value.GetObjectPointer());
    }

    TypeCreator::Instance TypeCreator::CreateInstance(const Type &type)
    {
        Instance instance;
        if (!type.IsValid())
            return instance;

        if (type.IsObject())
        {
            instance.m_object = CreateOwnedObject(type);
            if (instance.m_object)
            {
                instance.m_value = Variant(instance.m_object.get(), variant_policy::WrapObject{});
                if (instance.m_value.GetType() != type)
                {
                    instance.m_value = Variant();
                    instance.m_object.reset();
                }
            }
        }
        else
        {
            const auto& constructor = type.GetConstructor();
            if (constructor.IsValid())
                instance.m_value = constructor.Invoke();
        }
        return instance;
    }
}
