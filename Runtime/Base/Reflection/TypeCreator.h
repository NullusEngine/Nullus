/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** TypeCreator.h
** --------------------------------------------------------------------------*/

#pragma once

#include "Variant.h"

#include <memory>
#include <utility>

namespace NLS::meta
{
    class TypeCreator
    {
    public:
        // Keeps an Object alive while its Variant borrows it. For reflected
        // value types the Variant itself owns the value, as before.
        class Instance
        {
        public:
            Instance() = default;
            Instance(const Instance&) = delete;
            Instance& operator=(const Instance&) = delete;
            Instance(Instance&&) = default;
            Instance& operator=(Instance&& other)
            {
                if (this != &other)
                {
                    m_value = Variant();
                    m_object = std::move(other.m_object);
                    m_value = std::move(other.m_value);
                }
                return *this;
            }

            Variant& Value() & { return m_value; }
            const Variant& Value() const & { return m_value; }
            Variant&& Value() && = delete;

        private:
            friend class TypeCreator;
            std::unique_ptr<NLS::Object> m_object;
            Variant m_value;
        };

        /** @brief Instantiates an instance of the given type with the given
         *         constructor signature. NOTE: it is much faster to cache
         *         the appropriate constructor first, then call
         *         Invoke( ) manually.
         *  @param arguments List of arguments to forward to the
         *                   type constructor.
         *  @return Variant representing the newly created type instance.
         */
        static Variant CreateVariadic(const Type &type, const ArgumentList &arguments);

            /** @brief Same as CreateVariadic( ), except it uses the dynamic
             *         constructor and returns the class pointer type.
             *  @param arguments List of arguments to forward to the
             *                   type constructor.
             *  @return Variant representing a pointer to the newly
             *          created type instance. NOTE: client is responsible for
             *          memory management, either through type.Destroy( ) or
             *          directly calling the underlying pointer's deconstructor
             */
        static Variant CreateDynamicVariadic(const Type &type, const ArgumentList &arguments);

        /** @brief Creates a default-constructed Object with explicit ownership.
         *  Returns null for non-Object types or types without a dynamic default constructor.
         *  The caller remains responsible for the Object's thread and cleanup rules.
         */
        static NLS_BASE_API std::unique_ptr<NLS::Object> CreateOwnedObject(const Type &type);

        /** @brief Creates a reflected default value or an explicitly owned Object. */
        static NLS_BASE_API Instance CreateInstance(const Type &type);

            /** @brief Instantiates an instance of the type with the given
             *         constructor signature. NOTE: it is much faster to cache
             *         the appropriate constructor first, then call
             *         Invoke( ) manually.
             *  @param args List of arguments to forward to the
             *                   type constructor.
             *  @return Variant representing the newly created type instance.
             */
        template<typename ...Args>
        static Variant Create(const Type &type, Args &&...args);

            /** @brief Same as Create( ), except it uses the dynamic
              *         constructor and returns the class pointer type.
              * @param args List of arguments to forward to the
              *                   type constructor.
              * @return Variant representing a pointer to the newly
              *          created type instance. NOTE: client is responsible for
              *          memory management, either through type.Destroy( ) or
              *          directly calling the underlying pointer's deconstructor
              */
        template<typename ...Args>
        static Variant CreateDynamic(const Type &type, Args &&...args);
    };
}

#include "Impl/TypeCreator.hpp"
