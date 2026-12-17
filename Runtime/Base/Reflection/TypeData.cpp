/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** TypeData.cpp
** --------------------------------------------------------------------------*/

#include "Precompiled.h"

#include "TypeData.h"

#include "ReflectionDatabase.h"
#include "RuntimeMetaProperties.h"

namespace NLS::meta
{
    TypeData::TypeData(void)
        : isEnum( false )
        , isPrimitive( false )
        , isPointer( false )
        , isClass( false )
        , enumeration { nullptr }
        {
            fields.reserve(64u);
            staticFields.reserve(16u);
        }

        ///////////////////////////////////////////////////////////////////////

        TypeData::TypeData(const std::string &name)
            : isEnum( false )
            , isPrimitive( false )
            , isPointer( false )
            , isClass( false )
            , name( name )
            , enumeration { nullptr }
        {
            fields.reserve(64u);
            staticFields.reserve(16u);
        }

        TypeData::TypeData(TypeKey key, const std::string &name, TypeKey ownerModuleKey)
            : isEnum( false )
            , isPrimitive( false )
            , isPointer( false )
            , isClass( false )
            , key( key )
            , name( name )
            , ownerModuleKey( ownerModuleKey )
            , enumeration { nullptr }
        {
            fields.reserve(64u);
            staticFields.reserve(16u);
        }

        void TypeData::ResetForUnload(void)
        {
            ++generation;
            meta = {};
            enumeration = Enum( nullptr );
            baseClasses.clear( );
            derivedClasses.clear( );
            arrayConstructor = {};
            destructor = {};
            constructors.clear( );
            dynamicConstructors.clear( );
            fields.clear( );
            staticFields.clear( );
            methods.clear( );
            staticMethods.clear( );

            // Identity has to go as well. Leaving the key alive made IsAlive()
            // accept a freshly constructed Type(id) for an unloaded type, and
            // GetTypes() kept returning dead entries.
            key = InvalidTypeKey;
            name.clear( );
            arrayName.clear( );
            kind = TypeKind::Unknown;
            ownerModuleKey = InvalidTypeKey;
            reflectedBaseKey = InvalidTypeKey;
            allBases.clear( );
            allBasesBuilt = false;
            allFields.clear( );
            allFieldsBuilt = false;
            allStaticMethods.clear( );
            allStaticMethodsBuilt = false;
            castToReflectedBase = nullptr;
            readNumericJson = nullptr;
            writeNumericJson = nullptr;
            writeStringJson = nullptr;
            readStringJson = nullptr;
            isEnum = false;
            isPrimitive = false;
            isSigned = false;
            isFloatingPoint = false;
            isPointer = false;
            isClass = false;
            isObject = false;
        }

        void TypeData::LoadBaseClasses(
            ReflectionDatabase &db, 
            TypeID thisType, 
            const std::initializer_list<Type> &classes
        )
        {
            for (auto &base : classes)
            {
                // skip invalid types
                if (base == Type::Invalid( ))
                    continue;

                baseClasses.insert( base );

                // add this type to the base type's derived classes
                db.types[ base.m_id ].derivedClasses.insert( thisType );
            }
        }

        ///////////////////////////////////////////////////////////////////////

        const Constructor &TypeData::GetConstructor(
            const InvokableSignature &signature
        )
        {
            auto search = constructors.find( signature );

            if (search == constructors.end( ))
                return Constructor::Invalid( );

            return search->second;
        }

        const Constructor &TypeData::GetDynamicConstructor(
            const InvokableSignature &signature
        )
        {
            auto search = dynamicConstructors.find( signature );

            if (search == dynamicConstructors.end( ))
                return Constructor::Invalid( );

            return search->second;
        }

        ///////////////////////////////////////////////////////////////////////

        const Field &TypeData::GetField(const std::string &name) const
        {
            for (auto &field : fields)
                if (field.GetName( ) == name)
                    return field;

            // Stored data may still use a name that a field was renamed away
            // from. FormerlySerializedAs keeps those payloads addressable.
            for (auto &field : fields)
            {
                const auto* formerName = field.GetMeta( ).GetProperty<FormerlySerializedAs>( );
                if (formerName != nullptr && !formerName->name.empty( ) && formerName->name == name)
                    return field;
            }

            return Field::Invalid( );
        }

        ///////////////////////////////////////////////////////////////////////

        void TypeData::OverrideLastFieldTypes(Type fieldType, Type classType)
        {
            if (fields.empty( ))
                return;

            auto &field = fields.back( );
            if (fieldType.IsValid( ))
                field.m_type = fieldType;
            if (classType.IsValid( ))
                field.m_classType = classType;
        }

        ///////////////////////////////////////////////////////////////////////

        const Global &TypeData::GetStaticField(const std::string &name) const
        {
            for (auto &field : staticFields)
                if (field.GetName( ) == name)
                    return field;

            return Global::Invalid( );
        }

        const Method &TypeData::GetMethod(const std::string &name)
        {
            // find, not operator[]: a typo lookup must not permanently insert
            // an empty overload map into the database.
            const auto entry = methods.find(name);
            if (entry == methods.end() || entry->second.empty())
                return Method::Invalid();

            return entry->second.begin()->second;
        }

        ///////////////////////////////////////////////////////////////////////

        const Method &TypeData::GetMethod(
            const std::string &name, 
            const InvokableSignature &signature
        )
        {
            const auto entry = methods.find(name);
            if (entry == methods.end())
                return Method::Invalid();

            const auto search = entry->second.find(signature);
            if (search == entry->second.end())
                return Method::Invalid();

            return search->second;
        }

        ///////////////////////////////////////////////////////////////////////

        const Function &TypeData::GetStaticMethod(const std::string &name)
        {
            const auto entry = staticMethods.find(name);
            if (entry == staticMethods.end() || entry->second.empty())
                return Function::Invalid();

            return entry->second.begin()->second;
        }

        ///////////////////////////////////////////////////////////////////////

    const Function &TypeData::GetStaticMethod(
        const std::string &name,
        const InvokableSignature &signature
    )
    {
        const auto entry = staticMethods.find(name);
        if (entry == staticMethods.end())
            return Function::Invalid();

        const auto search = entry->second.find(signature);
        if (search == entry->second.end())
            return Function::Invalid();

        return search->second;
    }
}
