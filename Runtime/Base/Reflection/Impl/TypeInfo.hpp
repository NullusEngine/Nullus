/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** TypeInfo.hpp
** --------------------------------------------------------------------------*/

#pragma once

#include "../../Common/Compiler.h"
#include "../TypeData.h"
#include "../TypeID.h"

#include <cmath>
#include <limits>
#include <stdexcept>

#if defined(COMPILER_MSVC)

#pragma warning(push)

// unused template parameters
#pragma warning(disable : 4544)

#endif

namespace NLS::meta
{
        template<typename T>
        bool TypeInfo<T>::Defined = false;

        template<typename T>
        void TypeInfo<T>::Register(
            TypeID id, 
            TypeData &data, 
            bool beingDefined
        )
        {
            // already defined
            if (id == Type::Invalid( ).GetID( ))
                return;

            TypeIDs<T>::ID = id;
        
            typedef typename std::remove_pointer< typename std::decay<T>::type >::type Decayed;

            if constexpr (!std::is_void_v< typename std::decay<T>::type >)
                data.size = static_cast<std::uint32_t>(sizeof(typename std::decay<T>::type));

            data.isClass = std::is_class< Decayed >::value;
            data.isObject = std::is_convertible_v<std::add_pointer_t<T>, NLS::Object*>;
            data.isEnum = std::is_enum< Decayed >::value;
            data.isPointer = std::is_pointer< T >::value;
            data.isPrimitive = std::is_arithmetic< Decayed >::value;
            data.isFloatingPoint = std::is_floating_point< Decayed >::value;
            data.isSigned = std::is_signed< Decayed >::value;
            if constexpr (std::is_arithmetic_v<T>)
            {
                data.writeNumericJson = [](const Variant& source) -> Json
                {
                    const auto value = source.GetValue<T>();
                    if constexpr (std::is_same_v<T, bool>) return Json(value);
                    else if constexpr (std::is_integral_v<T> && std::is_signed_v<T>)
                        return Json(static_cast<int64_t>(value));
                    else if constexpr (std::is_integral_v<T>)
                        return Json(static_cast<uint64_t>(value));
                    else return Json(static_cast<double>(value));
                };
                data.readNumericJson = [](const Json& json) -> Variant
                {
                    const auto& value = json.native();
                    if constexpr (std::is_same_v<T, bool>)
                    {
                        if (!value.is_boolean()) throw std::invalid_argument("Expected a boolean value.");
                        return Variant(value.get<bool>());
                    }
                    else if constexpr (std::is_integral_v<T>)
                    {
                        if (value.is_number_unsigned())
                        {
                            const auto number = value.get<uint64_t>();
                            if (number > static_cast<uint64_t>((std::numeric_limits<T>::max)()))
                                throw std::out_of_range("Integer value exceeds its reflected type.");
                            return Variant(static_cast<T>(number));
                        }
                        if (value.is_number_integer())
                        {
                            const auto number = value.get<int64_t>();
                            if constexpr (std::is_unsigned_v<T>)
                            {
                                if (number < 0 || static_cast<uint64_t>(number) > (std::numeric_limits<T>::max)())
                                    throw std::out_of_range("Integer value exceeds its reflected type.");
                            }
                            else if (number < (std::numeric_limits<T>::min)() || number > (std::numeric_limits<T>::max)())
                                throw std::out_of_range("Integer value exceeds its reflected type.");
                            return Variant(static_cast<T>(number));
                        }
                        if (value.is_number_float())
                        {
                            const auto number = value.get<double>();
                            constexpr double maxExactInteger = 9007199254740992.0;
                            if (std::isfinite(number) && std::trunc(number) == number &&
                                std::abs(number) <= maxExactInteger &&
                                number >= static_cast<double>((std::numeric_limits<T>::lowest)()) &&
                                number <= static_cast<double>((std::numeric_limits<T>::max)()))
                                return Variant(static_cast<T>(number));
                        }
                        throw std::invalid_argument("Expected an exactly representable integer value.");
                    }
                    else
                    {
                        if (!value.is_number()) throw std::invalid_argument("Expected a numeric value.");
                        const auto number = value.get<double>();
                        if (!std::isfinite(number) || std::abs(number) > (std::numeric_limits<T>::max)())
                            throw std::out_of_range("Numeric value exceeds its reflected type.");
                        return Variant(static_cast<T>(number));
                    }
                };
            }
            if constexpr (requires(const T& source, std::string_view text)
                { typename T::ReflectionStringCodec; source.ToString(); T::TryParse(text); })
            {
                data.writeStringJson = [](const Variant& source) -> Json
                {
                    return Json(source.GetValue<T>().ToString());
                };
                data.readStringJson = [](const Json& source) -> Variant
                {
                    if (!source.is_string()) throw std::invalid_argument("Expected a string value.");
                    auto value = T::TryParse(source.string_value());
                    if (!value) throw std::invalid_argument("Invalid reflected string value.");
                    return Variant(std::move(*value));
                };
            }
        
            if (beingDefined)
            {
            if constexpr (requires { typename T::ReflectionBase; })
            {
                using Base = typename T::ReflectionBase;
                if constexpr (!std::is_same_v<T, Base> && !std::is_abstract_v<T> &&
                    std::is_convertible_v<T*, Base*>)
                {
                    data.reflectedBaseKey = GetStaticTypeKey<Base>();
                    data.castToReflectedBase = [](const void* address, const bool isObjectPointer) -> const void*
                    {
                        if (isObjectPointer)
                        {
                            if constexpr (std::is_base_of_v<NLS::Object, T>)
                                return static_cast<const Base*>(dynamic_cast<const T*>(static_cast<const NLS::Object*>(address)));
                            return nullptr;
                        }
                        return static_cast<const Base*>(static_cast<const T*>(address));
                    };
                }
            }
                addDefaultConstructor( data );

                applyTrivialAttributes( data );
                applyArrayAttributes( data );
            }
        }

        template<typename T>
        template<typename U>
        void TypeInfo<T>::addDefaultConstructor(
                TypeData &data, 
                typename std::enable_if< 
                    !IsMetaDefaultConstructible(U)
                >::type*
            )
        {
            // do nothing
        }

        template<typename T>
        template<typename U>
        void TypeInfo<T>::addDefaultConstructor(
                TypeData &data, 
                typename std::enable_if<
                    IsMetaDefaultConstructible(U)
                    && std::is_move_constructible<U>::value
                >::type*
            )
        {
            // add the good 'ol default constructor
            data.AddConstructor<T, false, false>( { } );

             // add the good 'ol dynamic default constructor
            data.AddConstructor<T, true, false>( { } );
        }

        template<typename T>
        template<typename U>
        void TypeInfo<T>::addDefaultConstructor(
                TypeData &data,
                typename std::enable_if<
                    IsMetaDefaultConstructible(U)
                    && !std::is_move_constructible<U>::value
                >::type*
            )
        {
            // engine-style Object instances are identity objects and are not
            // returned by value from reflection constructors. They can still
            // be dynamically produced and wrapped as object pointers.
            data.AddConstructor<T, true, std::is_base_of<NLS::Object, T>::value>( { } );
        }

        template<typename T>
        template<typename U>
        void TypeInfo<T>::applyTrivialAttributes(
            TypeData &data, 
            typename std::enable_if< 
                !std::is_trivial<U>::value 
            >::type*
        )
        {
            // do nothing
        }

        template<typename T>
        template<typename U>
        void TypeInfo<T>::applyTrivialAttributes(
            TypeData &data, 
            typename std::enable_if< 
                std::is_trivial<U>::value 
            >::type*
        )
        {
            data.SetDestructor<T>( );
        }

        template<typename T>
        template<typename U>
        void TypeInfo<T>::applyArrayAttributes(
            TypeData &data,
            typename std::enable_if<
                !std::is_void<U>::value
                && !std::is_abstract<U>::value
                && std::is_copy_constructible<U>::value
                && std::is_copy_assignable<U>::value
            >::type*
        )
        {
            data.SetArrayConstructor<T>( );
        }

        template<typename T>
        template<typename U>
        void TypeInfo<T>::applyArrayAttributes(
            TypeData &data,
            typename std::enable_if<
                std::is_void<U>::value
                || std::is_abstract<U>::value
                || !std::is_copy_constructible<U>::value
                || !std::is_copy_assignable<U>::value
            >::type*
        )
        {
            (void)data;
        }
}

#if defined(COMPILER_MSVC)

#pragma warning(pop)

#endif
