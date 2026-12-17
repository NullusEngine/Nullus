/* ----------------------------------------------------------------------------
** Copyright (c) 2016 Austin Brunkhorst, All Rights Reserved.
**
** ReflectionModule.cpp
** --------------------------------------------------------------------------*/

#include "Precompiled.h"

#include "ReflectionModule.h"
#include "Containers/Vector.h"

#include <algorithm>
#include <mutex>
#include <vector>

namespace NLS::meta
{
    namespace
    {
        NLS::Vector<ReflectionModuleDescriptor, Base::AllocationCategory::Engine> &GetReflectionModules()
        {
            static NLS::Vector<ReflectionModuleDescriptor, Base::AllocationCategory::Engine> modules;
            return modules;
        }

        std::recursive_mutex &GetReflectionModuleMutex()
        {
            static std::recursive_mutex mutex;
            return mutex;
        }

        NLS::Vector<ReflectionKindDeclarationFunction, Base::AllocationCategory::Engine> &GetKindDeclarations()
        {
            static NLS::Vector<ReflectionKindDeclarationFunction, Base::AllocationCategory::Engine> declarations;
            return declarations;
        }
    }

    void ReflectionModuleRegistry::Add(ReflectionRegisterFunction function)
    {
        Add(InvalidTypeKey, nullptr, function);
    }

    void ReflectionModuleRegistry::Add(TypeKey moduleKey, const char* moduleName, ReflectionRegisterFunction function)
    {
        Add(moduleKey, moduleName, function, InvalidTypeKey);
    }

    void ReflectionModuleRegistry::Add(TypeKey moduleKey, const char* moduleName, ReflectionRegisterFunction function,
        TypeKey registrationKey)
    {
        if (!function)
            return;

        // A shared library can be loaded after the process reflection table
        // has already frozen. Do not run registration code from its CRT
        // initializer. The host must create a new reflection session before
        // the late module can participate in schema registration.
        if (const auto* db = ReflectionDatabase::TryGet();
            db != nullptr && db->IsFrozen())
            return;

            std::scoped_lock lock(GetReflectionModuleMutex());
            auto &modules = GetReflectionModules();
            const auto found = std::find_if(
                modules.begin(),
                modules.end(),
                [moduleKey, registrationKey, function](const ReflectionModuleDescriptor &module)
                {
                    // Header registrations have different function addresses in each
                    // shared library. Keep their stable identity separate from the
                    // owner module, which may legitimately contain many callbacks.
                    return module.function == function ||
                        (registrationKey != InvalidTypeKey && module.key == moduleKey &&
                         module.registrationKey == registrationKey);
                });
            if (found == modules.end())
            {
                modules.push_back({ moduleKey, moduleName, function, registrationKey });
                if (auto *db = ReflectionDatabase::TryGet();
                    db != nullptr && !db->IsFrozen())
                {
                    function(*db, ReflectionRegistrationPhase::Declare);
                    function(*db, ReflectionRegistrationPhase::Define);
                }
            }
        }

    void ReflectionModuleRegistry::RegisterAll(ReflectionDatabase &db)
    {
        std::scoped_lock lock(GetReflectionModuleMutex());
        auto &modules = GetReflectionModules();

            for (const auto &module : modules)
            {
                module.function(db, ReflectionRegistrationPhase::Declare);
            }

        for (const auto &module : modules)
        {
            module.function(db, ReflectionRegistrationPhase::Define);
        }

        // Kinds are declared after Define so every TypeID exists, and before
        // ClassifyTypes consumes them.
        for (const auto &declaration : GetKindDeclarations())
            declaration(db);
    }

    void ReflectionModuleRegistry::AddKindDeclarations(ReflectionKindDeclarationFunction function)
    {
        if (!function)
            return;
        if (const auto *db = ReflectionDatabase::TryGet(); db != nullptr && db->IsFrozen())
            return;

        std::scoped_lock lock(GetReflectionModuleMutex());
        auto &declarations = GetKindDeclarations();
        if (std::find(declarations.begin(), declarations.end(), function) == declarations.end())
            declarations.push_back(function);
    }

    void ReflectionModuleRegistry::Unload(TypeKey moduleKey)
    {
        (void)TryUnload(moduleKey);
    }

    bool ReflectionModuleRegistry::TryUnload(TypeKey moduleKey)
    {
        if (moduleKey == InvalidTypeKey)
            return false;

        std::scoped_lock lock(GetReflectionModuleMutex());
        // Keep descriptors intact if the database cannot release their types.
        if (auto* db = ReflectionDatabase::TryGet(); db && !db->TryUnloadModule(moduleKey))
            return false;
        auto &modules = GetReflectionModules();
        modules.erase(
            std::remove_if(
                modules.begin(),
                modules.end(),
                [moduleKey](const ReflectionModuleDescriptor &module)
                {
                    return module.key == moduleKey;
                }),
            modules.end());

        return true;
    }
}
