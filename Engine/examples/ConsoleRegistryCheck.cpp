#include "ConsoleRegistry.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace
{
    int g_Failures = 0;

    void Check(bool condition, const char* message)
    {
        if (!condition)
        {
            std::cerr << "[FAIL] " << message << "\n";
            ++g_Failures;
        }
    }

    void TestParserQuotesEscapesSemicolonsComments()
    {
        const auto segs = Engine::ParseConsoleCommandSegments(
            R"(echo "hello \"world\"" "path\\file"; r.vsync 1 // trailing comment)");
        Check(segs.size() == 2, "Semicolon must split into 2 command segments");
        if (segs.size() == 2)
        {
            Check(segs[0].size() == 3, "First segment must have 3 tokens");
            Check(segs[0][0] == "echo", "First token must be 'echo'");
            Check(segs[0][1] == "hello \"world\"", "Escaped quotes inside quoted string must unescape");
            Check(segs[0][2] == "path\\file", "Escaped backslash inside quoted string must unescape");
            Check(segs[1].size() == 2 && segs[1][0] == "r.vsync" && segs[1][1] == "1",
                "Second segment must parse before '//' comment");
        }

        const auto hashComment = Engine::ParseConsoleCommandSegments("# full line comment");
        Check(hashComment.empty(), "Hash-prefixed comment line must produce 0 segments");

        const auto quotedSemi = Engine::ParseConsoleCommandSegments(R"(say "a;b")");
        Check(quotedSemi.size() == 1 && quotedSemi[0].size() == 2 && quotedSemi[0][1] == "a;b",
            "Semicolon inside quotes must not split command");
    }

    void TestCVarTypesRangesAndCallbacks()
    {
        Engine::ConsoleRegistry reg;
        int changeCount = 0;

        Check(reg.RegisterVariable({
            .Name = "r.vsync",
            .Description = "Toggle VSync",
            .DefaultValue = true,
            .OnChanged = [&](const Engine::CVarValue&) { ++changeCount; }
        }), "Register bool CVar must succeed");

        Check(reg.RegisterVariable({
            .Name = "r.fps.limit",
            .Description = "Max FPS",
            .DefaultValue = std::int32_t{ 60 },
            .MinValue = 0.0,
            .MaxValue = 1000.0
        }), "Register int CVar must succeed");

        Check(reg.RegisterVariable({
            .Name = "time.scale",
            .Description = "Simulation time scale",
            .DefaultValue = 1.0f,
            .MinValue = 0.0,
            .MaxValue = 10.0
        }), "Register float CVar must succeed");

        Check(reg.RegisterVariable({
            .Name = "game.title",
            .Description = "Title string",
            .DefaultValue = std::string("BamEngine")
        }), "Register string CVar must succeed");

        // Case-insensitive lookup & bool toggle
        const auto r1 = reg.ExecuteLine("R.VSYNC false");
        Check(r1.Succeeded() && !reg.GetBool("r.vsync", true) && changeCount == 1,
            "Case-insensitive bool set must update value and fire OnChanged");

        // Type mismatch rejection
        const auto badInt = reg.ExecuteLine("r.fps.limit notanumber");
        Check(badInt.Code == Engine::EConsoleResultCode::TypeMismatch, "Invalid int must return TypeMismatch");
        Check(reg.GetInt("r.fps.limit") == 60, "Failed set must preserve original int value");

        // Range rejection
        const auto outRange = reg.ExecuteLine("time.scale 25.0");
        Check(outRange.Code == Engine::EConsoleResultCode::OutOfRange, "Out-of-range float must return OutOfRange");
        Check(std::fabs(reg.GetFloat("time.scale") - 1.0f) < 1e-5f, "Failed range check must preserve original float");

        // Valid float + reset
        Check(reg.ExecuteLine("time.scale 0.5").Succeeded(), "Valid float within range must succeed");
        Check(std::fabs(reg.GetFloat("time.scale") - 0.5f) < 1e-5f, "Float value must update to 0.5");
        Check(reg.ExecuteLine("cvar.reset time.scale").Succeeded(), "cvar.reset must restore default value");
        Check(std::fabs(reg.GetFloat("time.scale") - 1.0f) < 1e-5f, "cvar.reset must restore time.scale to 1.0");

        // Quoted string assignment
        Check(reg.ExecuteLine("game.title \"Bam Engine 2\"").Succeeded(), "Quoted string CVar set must succeed");
        Check(reg.GetString("game.title") == "Bam Engine 2", "String CVar must preserve spaces inside quotes");
    }

    void TestReadOnlyAndCheatGuards()
    {
        Engine::ConsoleRegistry reg;

        Check(reg.RegisterVariable({
            .Name = "sys.readonly",
            .Description = "Read-only value",
            .DefaultValue = std::int32_t{ 42 },
            .Flags = Engine::ECVarFlags::ReadOnly
        }), "Register ReadOnly CVar must succeed");

        Check(reg.RegisterVariable({
            .Name = "cheat.god",
            .Description = "God mode",
            .DefaultValue = false,
            .Flags = Engine::ECVarFlags::Cheat
        }), "Register Cheat CVar must succeed");

        bool cheatCmdRan = false;
        Check(reg.RegisterCommand({
            .Name = "cheat.spawn",
            .Description = "Spawn debug item",
            .Flags = Engine::ECVarFlags::Cheat,
            .Handler = [&](const std::vector<std::string>&)
            {
                cheatCmdRan = true;
                return Engine::ConsoleCommandResult::Ok("spawned");
            }
        }), "Register Cheat command must succeed");

        Check(reg.ExecuteLine("sys.readonly 99").Code == Engine::EConsoleResultCode::ReadOnly,
            "ReadOnly CVar must reject modification");

        // Dev mode allows Cheat
        reg.SetShippingModeForTesting(false);
        Check(reg.ExecuteLine("cheat.god 1").Succeeded() && reg.GetBool("cheat.god"),
            "Non-shipping mode must allow Cheat CVar");
        Check(reg.ExecuteLine("cheat.spawn").Succeeded() && cheatCmdRan,
            "Non-shipping mode must allow Cheat command");

        // Shipping mode blocks Cheat
        cheatCmdRan = false;
        reg.SetShippingModeForTesting(true);
        Check(reg.ExecuteLine("cheat.god 0").Code == Engine::EConsoleResultCode::CheatBlocked,
            "Shipping mode must block Cheat CVar modification");
        Check(reg.ExecuteLine("cheat.spawn").Code == Engine::EConsoleResultCode::CheatBlocked && !cheatCmdRan,
            "Shipping mode must block Cheat command execution");
    }

    void TestOwnerUnregisterHotReloadSafety()
    {
        Engine::ConsoleRegistry reg;
        int ownerTagA = 1;
        int ownerTagB = 2;
        bool staleCalled = false;

        reg.RegisterVariable({
            .Name = "mod.speed",
            .Description = "Module speed",
            .DefaultValue = 5.0f,
            .OnChanged = [&](const Engine::CVarValue&) { staleCalled = true; },
            .Owner = &ownerTagA
        });
        reg.RegisterCommand({
            .Name = "mod.ping",
            .Description = "Module ping",
            .Handler = [&](const std::vector<std::string>&)
            {
                staleCalled = true;
                return Engine::ConsoleCommandResult::Ok("pong");
            },
            .Owner = &ownerTagA
        });
        reg.RegisterVariable({
            .Name = "other.keep",
            .Description = "Other owner CVar",
            .DefaultValue = true,
            .Owner = &ownerTagB
        });

        const std::size_t removed = reg.UnregisterByOwner(&ownerTagA);
        Check(removed == 2, "UnregisterByOwner must remove both CVar and Command for owner A");
        Check(!reg.HasVariable("mod.speed") && !reg.HasCommand("mod.ping"),
            "Removed entries must no longer exist");
        Check(reg.HasVariable("other.keep"), "UnregisterByOwner must preserve other owners' entries");

        const auto staleRes = reg.ExecuteLine("mod.ping");
        Check(staleRes.Code == Engine::EConsoleResultCode::UnknownCommand && !staleCalled,
            "Unregistered command must never invoke stale callback");
    }

    void TestAutocompleteAndHistory()
    {
        Engine::ConsoleRegistry reg;
        reg.RegisterVariable({ .Name = "alpha", .DefaultValue = 1 });
        reg.RegisterVariable({ .Name = "alpha.beta", .DefaultValue = 2 });
        reg.RegisterVariable({ .Name = "my.alpha", .DefaultValue = 3 });
        reg.RegisterVariable({ .Name = "alpha.aaa", .DefaultValue = 4 });

        const auto completions = reg.GetCompletions("alpha", 10);
        Check(completions.size() >= 4, "Autocomplete must find all 4 matching items");
        if (completions.size() >= 4)
        {
            Check(completions[0].Name == "alpha", "Rank 0 must be exact match 'alpha'");
            Check(completions[1].Name == "alpha.aaa", "Rank 1 must be lexicographically first prefix 'alpha.aaa'");
            Check(completions[2].Name == "alpha.beta", "Rank 2 must be second prefix 'alpha.beta'");
            Check(completions[3].Name == "my.alpha", "Rank 3 must be substring match 'my.alpha'");
        }

        // Consecutive duplicate suppression
        reg.ClearHistory();
        reg.ExecuteLine("alpha 10");
        reg.ExecuteLine("alpha 10");
        reg.ExecuteLine("alpha 20");
        reg.ExecuteLine("alpha 10");
        const auto hist = reg.GetHistory();
        Check(hist.size() == 3, "History must suppress consecutive duplicates only");

        // Cap at MaxHistoryEntries (200)
        for (int i = 0; i < 250; ++i)
            reg.ExecuteLine("alpha " + std::to_string(i));
        Check(reg.GetHistory().size() == Engine::ConsoleRegistry::MaxHistoryEntries,
            "History must cap at 200 entries");
    }

    void TestAutoExecFileAndRecursionGuard()
    {
        Engine::ConsoleRegistry reg;
        reg.RegisterVariable({ .Name = "r.vsync", .DefaultValue = true });
        reg.RegisterVariable({ .Name = "time.scale", .DefaultValue = 1.0f });

        const auto tempDir = std::filesystem::temp_directory_path() / L"bam_console_registry_check";
        std::error_code ec;
        std::filesystem::remove_all(tempDir, ec);
        std::filesystem::create_directories(tempDir, ec);

        // Missing file with ignoreMissing=true must pass silently
        const auto missingOk = reg.ExecuteFile(tempDir / L"DoesNotExist.cfg", true);
        Check(missingOk.Succeeded(), "ExecuteFile(ignoreMissing=true) must succeed when file is absent");

        const auto cfgPath = tempDir / L"AutoExec.cfg";
        {
            std::ofstream out(cfgPath, std::ios::binary);
            out << "\xEF\xBB\xBF" // UTF-8 BOM
                << "// Comment line\n"
                << "# Hash comment\n"
                << "r.vsync 0; time.scale 2.5\n";
        }

        const auto execRes = reg.ExecuteFile(cfgPath, false);
        Check(execRes.Succeeded(), "ExecuteFile must parse BOM, comments, and multi-command lines");
        Check(!reg.GetBool("r.vsync", true), "AutoExec must set r.vsync = false");
        Check(std::fabs(reg.GetFloat("time.scale") - 2.5f) < 1e-5f, "AutoExec must set time.scale = 2.5");

        // Infinite recursion guard
        const auto loopPath = tempDir / L"Loop.cfg";
        {
            std::ofstream out(loopPath, std::ios::binary);
            out << "exec \"" << loopPath.generic_string() << "\"\n";
        }
        const auto loopRes = reg.ExecuteFile(loopPath, false);
        Check(loopRes.Code == Engine::EConsoleResultCode::ExecutionFailed,
            "Recursive exec must stop cleanly at max depth");

        std::filesystem::remove_all(tempDir, ec);
    }

    void TestListVariablesSnapshot()
    {
        Engine::ConsoleRegistry reg;
        reg.RegisterVariable({ .Name = "r.dx12serializeframe", .Description = "Serialize DX12 frame fence", .DefaultValue = false, .Flags = Engine::ECVarFlags::Cheat });
        reg.RegisterVariable({ .Name = "r.fps.limit", .Description = "Target FPS cap", .DefaultValue = std::int32_t{ 0 }, .Flags = Engine::ECVarFlags::Archive, .MinValue = 0.0, .MaxValue = 1000.0 });
        reg.RegisterVariable({ .Name = "r.lightingdebug", .Description = "Deferred lighting isolation mode", .DefaultValue = std::int32_t{ 0 }, .Flags = Engine::ECVarFlags::Cheat });
        reg.RegisterVariable({ .Name = "time.scale", .Description = "Global time multiplier", .DefaultValue = 1.0f });
        reg.ExecuteLine("r.fps.limit 42");

        std::size_t totalMatched = 0;
        const auto renderVars = reg.ListVariables("R.", "", 2, &totalMatched);
        Check(totalMatched == 3 && renderVars.size() == 2, "ListVariables must report totalMatched before limit truncation");
        if (renderVars.size() == 2)
        {
            Check(renderVars[0].Name == "r.dx12serializeframe" && renderVars[0].Type == "bool", "First sorted CVar must be r.dx12serializeframe (bool)");
            Check(renderVars[1].Name == "r.fps.limit" && renderVars[1].Type == "int" && renderVars[1].Value == "42" && renderVars[1].DefaultValue == "0",
                "Modified CVar snapshot must preserve both current Value and DefaultValue");
        }

        const auto descMatch = reg.ListVariables("r.", "isolation", 10, &totalMatched);
        Check(totalMatched == 1 && descMatch.size() == 1 && descMatch[0].Name == "r.lightingdebug",
            "ListVariables 'contains' must match description case-insensitively");
    }
}

int main()
{
    TestParserQuotesEscapesSemicolonsComments();
    TestCVarTypesRangesAndCallbacks();
    TestReadOnlyAndCheatGuards();
    TestOwnerUnregisterHotReloadSafety();
    TestAutocompleteAndHistory();
    TestAutoExecFileAndRecursionGuard();
    TestListVariablesSnapshot();

    if (g_Failures != 0)
    {
        std::cerr << "ConsoleRegistryCheck FAILED with " << g_Failures << " failure(s).\n";
        return 1;
    }

    std::cout << "ConsoleRegistryCheck PASSED.\n";
    return 0;
}
