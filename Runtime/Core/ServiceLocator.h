#pragma once

#include <any>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include "CoreDef.h"
#define NLS_SERVICE(Type) NLS::Core::ServiceLocator::Get<Type>()


namespace NLS::Core
{
	/**
	* Provide a way to access to core services
	*/
	class NLS_CORE_API ServiceLocator
	{
	public:
		/**
		* @param p_service
		*/
		template<typename T>
		static void Provide(T& p_service)
		{
			__SERVICES[typeid(T).hash_code()] = std::any(&p_service);
		}
		
		/**
		* Returns a service of the given type (Make sure that you provided the service before calling this method)
		*
		* Throws std::logic_error when the service was never provided.
		*/
		template<typename T>
		static T& Get()
		{
			auto iterator = __SERVICES.find(typeid(T).hash_code());
			if (iterator == __SERVICES.end())
				throw std::logic_error(std::string("ServiceLocator::Get<") + typeid(T).name() + ">: service was never provided");

			// any_cast<T*> against a non-const any yields T**, the address of the stored
			// pointer, so producing a T& takes two dereferences. The old form looked up
			// with operator[], which inserted an empty any on a miss and then threw, leaving
			// a poisoned entry that made every later Contains<T>() report the service as
			// present -- which is how guarded `Contains then Get` pairs ended up reading a
			// service that had already been destroyed.
			if (auto* service = std::any_cast<T*>(&iterator->second); service != nullptr)
				return **service;

			// A registered entry that holds no instance can only come from Provide(nullptr) or
			// from a map written by an older binary. Name that state rather than leaving
			// "Bad any_cast" as the only diagnosis.
			throw std::logic_error(std::string("ServiceLocator::Get<") + typeid(T).name() + ">: service entry is registered but holds no instance");
		}

		/**
		* Reports whether a service is registered. Never inserts an entry.
		*/
		template<typename T>
		static bool Contains()
		{
			return __SERVICES.find(typeid(T).hash_code()) != __SERVICES.end();
		}

		template<typename T>
		static void Remove()
		{
			__SERVICES.erase(typeid(T).hash_code());
		}

	private:
		static std::unordered_map<std::size_t, std::any> __SERVICES;
	};
}
