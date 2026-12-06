#include "AssetId.h"

#include <iostream>
#include <set>
#include <string_view>
#include <system_error>

int main()
{
    using Engine::AssetId;

    AssetId id;
    if (id.IsValid() || !id.ToString().empty())
        return 1;
    if (!AssetId::TryParse("ABCDEF01-2345-6789-ABCD-EF0123456789", id) ||
        id.ToString() != "abcdef01-2345-6789-abcd-ef0123456789")
        return 1;

    const AssetId original = id;
    for (const std::string_view invalid : {
        "", "00000000-0000-0000-0000-000000000000",
        "abcdef012345-6789-abcd-ef0123456789", "abcdef01-2345-6789-abcd-ef012345678g",
        "{abcdef01-2345-6789-abcd-ef0123456789}"
    })
    {
        if (AssetId::TryParse(invalid, id) || !(id == original))
            return 1;
    }

    std::error_code error;
#ifdef _WIN32
    std::set<std::string> generated;
    for (int index = 0; index < 64; ++index)
    {
        if (!AssetId::Generate(id, error) || error || !id.IsValid() || !generated.insert(id.ToString()).second)
            return 1;
        AssetId parsed;
        if (!AssetId::TryParse(id.ToString(), parsed) || !(parsed == id))
            return 1;
    }
#else
    if (AssetId::Generate(id, error) || error != std::errc::operation_not_supported || !(id == original))
        return 1;
#endif

    std::cout << "AssetIdCheck passed\n";
    return 0;
}
