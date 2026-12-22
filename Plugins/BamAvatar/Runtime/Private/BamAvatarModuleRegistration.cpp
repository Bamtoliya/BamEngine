#include "ReflectionRegistry.h"
#include "BamAvatar.gen.h"
#include "AvatarControllerComponent.h"
#include "Avatar2DComponent.h"

namespace
{
    bool RegisterBamAvatarReflection(Engine::ReflectionRegistry& registry, reflection::RegistrationResult& failure)
    {
        Engine::ReflectionRegistry::ScopedRegistrationOwner ownerScope(registry, "com.bam.avatar");
        if (!reflection_generated::Register_BamAvatar(registry.GetMutableRegistry(), failure))
            return false;

        return reflection_generated::ForEach_BamAvatar_Type([&]<typename T>()
        {
            return registry.RegisterComponent<T>();
        });
    }

    struct BamAvatarReflectionAutoRegistrar final
    {
        BamAvatarReflectionAutoRegistrar()
        {
            Engine::ReflectionRegistry::RegisterModuleInitializer("BamAvatar", &RegisterBamAvatarReflection);
        }
    };

    const BamAvatarReflectionAutoRegistrar s_BamAvatarReflectionAutoRegistrar{};
}
