#include "Tests/Support/ReflectionRuntimeTestFixture.h"

#include "GameObject.h"
#include "Reflection/Object.h"
#include "Reflection/Variant.h"

#include <gtest/gtest.h>

#include <new>

// Regression guard for a stale thread-local cast cache in
// ObjectWrapper::GetObjectPointerAs<T>(). Clearing an object reference used
// to keep reporting the previously cast pointer whenever the newly constructed
// wrapper landed on a recycled address: the cache key was the wrapper address,
// so a fresh wrapper could inherit the previous wrapper's cast result. The
// placement-new pair below reproduces that address reuse deterministically
// without depending on the allocator's behaviour.
TEST_F(ReflectionRuntimeTestFixture, ObjectWrapperPointerCastDoesNotResurfaceAfterAddressReuse)
{
    using NLS::Engine::GameObject;
    using NLS::meta::Variant;

    alignas(Variant) unsigned char storage[sizeof(Variant)];

    GameObject source("Source");

    auto* assigned = new (storage) Variant(ObjectVariant(&source));
    EXPECT_EQ(assigned->GetValue<GameObject*>(), &source);
    assigned->~Variant();

    auto* cleared = new (storage) Variant(
        ObjectVariant(static_cast<GameObject*>(nullptr)));
    EXPECT_EQ(cleared->GetValue<GameObject*>(), nullptr);
    cleared->~Variant();
}
