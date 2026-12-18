/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** Type.cpp
** --------------------------------------------------------------------------*/

#include "Precompiled.h"

#include "Type.h"
#include "TypeCreator.h"

#include "Variant.h"
#include "Enum.h"
#include "Argument.h"

#include <charconv>
#include <utility>

#include "Constructor.h"
#include "Destructor.h"
#include "Field.h"
#include "Method.h"
#include "Function.h"

#include "MetaManager.h"
#include "RuntimeMetaProperties.h"

#include "ReflectionDatabase.h"

#include "Debug/Assertion.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace NLS::meta
{
    namespace
    {
        // make sure we always have a reference to the gDatabase
        #define gDatabase ReflectionDatabase::Instance( )

        // std::from_chars has no floating-point overload in libc++, so parse through
        // strtof/strtod. Those honour the active locale, so the value is only accepted when
        // the text uses the C locale's decimal point and the whole string was consumed.
        template<typename TNumber>
        bool ParseFloatingPoint(const std::string_view text, TNumber& out)
        {
            if (text.empty( ) || text.front( ) == ' ' || text.back( ) == ' ')
                return false;

            std::string buffer(text);
            char* end = nullptr;
            if constexpr (std::is_same_v<TNumber, float>)
                out = std::strtof(buffer.c_str( ), &end);
            else
                out = std::strtod(buffer.c_str( ), &end);
            if (end != buffer.c_str( ) + buffer.size( ))
                return false;
            return std::isfinite(static_cast<double>(out));
        }

        Json SerializeNumericEnum(const Enum& enumeration, const Variant& instance)
        {
            const auto bits = enumeration.GetBits(instance);
            return enumeration.GetUnderlyingType().IsSigned()
                ? Json(static_cast<int64_t>(bits))
                : Json(bits);
        }

        std::string NormalizeTypeLookupName(const char* name)
        {
            if (name == nullptr)
                return {};

            std::string normalized = name;

            constexpr const char* prefixes[] = { "class ", "struct ", "enum " };
            bool strippedPrefix = true;
            while (strippedPrefix)
            {
                strippedPrefix = false;
                for (const char* prefix : prefixes)
                {
                    const std::string_view prefixView(prefix);
                    if (normalized.rfind(prefixView, 0) == 0)
                    {
                        normalized.erase(0, prefixView.size());
                        strippedPrefix = true;
                    }
                }
            }

            // CppAst may expose a fixed-width typedef using the compiler's
            // underlying spelling. Keep the reflection key stable across
            // platforms by resolving the unambiguous 64-bit spellings to the
            // canonical names registered by ReflectionDatabase.
            if (normalized == "long long"
                || normalized == "long long int"
                || normalized == "signed long long"
                || normalized == "signed long long int"
                || normalized == "int64_t"
                || normalized == "std::int64_t"
                || normalized == "__int64"
                || normalized == "signed __int64")
            {
                normalized = "int64_t";
            }
            else if (normalized == "unsigned long long"
                || normalized == "unsigned long long int"
                || normalized == "uint64_t"
                || normalized == "std::uint64_t"
                || normalized == "unsigned __int64")
            {
                normalized = "uint64_t";
            }

            if (sizeof(long) == sizeof(int64_t)
                && (normalized == "long"
                    || normalized == "long int"
                    || normalized == "signed long"
                    || normalized == "signed long int"))
            {
                normalized = "int64_t";
            }
            else if (sizeof(unsigned long) == sizeof(uint64_t)
                && (normalized == "unsigned long"
                    || normalized == "unsigned long int"))
            {
                normalized = "uint64_t";
            }

            return normalized;
        }

    }

    Type::Type(void)
        : m_id( InvalidTypeID )
        , m_generation( 0 )
        , m_isArray( false ) { }

        ///////////////////////////////////////////////////////////////////////

        Type::Type(const Type &rhs)
            : m_id( rhs.m_id )
            , m_generation( rhs.m_generation )
            , m_isArray( rhs.m_isArray ) { }

        ///////////////////////////////////////////////////////////////////////

        Type::Type(TypeID id, bool isArray)
            : m_id( id )
            , m_generation( ReflectionDatabase::TryGet( ) ? ReflectionDatabase::TryGet( )->GetGeneration( id ) : 0 )
            , m_isArray( isArray ) { }

        Type::Type(TypeID id, bool isArray, unsigned generation)
            : m_id( id )
            , m_generation( generation )
            , m_isArray( isArray ) { }

        ///////////////////////////////////////////////////////////////////////

        Type::operator bool(void) const
        {
            return m_id != InvalidTypeID;
        }

        ///////////////////////////////////////////////////////////////////////

        Type &Type::operator=(const Type &rhs)
        {
            m_id = rhs.m_id;
            m_generation = rhs.m_generation;
            m_isArray = rhs.m_isArray;

            return *this;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::operator<(const Type &rhs) const
        {
            // Ordering includes generation so it stays consistent with
            // operator==: a handle from an unloaded module must not sort or
            // compare equal to a type that later reused the same slot.
            if (m_id != rhs.m_id)
                return m_id < rhs.m_id;
            if (m_isArray != rhs.m_isArray)
                return static_cast<uint8_t>(m_isArray) < static_cast<uint8_t>(rhs.m_isArray);
            return m_generation < rhs.m_generation;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::operator>(const Type &rhs) const
        {
            return rhs < *this;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::operator<=(const Type &rhs) const
        {
            return !(rhs < *this);
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::operator>=(const Type &rhs) const
        {
            return !(*this < rhs);
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::operator==(const Type &rhs) const
        {
            return m_id == rhs.m_id && m_isArray == rhs.m_isArray && m_generation == rhs.m_generation;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::operator!=(const Type &rhs) const
        {
            return !(*this == rhs);
        }

        ///////////////////////////////////////////////////////////////////////

        const Type &Type::Invalid(void)
        {
            static const Type invalid { InvalidTypeID };

            return invalid;
        }

        ///////////////////////////////////////////////////////////////////////

        TypeID Type::GetID(void) const
        {
            return IsValid( ) ? m_id : InvalidTypeID;
        }

        TypeKey Type::GetKey(void) const
        {
            return IsValid( ) ? gDatabase.types[ m_id ].key : InvalidTypeKey;
        }

        ///////////////////////////////////////////////////////////////////////

        const Type::List &Type::GetTypes(void)
        {
            // GetTypes() is also the first reflection call in several startup
            // paths, so it must construct the database like Instance() does.
            // Returning an empty list here would silently skip type-driven
            // registries (asset types, script manifests) that run before the
            // first NLS_TYPEOF.
            auto *db = ReflectionDatabase::TryGet( );
            if (db == nullptr)
                db = &ReflectionDatabase::Instance( );
            return db->GetLiveTypes( );
        }

        ///////////////////////////////////////////////////////////////////////

        std::vector<Global> Type::GetGlobals(void)
        {
            std::vector<Global> globals;

            for (auto &global : gDatabase.globals)
                globals.emplace_back( global.second );

            return globals;
        }

        ///////////////////////////////////////////////////////////////////////

        const Global &Type::GetGlobal(const std::string &name)
        {
            return gDatabase.globals[ name ];
        }

        ///////////////////////////////////////////////////////////////////////

        std::vector<Function> Type::GetGlobalFunctions(void)
        {
            std::vector<Function> functions;

            for (auto &overload : gDatabase.globalFunctions)
            {
                for (auto &function : overload.second)
                {
                    functions.emplace_back( function.second );
                }
            }

            return functions;
        }

        ///////////////////////////////////////////////////////////////////////

        const Function &Type::GetGlobalFunction(const std::string &name)
        {
            return gDatabase.GetGlobalFunction( name );
        }

        ///////////////////////////////////////////////////////////////////////

        const Function &Type::GetGlobalFunction(
            const std::string &name, 
            const InvokableSignature &signature
        )
        {
            return gDatabase.GetGlobalFunction( name, signature );
        }

        ///////////////////////////////////////////////////////////////////////

        Type Type::GetFromName(const std::string &name)
        {
            const auto id = gDatabase.FindType(name);
            if (id == InvalidTypeID)
                return Invalid( );

            return { id };
        }

        ///////////////////////////////////////////////////////////////////////

        Type ResolveTypeByName(const char* name, bool isArray)
        {
            return ResolveTypeByID(ResolveTypeIDByName(name), isArray);
        }

        Type ResolveTypeByKey(TypeKey key, bool isArray)
        {
            return ResolveTypeByID(ResolveTypeIDByKey(key), isArray);
        }

        Type ResolveTypeByID(TypeID id, bool isArray)
        {
            return { id, isArray };
        }

        TypeKey MakeTypeKey(const char* stableName)
        {
            const auto normalizedName = NormalizeTypeLookupName(stableName);
            return normalizedName.empty( ) ? InvalidTypeKey : HashTypeKey(normalizedName.c_str( ));
        }

        TypeID ResolveTypeIDByName(const char* name)
        {
            return ResolveTypeIDByKey(MakeTypeKey(name));
        }

        TypeID ResolveTypeIDByKey(TypeKey key)
        {
            if (key == InvalidTypeKey)
                return InvalidTypeID;
            
            auto* db = ReflectionDatabase::TryGet( );
            if (db == nullptr)
                db = &ReflectionDatabase::Instance( );

            return db->FindType(key);
        }

        TypeID ResolveTypeIDByID(TypeID id)
        {
            return id;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::ListsEqual(const List &a, const List &b)
        {
            if (a.size( ) != b.size( ))
                return false;

            auto equal = true;

            for (size_t i = 0u, size = a.size( ); equal && i < size; ++i)
                equal = (a[ i ] == b[ i ]);

            return equal;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::IsValid(void) const
        {
            auto* db = ReflectionDatabase::TryGet( );
            return db != nullptr && db->IsAlive( m_id, m_generation );
        }

        ///////////////////////////////////////////////////////////////////////

        unsigned Type::GetGeneration(void) const
        {
            return m_generation;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::IsPrimitive(void) const
        {
            if (!IsValid( ))
                return false;
            return gDatabase.types[ m_id ].isPrimitive;
        }

        ///////////////////////////////////////////////////////////////////////

        std::uint32_t Type::GetSize(void) const
        {
            return IsValid( ) ? gDatabase.types[ m_id ].size : 0u;
        }

        bool Type::HasStringJsonCodec() const
        {
            return IsValid() && !m_isArray && gDatabase.types[m_id].readStringJson != nullptr;
        }

        bool Type::CanDeserializeScalarJson(const Json& value) const
        {
            if (!IsValid() || m_isArray) return false;
            const auto& data = gDatabase.types[m_id];
            const auto reader = data.readNumericJson ? data.readNumericJson : data.readStringJson;
            if (!reader) return false;
            try { (void)reader(value); return true; }
            catch (const std::exception&) { return false; }
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::IsFloatingPoint(void) const
        {
            if (!IsValid( ))
                return false;
            return gDatabase.types[ m_id ].isFloatingPoint;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::IsSigned(void) const
        {
            if (!IsValid( ))
                return false;
            return gDatabase.types[ m_id ].isSigned;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::IsEnum(void) const
        {
            if (!IsValid( ))
                return false;
            return gDatabase.types[ m_id ].isEnum;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::IsPointer(void) const
        {
            if (!IsValid( ))
                return false;
            return gDatabase.types[ m_id ].isPointer;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::IsClass(void) const
        {
            if (!IsValid( ))
                return false;
            return gDatabase.types[ m_id ].isClass;
        }

        bool Type::IsObject(void) const
        {
            return IsValid() && !IsArray() && gDatabase.types[m_id].isObject;
        }

        ///////////////////////////////////////////////////////////////////////

        TypeKind Type::GetKind(void) const
        {
            if (!IsValid( ))
                return TypeKind::Unknown;
            return gDatabase.types[ m_id ].kind;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::IsArray(void) const
        {
            return m_isArray;
        }

        ///////////////////////////////////////////////////////////////////////

        const std::string &Type::GetName(void) const
        {
            if (!IsValid( ))
                return gDatabase.types[ InvalidTypeID ].name;

            // Array spelling is precomputed in ClassifyTypes. Building it here
            // would allocate on every call, and the read path is lock-free after
            // Freeze so it cannot lazily cache either.
            return IsArray( )
                ? gDatabase.types[ m_id ].arrayName
                : gDatabase.types[ m_id ].name;
        }

        const MetaManager &Type::GetMeta(void) const
        {
            if (!IsValid( ))
                return gDatabase.types[ InvalidTypeID ].meta;
            return gDatabase.types[ m_id ].meta;
        }

        ///////////////////////////////////////////////////////////////////////

        void Type::Destroy(Variant &instance) const
        {
            if (!IsValid( ))
                return;

            auto &destructor = gDatabase.types[ m_id ].destructor;

            if (destructor.IsValid( ))
                destructor.Invoke( instance );
        }

        ///////////////////////////////////////////////////////////////////////

        Type Type::GetDecayedType(void) const
        {
            if (!IsValid( ))
                return Type::Invalid( );

            if (!IsPointer( ))
                return Type( m_id, false, m_generation );

            std::string typeName = GetName( );
            constexpr std::string_view constPrefix = "const ";
            if (typeName.rfind( constPrefix, 0 ) == 0)
                typeName.erase( 0, constPrefix.size( ) );

            while (!typeName.empty( ) && typeName.back( ) == '*')
            {
                typeName.pop_back( );
                while (!typeName.empty( ) && std::isspace( static_cast<unsigned char>(typeName.back( )) ))
                    typeName.pop_back( );
            }

            return Type::GetFromName( typeName );

        }

        ///////////////////////////////////////////////////////////////////////

        Type Type::GetArrayType(void) const
        {
            if (!IsValid( ))
                return Type::Invalid( );
            return Type( m_id, false );
        }

        ///////////////////////////////////////////////////////////////////////

        const Enum &Type::GetEnum(void) const
        {
            if (!IsValid( ))
                return gDatabase.types[ InvalidTypeID ].enumeration;
            return gDatabase.types[ m_id ].enumeration;
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::TryParseScalar(const std::string_view text, Variant &value) const
        {
            switch (GetKind( ))
            {
            case TypeKind::Enum:
                value = GetEnum( ).GetValue( std::string( text ) );
                return value.IsValid( );
            case TypeKind::Bool:
                if (text == "true" || text == "1")
                    value = Variant( true );
                else if (text == "false" || text == "0")
                    value = Variant( false );
                else
                    return false;
                return true;
            case TypeKind::String:
                value = Variant( std::string( text ) );
                return true;
            case TypeKind::Float:
                if (GetSize( ) == 4u)
                {
                    float parsed = 0.0f;
                    if (!ParseFloatingPoint( text, parsed ))
                        return false;
                    value = Variant( parsed );
                    return true;
                }
                if (GetSize( ) == 8u)
                {
                    double parsed = 0.0;
                    if (!ParseFloatingPoint( text, parsed ))
                        return false;
                    value = Variant( parsed );
                    return true;
                }
                return false;
            case TypeKind::SignedInteger:
            {
                int64_t parsed = 0;
                const auto result = std::from_chars( text.data( ), text.data( ) + text.size( ), parsed );
                if (result.ec != std::errc( ) || result.ptr != text.data( ) + text.size( ))
                    return false;
                switch (GetSize( ))
                {
                case 1u:
                    if (!std::in_range<int8_t>( parsed ))
                        return false;
                    value = Variant( static_cast<int8_t>( parsed ) );
                    return true;
                case 2u:
                    if (!std::in_range<int16_t>( parsed ))
                        return false;
                    value = Variant( static_cast<int16_t>( parsed ) );
                    return true;
                case 4u:
                    if (!std::in_range<int32_t>( parsed ))
                        return false;
                    value = Variant( static_cast<int32_t>( parsed ) );
                    return true;
                case 8u:
                    value = Variant( parsed );
                    return true;
                default:
                    return false;
                }
            }
            case TypeKind::UnsignedInteger:
            {
                uint64_t parsed = 0u;
                const auto result = std::from_chars( text.data( ), text.data( ) + text.size( ), parsed );
                if (result.ec != std::errc( ) || result.ptr != text.data( ) + text.size( ))
                    return false;
                switch (GetSize( ))
                {
                case 1u:
                    if (!std::in_range<uint8_t>( parsed ))
                        return false;
                    value = Variant( static_cast<uint8_t>( parsed ) );
                    return true;
                case 2u:
                    if (!std::in_range<uint16_t>( parsed ))
                        return false;
                    value = Variant( static_cast<uint16_t>( parsed ) );
                    return true;
                case 4u:
                    if (!std::in_range<uint32_t>( parsed ))
                        return false;
                    value = Variant( static_cast<uint32_t>( parsed ) );
                    return true;
                case 8u:
                    value = Variant( parsed );
                    return true;
                default:
                    return false;
                }
            }
            default:
                return false;
            }
        }

        ///////////////////////////////////////////////////////////////////////

        std::string Type::FormatScalar(const Variant &value) const
        {
            if (!IsValid( ) || !value.IsValid( ) || value.GetType( ) != *this)
                return {};

            switch (GetKind( ))
            {
            case TypeKind::Bool:
                return value.GetValue<bool>( ) ? "true" : "false";
            case TypeKind::String:
                return value.GetValue<std::string>( );
            case TypeKind::Enum:
                return GetEnum( ).GetKey( Argument( value ) );
            case TypeKind::Float:
            {
                char buffer[64] { };
                if (GetSize( ) == 4u)
                {
                    const auto result = std::to_chars( buffer, buffer + sizeof( buffer ), value.GetValue<float>( ) );
                    return std::string( buffer, result.ptr );
                }
                if (GetSize( ) == 8u)
                {
                    const auto result = std::to_chars( buffer, buffer + sizeof( buffer ), value.GetValue<double>( ) );
                    return std::string( buffer, result.ptr );
                }
                return {};
            }
            case TypeKind::SignedInteger:
                switch (GetSize( ))
                {
                case 1u: return std::to_string( value.GetValue<int8_t>( ) );
                case 2u: return std::to_string( value.GetValue<int16_t>( ) );
                case 4u: return std::to_string( value.GetValue<int32_t>( ) );
                case 8u: return std::to_string( value.GetValue<int64_t>( ) );
                default: return {};
                }
            case TypeKind::UnsignedInteger:
                switch (GetSize( ))
                {
                case 1u: return std::to_string( value.GetValue<uint8_t>( ) );
                case 2u: return std::to_string( value.GetValue<uint16_t>( ) );
                case 4u: return std::to_string( value.GetValue<uint32_t>( ) );
                case 8u: return std::to_string( value.GetValue<uint64_t>( ) );
                default: return {};
                }
            default:
                return {};
            }
        }

        ///////////////////////////////////////////////////////////////////////

        namespace
        {
            // Builds the transitive ancestor list once per type: breadth-first
            // over the declared base edges plus the ReflectionBase fallback
            // edge. The list excludes the type itself and is cached on its
            // TypeData, so repeated ancestry queries never allocate.
            const std::vector<Type> &AncestorsOf(const Type &type)
            {
                auto &data = gDatabase.types[ type.GetID( ) ];
                if (data.allBasesBuilt)
                    return data.allBases;

                std::vector<Type> result;
                std::vector<Type> visited { type };
                std::vector<Type> frontier { type };
                for (size_t index = 0; index < frontier.size( ); ++index)
                {
                    for (const auto &base : frontier[ index ].GetBaseClasses( ))
                    {
                        if (std::find( visited.begin( ), visited.end( ), base ) != visited.end( ))
                            continue;
                        visited.push_back( base );
                        result.push_back( base );
                        frontier.push_back( base );
                    }

                    const auto reflectedBase = frontier[ index ].GetReflectedBaseType( );
                    if (reflectedBase.IsValid( ) &&
                        std::find( visited.begin( ), visited.end( ), reflectedBase ) == visited.end( ))
                    {
                        visited.push_back( reflectedBase );
                        result.push_back( reflectedBase );
                        frontier.push_back( reflectedBase );
                    }
                }

                data.allBases = std::move( result );
                data.allBasesBuilt = true;
                return data.allBases;
            }
        }

        bool Type::DerivesFrom(const Type &other) const
        {
            if (!IsValid( ) || !other.IsValid( ) || *this == other)
                return false;

            const auto &ancestors = AncestorsOf( *this );
            return std::find( ancestors.begin( ), ancestors.end( ), other ) != ancestors.end( );
        }

        ///////////////////////////////////////////////////////////////////////

        Type Type::GetReflectedBaseType(void) const
        {
            if (!IsValid( ))
                return Type( );

            const auto reflectedBaseKey = GetReflectedBaseKey( );
            if (reflectedBaseKey == InvalidTypeKey)
                return Type( );

            const auto reflectedBaseId = gDatabase.FindType( reflectedBaseKey );
            return reflectedBaseId == InvalidTypeID ? Type( ) : Type( reflectedBaseId );
        }

        ///////////////////////////////////////////////////////////////////////

        bool Type::IsA(const Type &other) const
        {
            return *this == other || DerivesFrom( other );
        }

        ///////////////////////////////////////////////////////////////////////

        TypeKey Type::GetReflectedBaseKey() const
        {
            return IsValid() ? gDatabase.types[m_id].reflectedBaseKey : InvalidTypeKey;
        }

        const void* Type::CastToReflectedBase(const Variant& value, const TypeKey base) const
        {
            if (!IsValid() || IsArray() || value.GetType() != *this)
                return nullptr;

            const auto& data = gDatabase.types[m_id];
            if (data.reflectedBaseKey != base || !data.castToReflectedBase)
                return nullptr;
            const auto* object = value.m_base->GetObjectPointer();
            return data.castToReflectedBase(object ? static_cast<const void*>(object) : value.getPtr(), object != nullptr);
        }

        const Type::Set &Type::GetBaseClasses(void) const
        {
            if (!IsValid( ))
                return gDatabase.types[ InvalidTypeID ].baseClasses;
            return gDatabase.types[ m_id ].baseClasses;
        }

        ///////////////////////////////////////////////////////////////////////

        const Type::Set &Type::GetDerivedClasses(void) const
        {
            if (!IsValid( ))
                return gDatabase.types[ InvalidTypeID ].derivedClasses;
            return gDatabase.types[ m_id ].derivedClasses;
        }

        ///////////////////////////////////////////////////////////////////////

        std::vector<Type> Type::GetBaseTypes(const bool transitive) const
        {
            if (!IsValid( ))
                return {};

            if (transitive)
                return AncestorsOf( *this );

            // Direct edges only: the declared bases plus the ReflectionBase
            // fallback, which is an inheritance edge even without a C++ base.
            std::vector<Type> result;
            for (const auto &base : GetBaseClasses( ))
                result.push_back( base );

            const auto reflectedBase = GetReflectedBaseType( );
            if (reflectedBase.IsValid( ) &&
                std::find( result.begin( ), result.end( ), reflectedBase ) == result.end( ))
            {
                result.push_back( reflectedBase );
            }
            return result;
        }

        ///////////////////////////////////////////////////////////////////////

        std::vector<Type> Type::GetDerivedTypes(const bool transitive) const
        {
            std::vector<Type> result;
            if (!IsValid( ))
                return result;

            std::vector<Type> visited { *this };
            std::vector<Type> frontier { *this };
            const auto push = [&](const Type &derived)
            {
                if (!derived.IsValid( ) ||
                    std::find( visited.begin( ), visited.end( ), derived ) != visited.end( ))
                    return false;
                visited.push_back( derived );
                result.push_back( derived );
                return true;
            };

            for (size_t index = 0; index < frontier.size( ); ++index)
            {
                for (const auto &derived : frontier[ index ].GetDerivedClasses( ))
                    if (push( derived ) && transitive)
                        frontier.push_back( derived );

                // Children that declare this type through ReflectionBase have
                // no C++ base edge, so the reverse index supplies them.
                if (const auto *reflected = gDatabase.FindReflectedDerived( frontier[ index ].GetKey( ) ))
                {
                    for (const TypeID id : *reflected)
                    {
                        const Type derived( id );
                        if (push( derived ) && transitive)
                            frontier.push_back( derived );
                    }
                }
            }
            return result;
        }

        ///////////////////////////////////////////////////////////////////////

        std::vector<Constructor> Type::GetConstructors(void) const
        {
            if (!IsValid( ))
                return {};

            auto &handle = gDatabase.types[ m_id ].constructors;

            std::vector<Constructor> constructors;

            for (auto &constructor : handle)
                constructors.emplace_back( constructor.second );

            return constructors;
        }

        ///////////////////////////////////////////////////////////////////////

        std::vector<Constructor> Type::GetDynamicConstructors(void) const
        {
            if (!IsValid( ))
                return {};

            auto &handle = gDatabase.types[ m_id ].dynamicConstructors;

            std::vector<Constructor> constructors;

            for (auto &constructor : handle)
                constructors.emplace_back( constructor.second );

            return constructors;
        }

        ///////////////////////////////////////////////////////////////////////

        const Constructor &Type::GetConstructor(
            const InvokableSignature &signature
        ) const
        {
            if (!IsValid( ))
                return Constructor::Invalid( );
            return gDatabase.types[ m_id ].GetConstructor( signature );
        }

        ///////////////////////////////////////////////////////////////////////

        const Constructor &Type::GetDynamicConstructor(
            const InvokableSignature &signature
        ) const
        {
            if (!IsValid( ))
                return Constructor::Invalid( );
            return gDatabase.types[ m_id ].GetDynamicConstructor( signature );
        }

        ///////////////////////////////////////////////////////////////////////

        const Constructor &Type::GetArrayConstructor(void) const
        {
            if (!IsValid( ))
                return Constructor::Invalid( );
            return gDatabase.types[ m_id ].arrayConstructor;
        }

        ///////////////////////////////////////////////////////////////////////

        const Destructor &Type::GetDestructor(void) const
        {
            if (!IsValid( ))
                return Destructor::Invalid( );
            return gDatabase.types[ m_id ].destructor;
        }

        ///////////////////////////////////////////////////////////////////////

        std::vector<Method> Type::GetMethods(void) const
        {
            if (!IsValid( ))
                return {};

            std::vector<Method> methods;

            auto &handle = gDatabase.types[ m_id ].methods;

            for (auto &overload : handle)
            {
                for (auto &method : overload.second)
                {
                    methods.emplace_back( method.second );
                }
            }

            return methods;
        }

        ///////////////////////////////////////////////////////////////////////

        const Method &Type::GetMethod(const std::string &name) const
        {
            if (!IsValid( ))
                return Method::Invalid( );
            return gDatabase.types[ m_id ].GetMethod( name );
        }

        ///////////////////////////////////////////////////////////////////////

        const Method &Type::GetMethod(
            const std::string &name, 
            const InvokableSignature &signature
        ) const
        {
            if (!IsValid( ))
                return Method::Invalid( );
            return gDatabase.types[ m_id ].GetMethod( name, signature );
        }

        ///////////////////////////////////////////////////////////////////////

        const std::vector<Function> &Type::GetStaticMethods(void) const
        {
            static const std::vector<Function> empty;
            if (!IsValid( ))
                return empty;

            auto &data = gDatabase.types[ m_id ];
            if (!data.allStaticMethodsBuilt)
            {
                std::vector<Function> methods;
                for (auto &overload : data.staticMethods)
                {
                    for (auto &method : overload.second)
                        methods.emplace_back( method.second );
                }
                data.allStaticMethods = std::move( methods );
                data.allStaticMethodsBuilt = true;
            }
            return data.allStaticMethods;
        }

        ///////////////////////////////////////////////////////////////////////

        const Function &Type::GetStaticMethod(const std::string &name) const
        {
            if (!IsValid( ))
                return Function::Invalid( );
            return gDatabase.types[ m_id ].GetStaticMethod( name );
        }

        ///////////////////////////////////////////////////////////////////////

        const Function &Type::GetStaticMethod(
            const std::string &name, 
            const InvokableSignature &signature
        ) const
        {
            if (!IsValid( ))
                return Function::Invalid( );
            return gDatabase.types[ m_id ].GetStaticMethod( name, signature );
        }

        ///////////////////////////////////////////////////////////////////////

        const std::vector<Field> &Type::GetFields(void) const
        {
            if (!IsValid( ))
                return gDatabase.types[ InvalidTypeID ].fields;

            return gDatabase.types[ m_id ].fields;
        }

        ///////////////////////////////////////////////////////////////////////

        namespace
        {
            // Collects the fields of `type`, then those of its base classes, with
            // base classes preceding the derived ones. Order matters: a schema or a
            // browse tree that lists fields should see them the way an instance
            // lays them out, and a derived field that shadows a base field has to
            // appear after the one it shadows.
            void CollectFieldsWithBases(const Type& type, std::vector<Field>& out,
                                        std::vector<Type>& visited)
            {
                if (!type.IsValid( ))
                    return;
                for (const auto& base : type.GetBaseClasses( ))
                {
                    if (std::find(visited.begin( ), visited.end( ), base) != visited.end( ))
                        continue;
                    visited.push_back(base);
                    CollectFieldsWithBases(base, out, visited);
                }

                // `ReflectionBase` is the generated cast/ownership boundary
                // used by reflected wrappers such as BuiltinAsset<T>. A type
                // with no own fields may have no generated C++ base edge, even
                // though TypeInfo still records that reflected base. Include
                // that boundary as a fallback so empty derived assets inherit
                // the common fields (for example Asset::name) as well.
                const auto reflectedBaseKey = type.GetReflectedBaseKey( );
                if (reflectedBaseKey != InvalidTypeKey)
                {
                    const auto reflectedBaseId = gDatabase.FindType(reflectedBaseKey);
                    const Type reflectedBase(reflectedBaseId);
                    if (reflectedBase.IsValid( ) &&
                        std::find(visited.begin( ), visited.end( ), reflectedBase) == visited.end( ))
                    {
                        visited.push_back(reflectedBase);
                        CollectFieldsWithBases(reflectedBase, out, visited);
                    }
                }
                const auto& own = type.GetFields( );
                // push_back rather than insert: Field deletes its copy assignment
                // (inherited from MetaContainer), so a range insert is ill-formed
                // even though copy construction is fine.
                for (const auto& field : own)
                    out.push_back(field);
            }
        }

        const std::vector<Field> &Type::GetAllFields(void) const
        {
            static const std::vector<Field> empty;
            if (!IsValid( ))
                return empty;

            auto &data = gDatabase.types[ m_id ];
            if (!data.allFieldsBuilt)
            {
                // Seed the visited set with this type so a malformed base graph
                // cannot fold the type back into its own ancestor walk.
                std::vector<Field> fields;
                std::vector<Type> visited;
                visited.push_back( *this );
                CollectFieldsWithBases( *this, fields, visited );
                data.allFields = std::move( fields );
                data.allFieldsBuilt = true;
            }
            return data.allFields;
        }

        ///////////////////////////////////////////////////////////////////////

        const Field &Type::GetField(const std::string &name) const
        {
            if (!IsValid( ))
                return Field::Invalid( );
            return gDatabase.types[ m_id ].GetField( name );
        }

        ///////////////////////////////////////////////////////////////////////

        std::vector<Global> Type::GetStaticFields(void) const
        {
            if (!IsValid( ))
                return {};
            return gDatabase.types[ m_id ].staticFields;
        }

        ///////////////////////////////////////////////////////////////////////

        const Global &Type::GetStaticField(const std::string &name) const
        {
            if (!IsValid( ))
                return Global::Invalid( );
            return gDatabase.types[ m_id ].GetStaticField( name );
        }

        ///////////////////////////////////////////////////////////////////////

        Json Type::SerializeJson(const Variant& instance, bool invokeHook, bool (*includeField)(const Field&)) const
        {
            NLS_ASSERT(
                *this == instance.GetType( ),
                "Serializing incompatible variant instance.\n"
                "Got '%s', expected '%s'",
                instance.GetType( ).GetName( ).c_str( ),
                GetName( ).c_str( )
            );

            if (m_isArray)
            {
                Json::array array;

                auto wrapper = instance.GetArray( );
                auto size = wrapper.Size( );

                for (size_t i = 0; i < size; ++i)
                {
                    auto value = wrapper.GetValue( i );

                    array.emplace_back(value.GetType().SerializeJson(value, invokeHook, includeField));
                }

                return array;
            }

            if (const auto writer = gDatabase.types[m_id].writeStringJson)
                return writer(instance);

            if (const auto writer = gDatabase.types[m_id].writeNumericJson)
                return writer(instance);

            auto &meta = GetMeta( );
            auto isEnum = IsEnum( );

            // number, or non-associative enum
            if (isEnum && meta.HasTag("SerializeAsNumber"))
                return SerializeNumericEnum(GetEnum(), instance);
            // associative enum value
            if (isEnum)
            {
                return GetEnum( ).GetKey( instance );
            }

            if (*this == NLS_TYPEOF( std::string ))
            {
                return { instance.ToString( ) };
            }
            
            Json::object object { };

            const auto inheritedFields = GetReflectedBaseKey() == InvalidTypeKey
                ? std::vector<Field>{} : GetAllFields();
            const auto& fields = inheritedFields.empty() ? gDatabase.types[m_id].fields : inheritedFields;

            for (auto &field : fields)
            {
                if (includeField && !includeField(field))
                    continue;
                auto value = field.GetValue(instance);
                auto json = value.GetType().SerializeJson(value, true, includeField);

                value.m_base->OnSerialize( const_cast<Json::object&>( json.object_items( ) ) );

                object[ field.GetName( ) ] = json;
            }

            if (invokeHook)
                instance.m_base->OnSerialize( object );

            return object;
        }

        ///////////////////////////////////////////////////////////////////////

        Json Type::SerializeJson(const Variant &instance, SerializationGetterOverride getterOverride, bool invokeHook) const
        {
            NLS_ASSERT(
                *this == instance.GetType( ),
                "Serializing incompatible variant instance.\n"
                "Got '%s', expected '%s'",
                instance.GetType( ).GetName( ).c_str( ),
                GetName( ).c_str( )
            );

            if (IsArray( ))
            {
                Json::array array;

                auto wrapper = instance.GetArray( );
                auto size = wrapper.Size( );

                for (size_t i = 0; i < size; ++i)
                {
                    auto value = wrapper.GetValue( i );

                    array.emplace_back( 
                        value.GetType( ).SerializeJson( value, invokeHook )
                    );
                }

                return array;
            }

            if (const auto writer = gDatabase.types[m_id].writeStringJson)
                return writer(instance);

            if (const auto writer = gDatabase.types[m_id].writeNumericJson)
                return writer(instance);

            auto &meta = GetMeta( );
            auto isEnum = IsEnum( );

            // number, or non-associative enum
            if (isEnum && meta.HasTag("SerializeAsNumber"))
                return SerializeNumericEnum(GetEnum(), instance);
            // associative enum value
            if (isEnum)
            {
                return GetEnum( ).GetKey( instance );
            }

            if (*this == NLS_TYPEOF( std::string ))
            {
                return { instance.ToString( ) };
            }
            
            Json::object object { };

            const auto inheritedFields = GetReflectedBaseKey() == InvalidTypeKey
                ? std::vector<Field>{} : GetAllFields();
            const auto& fields = inheritedFields.empty() ? gDatabase.types[m_id].fields : inheritedFields;

            for (auto &field : fields)
            {
                auto value = getterOverride( instance, field );

                auto json = value.SerializeJson( );

                value.m_base->OnSerialize( const_cast<Json::object&>( json.object_items( ) ) );

                object[ field.GetName( ) ] = json;
            }

            if (invokeHook)
                instance.m_base->OnSerialize( object );

            return object;
        }

        ///////////////////////////////////////////////////////////////////////

        Variant Type::DeserializeJson(const Json &value) const
        {
            auto &ctor = GetConstructor( );

            NLS_ASSERT( ctor.IsValid( ),
                "Serialization requires a default constructor.\nWith type '%s'.",
                GetName( ).c_str( )
            );

            return DeserializeJson( value, ctor );
        }

        ///////////////////////////////////////////////////////////////////////

        Variant Type::DeserializeJson(const Json &value, const Constructor &ctor) const
        {
            // array types get special care
            if (IsArray( ))
            {
                auto nonArrayType = GetArrayType( );
                auto arrayCtor = GetArrayConstructor( );

                NLS_ASSERT( arrayCtor.IsValid( ),
                    "Type '%s' does not have an array constructor.\n"
                    "Makes sure it is enabled with the meta property 'EnableArrayType'.",
                    nonArrayType.GetName( ).c_str( )
                );

                auto instance = arrayCtor.Invoke( );
                auto wrapper = instance.GetArray( );

                size_t i = 0;

                for (auto &item : value.array_items( ))
                {
                    wrapper.Insert( 
                        i++, 
                        nonArrayType.DeserializeJson( item, ctor ) 
                    );
                }

                return instance;
            }
            else if (const auto reader = gDatabase.types[m_id].readStringJson)
            {
                return reader(value);
            }
            // The native type's registration owns its checked conversion.
            else if (IsPrimitive( ))
            {
                const auto reader = gDatabase.types[m_id].readNumericJson;
                if (!reader) throw std::invalid_argument("Reflected numeric type has no JSON conversion.");
                return reader(value);
            }
            else if (IsEnum( ))
            {
                // number literal
                if (value.native().is_number_unsigned())
                    return GetEnum().FromBits(value.native().get<uint64_t>());
                if (value.native().is_number_integer())
                    return GetEnum().FromBits(static_cast<uint64_t>(value.native().get<int64_t>()));

                // associative value
                auto enumValue = GetEnum( ).GetValue( value.string_value( ) );

                // make sure we can find the key
                if (enumValue.IsValid( ))
                    return enumValue;
                
                // use the default value as we couldn't find the key
                return TypeCreator::Create( *this );
            }
            else if (*this == NLS_TYPEOF( std::string ))
            {
                return { value.string_value( ) };
            }

            // @@@TODO: forward arguments to constructor
            auto instance = ctor.Invoke( );

            DeserializeJson( instance, value );

            return instance;
        }

        ///////////////////////////////////////////////////////////////////////

    void Type::DeserializeJson(Variant &instance, const Json &value) const
    {
	    if (IsArray() || IsPrimitive() || IsEnum() || HasStringJsonCodec() || *this == NLS_TYPEOF(std::string))
	    {
	        auto decoded = DeserializeJson(value);
	        if (!instance.AssignFrom(decoded))
	            throw std::invalid_argument("Cannot assign decoded value to reflected type '" + GetName() + "'.");
	        return;
	    }

        const auto inheritedFields = GetReflectedBaseKey() == InvalidTypeKey
            ? std::vector<Field>{} : GetAllFields();
        const auto& fields = inheritedFields.empty() ? gDatabase.types[m_id].fields : inheritedFields;
        const auto& serializedFields = value.object_items();

            for (auto &field : fields)
            {
                auto fieldType = field.GetType( );

                NLS_ASSERT( fieldType.IsValid( ),
                    "Unknown type for field '%s' in base type '%s'. Is this type reflected?",
                    fieldType.GetName( ).c_str( ),
                    GetName( ).c_str( )
                );

                auto sourceField = serializedFields.find(field.GetName());
                if (sourceField == serializedFields.end())
                {
                    if (const auto* previousName = field.GetMeta().GetProperty<FormerlySerializedAs>())
                        sourceField = serializedFields.find(previousName->name);
                }

                if (sourceField != serializedFields.end() && !sourceField->second.is_null())
                {
                    const auto& fieldData = sourceField->second;
                    auto fieldValue = fieldType.DeserializeJson( fieldData );

                    fieldValue.m_base->OnDeserialize( fieldData );

                    field.SetValue( instance, fieldValue );
                }
            }

        instance.m_base->OnDeserialize( value );
    }
}
