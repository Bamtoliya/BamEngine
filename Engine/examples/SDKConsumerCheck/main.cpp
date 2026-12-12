#include "DataTable.h"
#include "EntityIdRemapContext.h"
#include "ResourceManager.h"

#include <iostream>

bool CheckShaderReflectionExport();

int main()
{
    std::cout << "BAM_EDITOR=" << BAM_EDITOR << '\n';
    std::cout << "BAM_SHIPPING=" << BAM_SHIPPING << '\n';

#ifdef _DEBUG
    std::cout << "Configuration=Debug\n";
#else
    std::cout << "Configuration=Release\n";
#endif

    if (!CheckShaderReflectionExport())
    {
        std::cerr << "Unexpected reflection result for empty SPIR-V input\n";
        return 2;
    }

    Engine::DataTable table;
    if (!table.LoadFromCsvString("Id,Value\nitem,42\n", nullptr, "Id") || table.GetInt(0, "Value") != 42)
    {
        std::cerr << "DataTable CSV lookup failed\n";
        return 3;
    }

    const auto* previous = Engine::EntityIdRemapContext::GetActiveContext();
    {
        Engine::EntityIdRemapContext context{};
        Engine::EntityIdRemapScope scope(&context);
        if (Engine::EntityIdRemapContext::GetActiveContext() != &context) return 4;
    }
    if (Engine::EntityIdRemapContext::GetActiveContext() != previous) return 4;

    if (!Engine::ResourceManager::Create())
        return 1;

    auto& manager = Engine::ResourceManager::Get();

    const auto metrics = manager.GetMetrics();

    std::cout << "Active resources: " << metrics.ActiveResources << '\n';

    Engine::ResourceManager::Destroy();

    return 0;
}
