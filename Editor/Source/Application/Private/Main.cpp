#pragma once
#include "Application.h"
#include <SDL3/SDL_init.h>
#include <string_view>

using namespace Editor;

int main(int argc, char* argv[])
{
    ApplicationCreateInfo createInfo = {};
#ifdef BAM_ENABLE_QT_EDITOR
    for (int i = 1; i < argc; ++i)
    {
        if (argv[i] && std::string_view(argv[i]) == "--qt-shell")
            createInfo.EnableQtShell = true;
    }
#endif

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
