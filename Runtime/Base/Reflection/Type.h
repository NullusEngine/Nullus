/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** Type.h
** --------------------------------------------------------------------------*/

#pragma once

#include "BaseDef.h"
#include "Macros.h"

#include "TypeID.h"
#include "TypeKind.h"
#include "TypeConfig.h"
#include "InvokableConfig.h"
#include "ArgumentConfig.h"
#if defined(__REFLECTION_PARSER__)
// Generated headers need the Type declarations, without the JSON and Variant implementations.
namespace NLS
{
class Json;
}
#else
    #include "JsonConfig.h"
#endif

#include <string>
#include <string_view>
#include <vector>
#include <set>
#include <functional>

namespace NLS::meta
{
    class Variant;
    class Enum;
    class Constructor;
    class Destructor;
    class Field;
    class Global;
    class Method;
    class Function;
    class Argument;

    class MetaManager;

    class NLS_BASE_API Type
    {
    public:
        typedef std::vector<Type> List;
        typedef std::set<Type> Set;
        typedef std::function<Variant(const Variant &, const Field &)> SerializationGetterOverride;

            Type(void);
            Type(const Type &rhs);
            Type(TypeID id, bool isArray = false);
            Type(TypeID id, bool isArray, unsigned generation);

            operator bool(void) const;

            Type &operator=(const Type &rhs);

            bool operator<(const Type &rhs) const;
            bool operator>(const Type &rhs) const;
            bool operator<=(const Type &rhs) const;
            bool operator>=(const Type &rhs) const;
            bool operator==(const Type &rhs) const;
            bool operator!=(const Type &rhs) const;

            /** @brief Gets an instance of an invalid type.
             */
            static const Type &Invalid(void);

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Gets the internal id of the type.
             */
            TypeID GetID(void) const;
            TypeKey GetKey(void) const;

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Gets all types registered in the main 
             *         reflection database.
             */
            static const List &GetTypes(void);

            /** @brief Gets a type based on the qualified string name.
             *  @param name Name of the type.
             */
            static Type GetFromName(const std::string &name);

            /** @brief Gets a type by deducing the type of an object.
             *  @param obj Object to deduce type from.
             */
            template<typename T>
            static Type Get(T &&obj);

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Gets all registered global variables.
             */
            static std::vector<Global> GetGlobals(void);

            /** @brief Gets a global variable with the specified name.
             *  @param name Qualified global name.
             */
            static const Global &GetGlobal(const std::string &name);

            /** @brief Gets all registered global functions.
             */
            static std::vector<Function> GetGlobalFunctions(void);

            /** @brief Gets a global function with the specified name, and 
             *         first available overload.
             *  @param name Qualified global function name.
             */
            static const Function &GetGlobalFunction(const std::string &name);

            /** @brief Gets a global function with the specified name, and 
             *         overload signature.
             *  @param name Qualified global function name.
             *  @param signature Signature of the global function.
             */
            static const Function &GetGlobalFunction(
                  const std::string &name, 
                  const InvokableSignature &signature
            );

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Compares two type lists.
             *  @param a First list
             *  @param b Second list
             *  @return true if "a" is identical to "b"
             */
            static bool ListsEqual(const List &a, const List &b);

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Determines if this type is valid.
             *  @return true if the internal id is not Type::INVALID
             */
            bool IsValid(void) const;

            /** @brief Gets the reflection generation this handle was resolved in.
             *  Equality includes it, so a handle from an unloaded module does
             *  not alias a type that later reused the same slot.
             */
            unsigned GetGeneration(void) const;

            /** @brief Determines if this type is primitive.
             *  @return true if the type is among (int, bool, char, etc).
             */
            bool IsPrimitive(void) const;

            /** @brief Gets the registered byte size of this type.
             *  @return sizeof of the registered C++ type, or 0 when unknown.
             *          An array handle reports its element size.
             */
            std::uint32_t GetSize(void) const;

            // Scalar JSON conversions are installed by the reflected type.
            bool HasStringJsonCodec() const;
            bool CanDeserializeScalarJson(const Json& value) const;

            /** @brief Determines if this type is a floating point
             *          float, double, long double, etc.
             *  @return true if the type is among (float, double, long double, etc).
             */
            bool IsFloatingPoint(void) const;

            /** @brief Determines if this type is signed (unsigned int, etc).
             *  @return true if the type is signed.
             */
            bool IsSigned(void) const;

            /** @brief Determines if this type is an enumeration.
             *  @return true if the type is either an enum or enum class.
             */
            bool IsEnum(void) const;

            /** @brief Determines if this type is a pointer.
             *  @return true if the type has any level of indirection. 
             *          ie - (int *), (int **), etc.
             */
            bool IsPointer(void) const;

            /** @brief Determines if this type is a class.
             *  @return true if the type is a class or struct.
             */
            bool IsClass(void) const;

            /** @brief True for a reflected, non-pointer Object-derived type. */
            bool IsObject(void) const;

            /** @brief The shared classification every consumer projects onto its
             *         own enum.
             *
             *  Filled once when registration completes, from the reflection
             *  table plus any kind a module declared for a value type of its
             *  own. An invalid or unclassified type reports Unknown.
             */
            TypeKind GetKind(void) const;

            /** @brief Determines if this type is an array type.
             *  @return true if the type is an array type.
             */
            bool IsArray(void) const;

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Gets the human readable name for this type.
             *  @return Qualified name of the type as it is declared.
             *          ie - "boost::regex"
             */
            // Returns a reference into the reflection table, which lives at a
            // stable address inside a deque and is immutable after Freeze. Array
            // spelling comes from a precomputed member rather than a per-call
            // concatenation, so callers pay no allocation.
            const std::string &GetName(void) const;

            /** @brief Gets meta data for this type.
             *  @return Meta Data Manager for this type.
             */
            const MetaManager &GetMeta(void) const;

            /** @brief Deconstructs the given object instance.
             *  @param instance Variant object instance to destruct.
             */
            void Destroy(Variant &instance) const;

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Gets the decayed version of this type.
             *  @return Type with no qualifiers like const, and no pointer.
             *          ie - const int * -> int
             */
            Type GetDecayedType(void) const;

            /** @brief Gets the type that this array type holds.
            *  @return Type this array type holds.
            *          ie - Array<double> -> double
            *          Non array types return itself.
            */
            Type GetArrayType(void) const;

            /** @brief Gets the enumeration representing this type, 
             *         assuming it's an enum type.
             *  @return Reference to the enum type in the reflection database.
             */
            const Enum &GetEnum(void) const;

            /** @brief Gets the type declared through ReflectionBase, if any.
             *  This is the fallback inheritance edge for reflected value types
             *  that have no generated C++ base-class link.
             */
            [[nodiscard]] Type GetReflectedBaseType(void) const;

            /** @brief Parses a scalar attribute/config token into a Variant of
             *         this exact type. Returns false for unsupported kinds,
             *         malformed text or values that do not fit the width.
             */
            [[nodiscard]] bool TryParseScalar(std::string_view text, Variant &value) const;

            /** @brief Formats a scalar Variant of this exact type as text. */
            [[nodiscard]] std::string FormatScalar(const Variant &value) const;

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Determines if this type derives from the specified
             *         runtime type at any depth.
             *  @param other Other class type.
             *  @return true when this type is a (transitive) derived class of
             *          "other". The type itself is not a match; use IsA() for
             *          the self-inclusive form.
             */
            bool DerivesFrom(const Type &other) const;

            /** @brief Determines if this type derives from the specified
             *         runtime type at any depth.
             *  @return true when this type is a (transitive) derived class of
             *          "T". The type itself is not a match.
             */
            template<typename T>
            bool DerivesFrom(void) const;

            /** @brief Determines if this type is the specified type or derives
             *         from it at any depth.
             *  @param other Other class type.
             *  @return true when "*this == other" or DerivesFrom(other).
             */
            bool IsA(const Type &other) const;

            /** @brief Self-inclusive form of IsA(const Type &). */
            template<typename T>
            bool IsA(void) const;

            /** @brief Gets all base classes for this type.
             *  @return Type set of all base classes for this type.
             */
            const Set &GetBaseClasses(void) const;

            /** @brief Gets base types breadth-first: direct bases first,
             *         then their bases. Excludes this type and repeats none.
             *  @param transitive When false only the direct bases are returned.
             */
            [[nodiscard]] std::vector<Type> GetBaseTypes(bool transitive = true) const;

            /** @brief Gets types that declare this type as a base, directly
             *         when transitive is false, at any depth otherwise.
             *         Excludes this type and repeats none.
             */
            [[nodiscard]] std::vector<Type> GetDerivedTypes(bool transitive = true) const;
            TypeKey GetReflectedBaseKey() const;
            const void* CastToReflectedBase(const Variant& value, TypeKey base) const;

            /** @brief Gets the types that declare this type as a direct base.
             *  @return Stored direct derived-class edges; no transitive walk.
             *          Use GetDerivedTypes() for the transitive form.
             */
            const Set &GetDerivedClasses(void) const;

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Gets all constructors for this type 
             *         assuming it's a class type.
             *  @return Set of constructors for this type.
             */
            std::vector<Constructor> GetConstructors(void) const;

            /** @brief Gets all dynamic constructors for this type 
             *         assuming it's a class type.
             *  @return Set of all dynamic constructors for this type.
             */
            std::vector<Constructor> GetDynamicConstructors(void) const;

            /** @brief Gets a constructor for this type.
             *  @param signature Signature of the constructor.
             *  @return Reference to the constructor with the given signature
             *          in the reflection database.
             */
            const Constructor &GetConstructor(
                  const InvokableSignature &signature = InvokableSignature( )
            ) const;

            /** @brief Gets a dynamic constructor for this type with the 
             *         specified argument signature.
             *  @param signature Signature of the dynamic constructor.
             *  @return Reference to the dynamic constructor with the given 
             *          signature in the reflection database.
             */
            const Constructor &GetDynamicConstructor(
                  const InvokableSignature &signature = InvokableSignature( )
            ) const;

            /** @brief Gets the constructor for this array type.
             *  @return Reference to the array constructor in the reflection database.
             */
            const Constructor &GetArrayConstructor(void) const;

            /** @brief Gets the destructor for this type assuming it's a 
             *         class type.
             *  @return Reference to the destructor in the reflection database.
             */
            const Destructor &GetDestructor(void) const;

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Gets all methods for this type 
             *         assuming it's a class type.
             *  @return Set of methods for this type.
             */
            std::vector<Method> GetMethods(void) const;

            /** @brief Gets a method for this type.
             *  @param name Name of the method.
             *  @return Reference to the method in the reflection database.
             *     If the method doesn't exist, an invalid method.
             *     If the method exists, but has overloads, the first declared.
             */
            const Method &GetMethod(const std::string &name) const;

            /** @brief Gets a method for this type.
             *  @param name Name of the method.
             *  @param signature Specific overload for this method.
             *  @return Reference to the method in the reflection database
             *          with the specified overload. If the specific overload
             *          doesn't exist, an invalid method is returned.
             */
            const Method &GetMethod(
                  const std::string &name, 
                  const InvokableSignature &signature
            ) const;

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Gets all static methods for this type
             *         assuming it's a class type.
             *  @return Set of static methods for this type.
             */
            const std::vector<Function> &GetStaticMethods(void) const;

            /** @brief Gets a static method for this type.
             *  @param name Name of the static method.
             *  @return Reference to the method in the reflection database.
             *     If the method doesn't exist, an invalid function.
             *     If the method exists, but has overloads, the first declared.
             */
            const Function &GetStaticMethod(const std::string &name) const;

            /** @brief Gets a static method for this type.
             *  @param name Name of the static method.
             *  @param signature Specific overload for this method.
             *  @return Reference to the method in the reflection database
             *          with the specified overload. If the specific overload
             *          doesn't exist, an invalid function is returned.
             */
            const Function &GetStaticMethod(
                  const std::string &name, 
                  const InvokableSignature &signature
            ) const;

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Gets all fields for this type 
             *         assuming it's a class type.
             *  @return Set of fields for this type.
             */
            const std::vector<Field> &GetFields(void) const;

            /** @brief Gets this type's fields plus every field declared by its
             *         base classes, in declaration order with base classes first.
             *
             *  GetFields() returns only what the type itself declares, so code
             *  that walks a reflected class to build a schema or a browse tree
             *  silently misses inherited members. This returns the union.
             *
             *  @return Fields of this type and its transitive base classes.
             *          An invalid or non-class type returns an empty list.
             */
            const std::vector<Field> &GetAllFields(void) const;

            /** @brief Gets a specific field for this type.
             *  @param name Name of the field.
             *  @return Reference to the field in the reflection database.
             *          If the field doesn't exist, an invalid field.
             */
            const Field &GetField(const std::string &name) const;

            ///////////////////////////////////////////////////////////////////
            ///////////////////////////////////////////////////////////////////

            /** @brief Gets all static fields for this type 
             *         assuming it's a class type.
             *  @return Set of static fields for this type.
             */
            std::vector<Global> GetStaticFields(void) const;

            /** @brief Gets a specific static field for this type.
             *  @param name Name of the static field.
             *  @return Reference to the field in the reflection database.
             *          If the field doesn't exist, an invalid global.
             */
            const Global &GetStaticField(const std::string &name) const;

            template<typename ClassType>
            static Json SerializeJson(const ClassType &instance, bool invokeHook = true);

            /// @brief Serializes reflected values using the same field selection throughout the tree.
            /// @param instance Reflected value matching this type.
            /// @param invokeHook Whether to run the object's serialization hook.
            /// @param includeField Optional predicate applied before accessing each reflected member.
            /// @return JSON representation of the selected fields.
            Json SerializeJson(const Variant& instance, bool invokeHook = true, bool (*includeField)(const Field&) = nullptr) const;
            Json SerializeJson(const Variant &instance, SerializationGetterOverride getterOverride, bool invokeHook = true) const;

            template<typename ClassType>
            static ClassType DeserializeJson(const Json &value);

            Variant DeserializeJson(const Json &value) const;
            Variant DeserializeJson(const Json &value, const Constructor &ctor) const;
            void DeserializeJson(Variant &instance, const Json &value) const;

    private:
        friend class std::allocator<Type>;

            friend struct TypeData;

            friend class Variant;
            friend class Argument;
            friend class Enum;
            friend class EnumBase;
            friend class Constructor;
            friend class Destructor;
            friend class Method;
            friend class Field;
            friend class Function;
            friend class Global;

        TypeID m_id;
        unsigned m_generation;
        bool m_isArray;
    };
}

#if !defined(__REFLECTION_PARSER__)
    #include "Impl/Type.hpp"
#endif
