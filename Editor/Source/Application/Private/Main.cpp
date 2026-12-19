#pragma once
#include "Application.h"
#include <SDL3/SDL_init.h>
#include <cstdio>
#include <cstring>

using namespace Editor;

int main(int argc, char* argv[])
{
    ApplicationCreateInfo createInfo = {};
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--rhi") == 0)
        {
            if (i + 1 >= argc)
            {
                std::fprintf(stderr, "Editor: --rhi requires a value (dx12|vulkan|sdlgpu).\n");
                return 1;
            }
            Engine::ERHIType parsed = Engine::ERHIType::Unknown;
            if (!Engine::ParseRHIType(argv[++i], parsed))
            {
                std::fprintf(stderr, "Editor: unknown --rhi backend '%s' (expected dx12, vulkan, or sdlgpu).\n", argv[i]);
                return 1;
            }
            createInfo.RequestedRHI = parsed;
            createInfo.HasCliRHIOverride = true;
        }
    }

    int exitCode = 1;
    if (Application* app = Application::Create(&createInfo))
    {
        app->Run(argc, argv);
        Application::Destroy();
        exitCode = 0;
    }

    SDL_Quit();
    return exitCode;
}
