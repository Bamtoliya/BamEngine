#pragma once
#include "Application.h"
#include <SDL3/SDL_init.h>

using namespace Editor;

int main(int argc, char* argv[])
{
    ApplicationCreateInfo createInfo = {};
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
