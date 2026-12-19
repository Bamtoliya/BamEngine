<#
.SYNOPSIS
    BamEngine Slang Toolchain Independent PoC (S0 ~ S3)
.DESCRIPTION
    Docs/Build/MultiPlatformAndRHIExpansionPlan.md 6절에 정의된 Slang PoC(S0~S3)를
    저장소 밖 임시 폴더($env:TEMP\BamEngine_SlangPoC)에서 독립 검증한다.
    엔진 소스나 CMake 설정을 변경하지 않는다.
#>
[CmdletBinding()]
param(
    [string]$OutDir = (Join-Path $env:TEMP "BamEngine_SlangPoC"),
    [string]$SlangcPath = "",
    [string]$DxcPath = "",
    [switch]$Clean
)

$ErrorActionPreference = "Stop"

function Resolve-RepoRoot {
    $scriptDir = Split-Path -Parent $PSCommandPath
    return (Resolve-Path (Join-Path $scriptDir "..\..")).Path
}

function Find-ToolExecutable {
    param(
        [string]$ExplicitPath,
        [string[]]$CandidatePaths,
        [string]$CommandName
    )
    if ($ExplicitPath -and (Test-Path $ExplicitPath)) {
        return (Resolve-Path $ExplicitPath).Path
    }
    foreach ($candidate in $CandidatePaths) {
        if ($candidate -and (Test-Path $candidate)) {
            return (Resolve-Path $candidate).Path
        }
    }
    $cmd = Get-Command $CommandName -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($cmd) {
        return $cmd.Source
    }
    return $null
}

function Invoke-ToolCommand {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [Parameter(Mandatory = $true)][string[]]$ArgumentList,
        [int]$TimeoutMs = 30000
    )
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $FilePath
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true

    $escapedArgs = foreach ($arg in $ArgumentList) {
        if ($arg -match '[\s"]') {
            '"' + ($arg -replace '"', '\"') + '"'
        } else {
            $arg
        }
    }
    $psi.Arguments = ($escapedArgs -join ' ')

    $proc = New-Object System.Diagnostics.Process
    $proc.StartInfo = $psi
    [void]$proc.Start()

    # stdout/stderr 파이프 버퍼(4KB) 포화로 인한 데드락 방지를 위해 동시 비동기 읽기
    $stdoutTask = $proc.StandardOutput.ReadToEndAsync()
    $stderrTask = $proc.StandardError.ReadToEndAsync()

    $exited = $proc.WaitForExit($TimeoutMs)
    if (-not $exited) {
        try { $proc.Kill() } catch {}
        $sw.Stop()
        return [pscustomobject]@{
            ExitCode  = -1
            StdOut    = ""
            StdErr    = "TIMEOUT after ${TimeoutMs}ms"
            ElapsedMs = [math]::Round($sw.Elapsed.TotalMilliseconds, 1)
        }
    }

    $proc.WaitForExit()
    $stdout = $stdoutTask.GetAwaiter().GetResult()
    $stderr = $stderrTask.GetAwaiter().GetResult()
    $sw.Stop()

    return [pscustomobject]@{
        ExitCode  = $proc.ExitCode
        StdOut    = $stdout
        StdErr    = $stderr
        ElapsedMs = [math]::Round($sw.Elapsed.TotalMilliseconds, 1)
    }
}

function Get-FirstErrorLine {
    param([string]$StdErr, [string]$StdOut)
    $combined = @($StdErr, $StdOut) -join "`n"
    $lines = $combined -split "`r?`n" | Where-Object { $_.Trim().Length -gt 0 }
    if ($lines.Count -eq 0) {
        return ""
    }
    $errLine = $lines | Where-Object { $_ -match "error|fatal|failed|unsupported" } | Select-Object -First 1
    if (-not $errLine) {
        $errLine = $lines | Select-Object -First 1
    }
    $trimmed = $errLine.Trim()
    if ($trimmed.Length -gt 140) {
        return $trimmed.Substring(0, 137) + "..."
    }
    return $trimmed
}

function Get-SpirvReflectJson {
    param(
        [string]$SpirvCrossExe,
        [string]$SpvPath
    )
    if (-not $SpirvCrossExe -or -not (Test-Path $SpvPath)) {
        return $null
    }
    $res = Invoke-ToolCommand -FilePath $SpirvCrossExe -ArgumentList @($SpvPath, "--reflect")
    if ($res.ExitCode -ne 0 -or -not $res.StdOut) {
        return $null
    }
    try {
        return ($res.StdOut | ConvertFrom-Json)
    } catch {
        return $null
    }
}

function Get-NormalizedBindings {
    param($ReflectJson)
    $categories = @(
        "ubos",
        "ssbos",
        "textures",
        "separate_images",
        "separate_samplers",
        "images",
        "acceleration_structures"
    )
    $list = New-Object System.Collections.Generic.List[string]
    if (-not $ReflectJson) {
        return $list
    }

    foreach ($cat in $categories) {
        $prop = $ReflectJson.PSObject.Properties[$cat]
        if (-not $prop -or -not $prop.Value) {
            continue
        }
        foreach ($item in $prop.Value) {
            $setVal = if ($null -ne $item.set) { [int]$item.set } else { 0 }
            $bindVal = if ($null -ne $item.binding) { [int]$item.binding } else { 0 }
            $blockSize = 0
            if ($null -ne $item.block_size) {
                $blockSize = [int]$item.block_size
            } elseif ($item.type -and $ReflectJson.types) {
                $typeProp = $ReflectJson.types.PSObject.Properties[$item.type]
                if ($typeProp -and $null -ne $typeProp.Value.size) {
                    $blockSize = [int]$typeProp.Value.size
                }
            }
            $list.Add(("{0}|set={1}|binding={2}|size={3}" -f $cat, $setVal, $bindVal, $blockSize))
        }
    }
    $sorted = $list | Sort-Object
    return @($sorted)
}

function Find-UboTypeInfo {
    param(
        $ReflectJson,
        [string]$TypeNameHint,
        [string]$InstanceNameHint
    )
    if (-not $ReflectJson -or -not $ReflectJson.ubos -or -not $ReflectJson.types) {
        return $null
    }
    foreach ($ubo in $ReflectJson.ubos) {
        $typeProp = $ReflectJson.types.PSObject.Properties[$ubo.type]
        if (-not $typeProp) { continue }
        $tInfo = $typeProp.Value
        $typeName = if ($tInfo.name) { [string]$tInfo.name } else { "" }
        $uboName = if ($ubo.name) { [string]$ubo.name } else { "" }
        if ($typeName -eq $TypeNameHint -or $uboName -eq $InstanceNameHint -or $uboName -like "*$TypeNameHint*") {
            $sizeVal = if ($null -ne $ubo.block_size) { [int]$ubo.block_size } elseif ($null -ne $tInfo.size) { [int]$tInfo.size } else { 0 }
            $memberOffsets = @{}
            if ($tInfo.members) {
                foreach ($m in $tInfo.members) {
                    $memberOffsets[[string]$m.name] = [int]$m.offset
                }
            }
            return [pscustomobject]@{
                TypeName      = $typeName
                UboName       = $uboName
                Size          = $sizeVal
                MemberOffsets = $memberOffsets
            }
        }
    }
    return $null
}

function Test-CbufferContract {
    param(
        $UboInfo,
        [int]$ExpectedSize,
        [hashtable]$ExpectedOffsets
    )
    if (-not $UboInfo) {
        return [pscustomobject]@{ Passed = $false; Detail = "UBO not found in reflection" }
    }
    $diffs = New-Object System.Collections.Generic.List[string]
    if ($UboInfo.Size -ne $ExpectedSize) {
        $diffs.Add("size=$($UboInfo.Size) (expected $ExpectedSize)")
    }
    foreach ($key in ($ExpectedOffsets.Keys | Sort-Object)) {
        $expOff = $ExpectedOffsets[$key]
        if (-not $UboInfo.MemberOffsets.ContainsKey($key)) {
            $diffs.Add("missing=$key")
        } elseif ($UboInfo.MemberOffsets[$key] -ne $expOff) {
            $diffs.Add("${key}=$($UboInfo.MemberOffsets[$key]) (expected $expOff)")
        }
    }
    if ($diffs.Count -eq 0) {
        return [pscustomobject]@{ Passed = $true; Detail = "size=$($UboInfo.Size)B, all offsets match" }
    }
    return [pscustomobject]@{ Passed = $false; Detail = ($diffs -join "; ") }
}

# ==============================================================================
# Main Execution
# ==============================================================================
$repoRoot = Resolve-RepoRoot
$hlslDir = Join-Path $repoRoot "Engine\Resources\Shader\hlsl"
if (-not (Test-Path $hlslDir)) {
    throw "HLSL directory not found: $hlslDir"
}

if ($Clean -and (Test-Path $OutDir)) {
    Remove-Item -Recurse -Force $OutDir
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$vulkanBin = if ($env:VULKAN_SDK) { Join-Path $env:VULKAN_SDK "Bin" } else { $null }
$slangcExe = Find-ToolExecutable -ExplicitPath $SlangcPath -CandidatePaths @(
    (Join-Path $repoRoot "Tools\Slang\bin\slangc.exe"),
    $(if ($vulkanBin) { Join-Path $vulkanBin "slangc.exe" })
) -CommandName "slangc"

$dxcExe = Find-ToolExecutable -ExplicitPath $DxcPath -CandidatePaths @(
    $(if ($vulkanBin) { Join-Path $vulkanBin "dxc.exe" })
) -CommandName "dxc"

$spirvCrossExe = Find-ToolExecutable -ExplicitPath "" -CandidatePaths @(
    $(if ($vulkanBin) { Join-Path $vulkanBin "spirv-cross.exe" })
) -CommandName "spirv-cross"

$spirvValExe = Find-ToolExecutable -ExplicitPath "" -CandidatePaths @(
    $(if ($vulkanBin) { Join-Path $vulkanBin "spirv-val.exe" })
) -CommandName "spirv-val"

if (-not $slangcExe) { throw "slangc.exe not found." }
if (-not $dxcExe) { throw "dxc.exe not found." }
if (-not $spirvCrossExe) { throw "spirv-cross.exe not found (required for S2/S3)." }

# S0: Toolchain info
Write-Host "[S0] Checking toolchain versions..." -ForegroundColor Cyan
$slangVer = (Invoke-ToolCommand -FilePath $slangcExe -ArgumentList @("-v")).StdErr.Trim()
if (-not $slangVer) {
    $slangVer = (Invoke-ToolCommand -FilePath $slangcExe -ArgumentList @("-v")).StdOut.Trim()
}
$dxcVer = ((Invoke-ToolCommand -FilePath $dxcExe -ArgumentList @("--version")).StdOut -split "`r?`n" | Select-Object -First 1).Trim()
$spvCrossVer = ((Invoke-ToolCommand -FilePath $spirvCrossExe -ArgumentList @("--version")).StdOut -split "`r?`n" | Select-Object -First 1).Trim()
$spvValStatus = if ($spirvValExe) { $spirvValExe } else { "Not found (skipped)" }
Write-Host "[S0] Done (slangc $slangVer)." -ForegroundColor DarkGray

$shaders = @(
    @{ Name = "fullscreenQuadVS"; File = "fullscreenQuadVS.hlsl"; Stage = "vertex"; Profile = "vs_6_0"; IsRtcs = $false },
    @{ Name = "defaultVS"; File = "defaultVS.hlsl"; Stage = "vertex"; Profile = "vs_6_0"; IsRtcs = $false },
    @{ Name = "defaultPS"; File = "defaultPS.hlsl"; Stage = "fragment"; Profile = "ps_6_0"; IsRtcs = $false },
    @{ Name = "postprocess_tonemappingPS"; File = "postprocess_tonemappingPS.hlsl"; Stage = "fragment"; Profile = "ps_6_0"; IsRtcs = $false },
    @{ Name = "gbufferPS"; File = "gbufferPS.hlsl"; Stage = "fragment"; Profile = "ps_6_0"; IsRtcs = $false },
    @{ Name = "tiledLightCullingCS"; File = "tiledLightCullingCS.hlsl"; Stage = "compute"; Profile = "cs_6_0"; IsRtcs = $false },
    @{ Name = "lightingPS"; File = "lightingPS.hlsl"; Stage = "fragment"; Profile = "ps_6_0"; IsRtcs = $false },
    @{ Name = "raytracedShadowMaskRTCS"; File = "raytracedShadowMaskRTCS.hlsl"; Stage = "compute"; Profile = "cs_6_5"; IsRtcs = $true }
)

$shiftFlags = @("-fvk-b-shift", "0", "all", "-fvk-t-shift", "16", "all", "-fvk-s-shift", "48", "all", "-fvk-u-shift", "64", "all")

$s1Rows = New-Object System.Collections.Generic.List[object]
$s2Rows = New-Object System.Collections.Generic.List[object]
$wgslBindingSummaries = New-Object System.Collections.Generic.List[string]
$reflectCache = @{}

$shaderIdx = 0
$shaderTotal = $shaders.Count
foreach ($s in $shaders) {
    $shaderIdx++
    Write-Host "[S1/S2] [$shaderIdx/$shaderTotal] $($s.Name) ..." -ForegroundColor Cyan
    $srcPath = Join-Path $hlslDir $s.File
    $wgslOut = Join-Path $OutDir ($s.Name + ".wgsl")
    $slangSpvOut = Join-Path $OutDir ($s.Name + ".slang.spv")
    $slangReflectOut = Join-Path $OutDir ($s.Name + ".slang.reflect.json")
    $slangDxilOut = Join-Path $OutDir ($s.Name + ".slang.dxil")
    $dxcSpvOut = Join-Path $OutDir ($s.Name + ".dxc.spv")

    # 1) WGSL
    $wgslArgs = @($srcPath, "-I", $hlslDir, "-target", "wgsl", "-entry", "main", "-stage", $s.Stage) + $shiftFlags + @("-o", $wgslOut)
    $wgslRes = Invoke-ToolCommand -FilePath $slangcExe -ArgumentList $wgslArgs
    $wgslBindingLines = @()
    $dupBindings = @()
    if ($wgslRes.ExitCode -eq 0 -and (Test-Path $wgslOut)) {
        $seenBindings = @{}
        $dupSet = New-Object System.Collections.Generic.List[string]
        $wgslMatches = Select-String -Path $wgslOut -Pattern "(@group\((\d+)\)\s*@binding\((\d+)\)|@binding\((\d+)\)\s*@group\((\d+)\))"
        foreach ($m in $wgslMatches) {
            $lineTrim = $m.Line.Trim()
            $wgslBindingLines += $lineTrim
            if ($lineTrim -match "@group\((\d+)\)\s*@binding\((\d+)\)") {
                $key = "g$($Matches[1]):b$($Matches[2])"
            } elseif ($lineTrim -match "@binding\((\d+)\)\s*@group\((\d+)\)") {
                $key = "g$($Matches[2]):b$($Matches[1])"
            } else {
                continue
            }
            if ($seenBindings.ContainsKey($key)) {
                if ($dupSet -notcontains $key) { $dupSet.Add($key) }
            } else {
                $seenBindings[$key] = $true
            }
        }
        $dupBindings = @($dupSet)
        $wgslBindingSummaries.Add("### $($s.Name).wgsl`n" + ($(if ($wgslBindingLines.Count -gt 0) { ($wgslBindingLines -join "`n") } else { "(no bindings)" })))
    }

    $wgslStatus = if ($wgslRes.ExitCode -eq 0 -and (Test-Path $wgslOut)) {
        $dupNote = if ($dupBindings.Count -gt 0) { ", DUPLICATE_BINDING($($dupBindings -join ', '))" } else { ", bindings=OK($($wgslBindingLines.Count))" }
        "PASS ($((Get-Item $wgslOut).Length)B, $($wgslRes.ElapsedMs)ms$dupNote)"
    } elseif ($s.IsRtcs) {
        "EXPECTED_UNSUPPORTED ($($wgslRes.ElapsedMs)ms): $(Get-FirstErrorLine $wgslRes.StdErr $wgslRes.StdOut)"
    } else {
        "FAIL ($($wgslRes.ElapsedMs)ms): $(Get-FirstErrorLine $wgslRes.StdErr $wgslRes.StdOut)"
    }
    Write-Host "  - WGSL       : $wgslStatus" -ForegroundColor DarkGray

    # 2) SPIR-V (Slang)
    $slangSpvArgs = @($srcPath, "-I", $hlslDir, "-target", "spirv", "-profile", $s.Profile, "-entry", "main", "-stage", $s.Stage, "-D", "__spirv__=1", "-fvk-use-dx-layout") + $shiftFlags + @("-o", $slangSpvOut, "-reflection-json", $slangReflectOut)
    $slangSpvRes = Invoke-ToolCommand -FilePath $slangcExe -ArgumentList $slangSpvArgs
    $spvValTag = ""
    if ($slangSpvRes.ExitCode -eq 0 -and $spirvValExe -and (Test-Path $slangSpvOut)) {
        $valArgs = if ($s.IsRtcs) { @("--target-env", "vulkan1.3", $slangSpvOut) } else { @($slangSpvOut) }
        $valRes = Invoke-ToolCommand -FilePath $spirvValExe -ArgumentList $valArgs
        $spvValTag = if ($valRes.ExitCode -eq 0) { ", val=OK" } else { ", val=FAIL" }
    }
    $slangSpvStatus = if ($slangSpvRes.ExitCode -eq 0 -and (Test-Path $slangSpvOut)) {
        "PASS ($((Get-Item $slangSpvOut).Length)B, $($slangSpvRes.ElapsedMs)ms$spvValTag)"
    } else {
        "FAIL ($($slangSpvRes.ElapsedMs)ms): $(Get-FirstErrorLine $slangSpvRes.StdErr $slangSpvRes.StdOut)"
    }
    Write-Host "  - Slang SPV  : $slangSpvStatus" -ForegroundColor DarkGray

    # 3) DXIL (Slang)
    $slangDxilRes = Invoke-ToolCommand -FilePath $slangcExe -ArgumentList @(
        $srcPath, "-I", $hlslDir, "-target", "dxil", "-profile", $s.Profile, "-entry", "main", "-stage", $s.Stage, "-D", "_DX12_=1", "-o", $slangDxilOut
    )
    $slangDxilStatus = if ($slangDxilRes.ExitCode -eq 0 -and (Test-Path $slangDxilOut)) {
        "PASS ($((Get-Item $slangDxilOut).Length)B, $($slangDxilRes.ElapsedMs)ms)"
    } else {
        "FAIL ($($slangDxilRes.ElapsedMs)ms): $(Get-FirstErrorLine $slangDxilRes.StdErr $slangDxilRes.StdOut)"
    }
    Write-Host "  - Slang DXIL : $slangDxilStatus" -ForegroundColor DarkGray

    # 4) SPIR-V (DXC baseline)
    $dxcArgs = @("-spirv") + $shiftFlags
    if ($s.IsRtcs) { $dxcArgs += @("-fspv-target-env=vulkan1.3") }
    $dxcArgs += @("-T", $s.Profile, "-E", "main", "-Fo", $dxcSpvOut, $srcPath)
    $dxcSpvRes = Invoke-ToolCommand -FilePath $dxcExe -ArgumentList $dxcArgs
    $dxcSpvStatus = if ($dxcSpvRes.ExitCode -eq 0 -and (Test-Path $dxcSpvOut)) {
        "PASS ($((Get-Item $dxcSpvOut).Length)B, $($dxcSpvRes.ElapsedMs)ms)"
    } else {
        "FAIL ($($dxcSpvRes.ElapsedMs)ms): $(Get-FirstErrorLine $dxcSpvRes.StdErr $dxcSpvRes.StdOut)"
    }
    Write-Host "  - DXC SPV    : $dxcSpvStatus" -ForegroundColor DarkGray

    $s1Rows.Add([pscustomobject]@{
        Shader    = $s.Name
        WGSL      = $wgslStatus
        SlangSPV  = $slangSpvStatus
        SlangDXIL = $slangDxilStatus
        DxcSPV    = $dxcSpvStatus
    })

    # S2: Binding Diff via spirv-cross --reflect
    $dxcReflect = Get-SpirvReflectJson -SpirvCrossExe $spirvCrossExe -SpvPath $dxcSpvOut
    $slangReflect = Get-SpirvReflectJson -SpirvCrossExe $spirvCrossExe -SpvPath $slangSpvOut
    $reflectCache[$s.Name] = @{ Dxc = $dxcReflect; Slang = $slangReflect }

    if (-not $dxcReflect -or -not $slangReflect) {
        $s2Rows.Add([pscustomobject]@{
            Shader = $s.Name
            Status = "SKIP (missing SPIR-V reflection)"
            Diff   = ""
        })
    } else {
        $dxcBinds = Get-NormalizedBindings -ReflectJson $dxcReflect
        $slangBinds = Get-NormalizedBindings -ReflectJson $slangReflect
        $onlyDxc = @($dxcBinds | Where-Object { $slangBinds -notcontains $_ })
        $onlySlang = @($slangBinds | Where-Object { $dxcBinds -notcontains $_ })
        if ($onlyDxc.Count -eq 0 -and $onlySlang.Count -eq 0) {
            $s2Rows.Add([pscustomobject]@{
                Shader = $s.Name
                Status = "MATCH ($($dxcBinds.Count) bindings)"
                Diff   = "-"
            })
        } else {
            $diffParts = @()
            if ($onlyDxc.Count -gt 0) { $diffParts += "DXC_ONLY: " + ($onlyDxc -join ", ") }
            if ($onlySlang.Count -gt 0) { $diffParts += "SLANG_ONLY: " + ($onlySlang -join ", ") }
            $s2Rows.Add([pscustomobject]@{
                Shader = $s.Name
                Status = "MISMATCH"
                Diff   = ($diffParts -join " | ")
            })
        }
    }
}

# S3: cbuffer layout gate
Write-Host "[S3] Verifying constant buffer layouts..." -ForegroundColor Cyan
$matExpected = @{
    materialFlags = 0
    roughness     = 4
    metallic      = 8
    cavity        = 12
    baseColor     = 16
    emissiveColor = 32
    ao            = 44
    shadingParams = 48
    specularLevel = 60
}
$lightExpected = @{
    Shadow               = 0
    Cloud                = 336
    CloudShadowLight     = 464
    PlanetRadius         = 476
    HasIBLMaps           = 480
    IBLIntensity         = 484
    UseTiledCulling      = 488
    ShadowAmbientFloor   = 492
    SkyZenithColor       = 496
    SkyIntensity         = 508
    RaytracedShadowLights = 512
    CascadeShadowLight   = 528
    UseAmbientOcclusion  = 544
    CloudShadowStrength  = 552
    CloudShadowScale     = 556
    ProbeGI              = 560
    Aerial               = 624
}

$gbufferDxcInfo = Find-UboTypeInfo -ReflectJson $reflectCache["gbufferPS"].Dxc -TypeNameHint "MaterialConstants" -InstanceNameHint "gMaterial"
$gbufferSlangInfo = Find-UboTypeInfo -ReflectJson $reflectCache["gbufferPS"].Slang -TypeNameHint "MaterialConstants" -InstanceNameHint "gMaterial"
$lightDxcInfo = Find-UboTypeInfo -ReflectJson $reflectCache["lightingPS"].Dxc -TypeNameHint "LightingPassData" -InstanceNameHint "gLightingData"
$lightSlangInfo = Find-UboTypeInfo -ReflectJson $reflectCache["lightingPS"].Slang -TypeNameHint "LightingPassData" -InstanceNameHint "gLightingData"

$s3Checks = @(
    @{ Target = "gbufferPS::MaterialConstants (DXC)"; Res = (Test-CbufferContract -UboInfo $gbufferDxcInfo -ExpectedSize 64 -ExpectedOffsets $matExpected) },
    @{ Target = "gbufferPS::MaterialConstants (Slang)"; Res = (Test-CbufferContract -UboInfo $gbufferSlangInfo -ExpectedSize 64 -ExpectedOffsets $matExpected) },
    @{ Target = "lightingPS::LightingPassData (DXC)"; Res = (Test-CbufferContract -UboInfo $lightDxcInfo -ExpectedSize 656 -ExpectedOffsets $lightExpected) },
    @{ Target = "lightingPS::LightingPassData (Slang)"; Res = (Test-CbufferContract -UboInfo $lightSlangInfo -ExpectedSize 656 -ExpectedOffsets $lightExpected) }
)
$s3Rows = foreach ($c in $s3Checks) {
    [pscustomobject]@{
        Target = $c.Target
        Passed = $c.Res.Passed
        Detail = $c.Res.Detail
    }
}

# Build report.md
$reportLines = New-Object System.Collections.Generic.List[string]
$reportLines.Add("# BamEngine Slang PoC Report (S0 ~ S3)")
$reportLines.Add("")
$reportLines.Add("- Output Dir: ``$OutDir``")
$reportLines.Add("- Timestamp: $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')")
$reportLines.Add("")
$reportLines.Add("## S0. Toolchain & License Notes")
$reportLines.Add("")
$reportLines.Add("- ``slangc``: ``$slangcExe`` (version: ``$slangVer``)")
$reportLines.Add("- ``dxc``: ``$dxcExe`` (version: ``$dxcVer``)")
$reportLines.Add("- ``spirv-cross``: ``$spirvCrossExe`` (version: ``$spvCrossVer``)")
$reportLines.Add("- ``spirv-val``: ``$spvValStatus``")
$reportLines.Add("- License / vcpkg note: Slang is ``Apache-2.0 WITH LLVM-exception``; vcpkg port name is ``shader-slang``.")
$reportLines.Add("")
$reportLines.Add("## S1. Compilation Matrix")
$reportLines.Add("")
$reportLines.Add("| Shader | WGSL (Slang) | SPIR-V (Slang) | DXIL (Slang) | SPIR-V (DXC) |")
$reportLines.Add("| --- | --- | --- | --- | --- |")
foreach ($r in $s1Rows) {
    $reportLines.Add("| $($r.Shader) | $($r.WGSL) | $($r.SlangSPV) | $($r.SlangDXIL) | $($r.DxcSPV) |")
}
$reportLines.Add("")
$reportLines.Add("## S2. Binding Gate (DXC SPIR-V vs Slang SPIR-V)")
$reportLines.Add("")
$reportLines.Add("| Shader | Result | Diff |")
$reportLines.Add("| --- | --- | --- |")
foreach ($r in $s2Rows) {
    $reportLines.Add("| $($r.Shader) | $($r.Status) | $($r.Diff) |")
}
$reportLines.Add("")
$reportLines.Add("## S3. Constant Buffer Layout Gate")
$reportLines.Add("")
$reportLines.Add("| Target | Result | Detail |")
$reportLines.Add("| --- | --- | --- |")
foreach ($r in $s3Rows) {
    $tag = if ($r.Passed) { "PASS" } else { "FAIL" }
    $reportLines.Add("| $($r.Target) | $tag | $($r.Detail) |")
}
$reportLines.Add("")
$reportLines.Add("## WGSL @group / @binding Summary")
$reportLines.Add("")
foreach ($wb in $wgslBindingSummaries) {
    $reportLines.Add($wb)
    $reportLines.Add("")
}

$reportPath = Join-Path $OutDir "report.md"
$reportLines | Set-Content -Path $reportPath -Encoding UTF8

# Console Summary
Write-Host "=== S0 Toolchain ===" -ForegroundColor Cyan
Write-Host "slangc     : $slangcExe ($slangVer)"
Write-Host "dxc        : $dxcExe ($dxcVer)"
Write-Host "spirv-cross: $spirvCrossExe ($spvCrossVer)"
Write-Host "spirv-val  : $spvValStatus"
Write-Host ""
Write-Host "=== S1 Compilation Matrix ===" -ForegroundColor Cyan
$s1Rows | Format-Table -AutoSize
Write-Host "=== S2 Binding Gate ===" -ForegroundColor Cyan
$s2Rows | Format-Table -AutoSize
Write-Host "=== S3 Constant Buffer Layout Gate ===" -ForegroundColor Cyan
$s3Rows | Format-Table -AutoSize
Write-Host "Report saved to: $reportPath" -ForegroundColor Green
