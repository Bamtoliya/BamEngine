#include "DataTable.h"
#include "EntityIdRemapContext.h"
#include "ResourceDependencySnapshot.h"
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
    const auto snapshot = manager.GetDependencySnapshot();

    std::cout << "Active resources: " << metrics.ActiveResources << '\n';

    Engine::ResourceManager::Destroy();

    if (snapshot.Nodes.size() != metrics.ActiveResources)
    {
        std::cerr << "Resource snapshot and active resource count disagree\n";
        return 5;
    }

    const Engine::Handle id(0, 1);
    Engine::ResourceDependencySnapshot fixture;
    fixture.Nodes.push_back({ id, L"SDK", true, {} });
    if (fixture.HasKnownCycle())
    {
        std::cerr << "Unexpected cycle in an isolated resource\n";
        return 6;
    }
    fixture.Nodes.front().Dependencies.push_back(id);
    if (!fixture.HasKnownCycle())
    {
        std::cerr << "Resource self-reference was not detected\n";
        return 7;
    }

    return 0;
}
