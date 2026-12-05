#Requires -Version 7
<#
.SYNOPSIS
  Offline tests for the KakarotAccess Reloaded package verifier and launcher.

.DESCRIPTION
  Everything runs against DISPOSABLE fixtures under -WorkRoot: a fake AT-Win64-Shipping.exe, a fake
  native mod, fake PRISM DLL and a fake Reloaded bootstrapper that only records what it sees inside
  the fixture process. The real game is never launched or attached to, and the real
  %APPDATA%\Reloaded-Mod-Loader-II pointer is never touched (launches use the TEST build, which
  requires --test-pointer).

  The official Reloaded 1.30.3 loader and .NET 9.0.8 runtime come from the pinned dependency cache
  (offline), so the fixture package exercises the real pin checks.

  -LiveGameExecutable additionally runs the RELEASE launcher's --verify (read-only: hashes
  the installed executable and inspects the proxy DLLs beside it) against the real install.
#>
[CmdletBinding()]
param(
    [string] $WorkRoot,
    [switch] $Keep,
    [Alias('DependencyCachePath')] [string] $FixtureDependencyCachePath,
    [string] $LiveGameExecutable
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$launcherRoot = Split-Path -Parent $PSScriptRoot
$repoRoot = Split-Path -Parent (Split-Path -Parent $launcherRoot)
. (Join-Path $repoRoot 'package.ps1') -LoadFunctionsOnly
$contract = Get-KakarotContract

if ([string]::IsNullOrWhiteSpace($WorkRoot)) {
    $WorkRoot = Join-Path ([IO.Path]::GetTempPath()) ('kakarot-reloaded-tests-' + [Guid]::NewGuid().ToString('N'))
}
$WorkRoot = [IO.Path]::GetFullPath($WorkRoot)
if (Test-Path -LiteralPath $WorkRoot) { throw "WorkRoot already exists: $WorkRoot" }
New-Item -ItemType Directory -Path $WorkRoot | Out-Null

$results = New-Object System.Collections.Generic.List[object]
function Test-Case {
    param([string] $Name, [scriptblock] $Body)
    $started = Get-Date
    try {
        & $Body
        $results.Add([pscustomobject]@{ Result = 'PASS'; Name = $Name; Detail = ''; Seconds = [Math]::Round(((Get-Date) - $started).TotalSeconds, 1) })
        Write-Host "PASS  $Name"
    } catch {
        $results.Add([pscustomobject]@{ Result = 'FAIL'; Name = $Name; Detail = $_.Exception.Message; Seconds = [Math]::Round(((Get-Date) - $started).TotalSeconds, 1) })
        Write-Host "FAIL  $Name :: $($_.Exception.Message)"
    }
}
function Assert-True { param([bool] $Condition, [string] $Message) if (-not $Condition) { throw $Message } }
function Assert-Throws {
    param([scriptblock] $Body, [string] $Pattern)
    try { & $Body } catch {
        if ($_.Exception.Message -notmatch $Pattern) { throw "Threw '$($_.Exception.Message)' instead of /$Pattern/" }
        return
    }
    throw "Expected a failure matching /$Pattern/"
}

# ---- toolchain and fixtures ---------------------------------------------------------------------------

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsRoot = & $vswhere -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -latest -property installationPath
if (-not $vsRoot) { throw 'MSVC C++ tools are required for the fixtures.' }
$fixtureSources = Join-Path $PSScriptRoot 'fixtures'
$bin = Join-Path $WorkRoot 'bin'
New-Item -ItemType Directory -Path $bin | Out-Null

function Build-Fixture {
    param([string] $Source, [string] $Output, [switch] $Exe, [switch] $X86, [switch] $LegacyReader)
    $vcvars = Join-Path $vsRoot ("VC\Auxiliary\Build\" + $(if ($X86) { 'vcvars32.bat' } else { 'vcvars64.bat' }))
    $obj = Join-Path $WorkRoot ('obj-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $obj | Out-Null
    $tail = if ($Exe) { '/link /SUBSYSTEM:WINDOWS' } else { '/LD' }
    $define = if ($LegacyReader) { '/DKA_FIXTURE_LEGACY_READER' } else { '' }
    $command = "call `"$vcvars`" >nul 2>&1 && cl /nologo /O2 /MT /W4 /WX /TC $define `"$Source`" /Fo`"$obj\\`" /Fe`"$Output`" $tail"
    $buildLog = cmd /c $command 2>&1
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $Output)) { $buildLog | Write-Host; throw "Fixture build failed: $Source" }
}

Write-Host "Work root: $WorkRoot"
Build-Fixture (Join-Path $fixtureSources 'fake_native_mod.c') (Join-Path $bin 'fake_native_mod.dll')
Build-Fixture (Join-Path $fixtureSources 'fake_native_mod.c') (Join-Path $bin 'fake_native_mod_x86.dll') -X86
Build-Fixture (Join-Path $fixtureSources 'fake_native_missing_export.c') (Join-Path $bin 'fake_native_missing_export.dll')
Build-Fixture (Join-Path $fixtureSources 'fake_native_mod.c') (Join-Path $bin 'fake_legacy_reader.dll') -LegacyReader
$prism = Join-Path $bin 'prism.dll'
Build-Fixture (Join-Path $fixtureSources 'fake_prism.c') $prism
Build-Fixture (Join-Path $fixtureSources 'fake_game.c') (Join-Path $bin 'fake_game.exe') -Exe
Build-Fixture (Join-Path $fixtureSources 'fake_bootstrapper.c') (Join-Path $bin 'fake_bootstrapper.dll')
Build-Fixture (Join-Path $fixtureSources 'fake_bootstrapper_refuses.c') (Join-Path $bin 'fake_bootstrapper_refuses.dll')

# ---- offline dependency cache for the packager --------------------------------------------------------
# No network in tests: every pinned input is taken from a LOCAL copy whose hash matches the contract
# (the dependency cache or notice files retained from an earlier build) and placed
# under the work root, which the packager then uses as its only cache.
$workCache = Join-Path $WorkRoot 'cache'
New-Item -ItemType Directory -Path $workCache | Out-Null
$kakarotCache = Join-Path $env:LOCALAPPDATA 'KakarotAccess\BuildCache'
$dependencyRoot = if ($FixtureDependencyCachePath) { [IO.Path]::GetFullPath($FixtureDependencyCachePath) } else { $kakarotCache }
function Get-LocalCandidates {
    param([string] $Name, [string] $Sha256, [switch] $Licence)
    $list = New-Object System.Collections.Generic.List[string]
    foreach ($dir in @((Join-Path $dependencyRoot 'prerequisites'), (Join-Path $dependencyRoot 'portable-dotnet-9.0.8'), $dependencyRoot, $kakarotCache)) {
        if (-not (Test-Path -LiteralPath $dir -PathType Container)) { continue }
        foreach ($file in @(Get-ChildItem -LiteralPath $dir -File)) {
            if ($file.Name -ceq $Name -or $file.Name -like "*-$Name" -or ($Sha256 -and $file.Name -like "$Sha256-*")) { $list.Add($file.FullName) }
        }
    }
    if ($Licence) {
        foreach ($dir in @(Get-ChildItem -LiteralPath (Join-Path $repoRoot 'dist') -Directory -ErrorAction SilentlyContinue)) {
            $list.Add((Join-Path $dir.FullName "LICENSES\$Name"))
        }
        $list.Add((Join-Path $repoRoot 'dist\reloaded-build\_deps\minhook-src\LICENSE.txt'))
    }
    return $list.ToArray()
}
function Add-CacheInput {
    param([string] $Name, [string] $Algorithm, [string] $Expected, [string[]] $Sources)
    foreach ($source in @($Sources)) {
        if (-not $source -or -not (Test-Path -LiteralPath $source -PathType Leaf)) { continue }
        if ((Get-FileHash -LiteralPath $source -Algorithm $Algorithm).Hash -cne $Expected.ToUpperInvariant()) { continue }
        $target = Join-Path $workCache $Name
        try { New-Item -ItemType HardLink -Path $target -Target $source -ErrorAction Stop | Out-Null }
        catch { Copy-Item -LiteralPath $source -Destination $target }
        return
    }
    throw "No local copy of pinned input $Name ($Algorithm $Expected). Run package.ps1 once with -AllowDownload to fill the cache."
}
Add-CacheInput $contract.reloaded.release.assetName 'SHA256' $contract.reloaded.release.sha256 (Get-LocalCandidates $contract.reloaded.release.assetName $contract.reloaded.release.sha256)
Add-CacheInput $contract.reloaded.sharedHooks.asset 'SHA256' $contract.reloaded.sharedHooks.sha256 (Get-LocalCandidates $contract.reloaded.sharedHooks.asset $contract.reloaded.sharedHooks.sha256)
foreach ($archive in @($contract.dotnet.archives)) { Add-CacheInput $archive.name 'SHA512' $archive.sha512 (Get-LocalCandidates $archive.name '') }
foreach ($licence in @($contract.dotnet.licenses) + @($contract.reloaded.sharedHooks.license, $contract.prismLicense, $contract.minHookLicense)) {
    Add-CacheInput $licence.name 'SHA256' $licence.sha256 (Get-LocalCandidates $licence.name $licence.sha256 -Licence)
}

# Fixture game layout mirrors the Steam install: <root>\AT.exe + <root>\AT\Binaries\Win64\AT-Win64-Shipping.exe
# (original) and <root>\dlc\Remaster\AT.exe + <root>\dlc\Remaster\AT\Binaries\Win64\AT-Win64-Shipping.exe (HD).
# The root contains spaces like the real install ("DRAGON BALL Z KAKAROT"), so quoting is exercised.
$game = Join-Path $WorkRoot 'game root'
$win64 = Join-Path $game 'AT\Binaries\Win64'
New-Item -ItemType Directory -Path $win64 -Force | Out-Null
$wrapper = Join-Path $game $contract.host.bootstrapLauncher
[IO.File]::WriteAllText($wrapper, 'fixture bootstrap placeholder')
$fixtureHost = Join-Path $win64 $contract.host.executableName
Copy-Item -LiteralPath (Join-Path $bin 'fake_game.exe') -Destination $fixtureHost
$hdRoot = Join-Path $game $contract.host.hd.rootRelativeToGameRoot
$hdWin64 = Join-Path $hdRoot 'AT\Binaries\Win64'
New-Item -ItemType Directory -Path $hdWin64 -Force | Out-Null
$hdWrapper = Join-Path $game $contract.host.hd.bootstrapLauncher
[IO.File]::WriteAllText($hdWrapper, 'fixture HD bootstrap placeholder')
$hdHost = Join-Path $game $contract.host.hd.executable
# A distinct HD identity that still runs: trailing bytes do not affect PE loading.
[IO.File]::WriteAllBytes($hdHost, [byte[]]([IO.File]::ReadAllBytes($fixtureHost) + [Text.Encoding]::ASCII.GetBytes('HD')))
$fixtureHash = (Get-FileHash -LiteralPath $fixtureHost -Algorithm SHA256).Hash
$hdFixtureHash = (Get-FileHash -LiteralPath $hdHost -Algorithm SHA256).Hash
$wrapperFixtureHash = (Get-FileHash -LiteralPath $wrapper -Algorithm SHA256).Hash
$hdWrapperFixtureHash = (Get-FileHash -LiteralPath $hdWrapper -Algorithm SHA256).Hash

$releaseLauncher = (& (Join-Path $launcherRoot 'build.ps1') -OutputPath (Join-Path $bin 'release\KakarotAccess-Launcher.exe')).Path
$testLauncher = (& (Join-Path $launcherRoot 'build.ps1') -OutputPath (Join-Path $bin 'test\KakarotAccess-Launcher.exe') `
    -TestHostSha256 $fixtureHash -TestHdHostSha256 $hdFixtureHash -TestWrapperSha256 $wrapperFixtureHash -TestHdWrapperSha256 $hdWrapperFixtureHash).Path

# ---- package helpers ------------------------------------------------------------------------------------

$version = '0.0.1-fixture.1'
function Copy-LinkedPackage {
    param([string] $Source, [string] $Destination)
    foreach ($item in @(Get-ChildItem -LiteralPath $Source -Recurse -Force)) {
        $relative = $item.FullName.Substring($Source.Length).TrimStart('\')
        $target = Join-Path $Destination $relative
        if ($item.PSIsContainer) { New-Item -ItemType Directory -Path $target -Force | Out-Null; continue }
        New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
        New-Item -ItemType HardLink -Path $target -Target $item.FullName | Out-Null
    }
    return $Destination
}
function Set-PackageFile {
    param([string] $Path, [string] $FromFile, [string] $Text, [byte[]] $Bytes)
    if (Test-Path -LiteralPath $Path) { Remove-Item -LiteralPath $Path -Force }   # break the hard link
    New-Item -ItemType Directory -Path (Split-Path -Parent $Path) -Force | Out-Null
    if ($FromFile) { Copy-Item -LiteralPath $FromFile -Destination $Path }
    elseif ($null -ne $Bytes) { [IO.File]::WriteAllBytes($Path, $Bytes) }
    else { [IO.File]::WriteAllText($Path, $Text, (New-Object Text.UTF8Encoding($false))) }
}
function Update-PackageManifests {
    param([string] $Root, [string] $HostPath = $fixtureHost)
    foreach ($name in @($contract.package.payloadManifest, $contract.package.packageManifest)) {
        $path = Join-Path $Root $name
        if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Force }
    }
    Write-KakarotPayloadManifest -Root $Root -HostPath $HostPath -Version $version
    Write-KakarotPackageManifest -Root $Root -HostPath $HostPath -Version $version -Provenance ([ordered]@{ fixture = 'regenerated by tests' })
}
$variantCounter = 0
function New-Variant {
    param([string] $Label)
    $script:variantCounter++
    return Copy-LinkedPackage -Source $package -Destination (Join-Path $WorkRoot ("v{0:D2}-{1}" -f $script:variantCounter, $Label))
}
function Get-ModRoot { param([string] $Root) Join-Path $Root "$($contract.package.reloadedDirectory)\Mods\$($contract.mod.directory)" }
# PowerShell turns $null into "" for .NET string parameters, and an empty value still DEFINES the
# variable; so variables are removed through the env: drive, never via SetEnvironmentVariable($null).
function Set-ProcessVariable {
    param([string] $Name, [string] $Value)
    if ([string]::IsNullOrEmpty($Value)) { Remove-Item -LiteralPath "env:$Name" -ErrorAction SilentlyContinue }
    else { Set-Item -LiteralPath "env:$Name" -Value $Value }
}
function Invoke-Launcher {
    param([string] $Root, [string[]] $Arguments, [hashtable] $Environment = @{}, [switch] $NoQuoting)
    $saved = @{}
    foreach ($name in $Environment.Keys) { $saved[$name] = [Environment]::GetEnvironmentVariable($name); Set-ProcessVariable $name $Environment[$name] }
    try {
        # Start-Process joins -ArgumentList with spaces and does not quote, so quote like Steam does for
        # %command% (one token per argument). -NoQuoting reproduces an unquoted Launch Options line.
        $tokens = @($Arguments | ForEach-Object { if (-not $NoQuoting -and $_ -match '\s') { '"' + $_ + '"' } else { $_ } })
        $process = Start-Process -FilePath (Join-Path $Root $contract.package.launcherName) -ArgumentList $tokens -Wait -PassThru -NoNewWindow
        return $process.ExitCode
    } finally {
        foreach ($name in $saved.Keys) { Set-ProcessVariable $name $saved[$name] }
    }
}
function Get-FixtureHostProcesses {
    @(Get-Process -Name ([IO.Path]::GetFileNameWithoutExtension($contract.host.executableName)) -ErrorAction SilentlyContinue |
        Where-Object { try { $_.Path -and $_.Path.StartsWith($WorkRoot, [StringComparison]::OrdinalIgnoreCase) } catch { $false } })
}
foreach ($name in 'SteamAppId', 'SteamGameId', 'KA_FIXTURE_MARKER', 'KA_FIXTURE_POINTER', 'KA_FIXTURE_HOLD_MS') {
    Set-ProcessVariable $name $null
}

# ---- 1. package build and verifier -----------------------------------------------------------------------

$package = Join-Path $WorkRoot 'package'
Test-Case 'packager CLI builds and self-verifies a fixture package from pinned inputs (offline)' {
    $out = & pwsh -NoProfile -File (Join-Path $repoRoot 'package.ps1') -OutputPath $package -Version $version `
        -NativeDllPath (Join-Path $bin 'fake_native_mod.dll') -PrismDllPath $prism -LauncherPath $releaseLauncher `
        -GameExecutable $fixtureHost -DependencyCachePath $workCache 2>&1
    Assert-True ($LASTEXITCODE -eq 0) "packager exited $LASTEXITCODE`n$($out | Out-String)"
    Assert-True (Test-Path -LiteralPath (Join-Path $package $contract.package.payloadManifest)) 'payload.sha256 missing'
}
if (-not (Test-Path -LiteralPath $package)) { throw 'Fixture package was not built; later tests depend on it.' }

Test-Case 'verifier accepts the genuine native-mod package' {
    $summary = Test-KakarotReloadedPackage -Path $package
    Assert-True ($summary.ModId -ceq $contract.mod.id -and $summary.Reloaded -ceq '1.30.3') 'unexpected summary'
}
Test-Case 'verifier CLI accepts the package' {
    $out = & pwsh -NoProfile -File (Join-Path $repoRoot 'package.ps1') -VerifyPath $package 2>&1
    Assert-True ($LASTEXITCODE -eq 0) "verify exited $LASTEXITCODE`n$($out | Out-String)"
}
Test-Case 'genuine native ModConfig: official 1.30.3 fields, ModNativeDll64 only' {
    $mod = [IO.File]::ReadAllText((Join-Path (Get-ModRoot $package) 'ModConfig.json')) | ConvertFrom-Json
    Assert-True ($mod.ModNativeDll64 -ceq 'KakarotAccess.Native.dll' -and $mod.ModDll -ceq '' -and $mod.ModNativeDll32 -ceq '') 'native fields wrong'
    Assert-True ((@($mod.SupportedAppId) -join ',') -ceq 'at-win64-shipping.exe') 'SupportedAppId wrong'
    $resources = Join-Path (Get-ModRoot $package) 'Resources'
    Assert-True (Test-Path -LiteralPath (Join-Path $resources 'lang\en.txt')) 'English messages missing'
    Assert-True (Test-Path -LiteralPath (Join-Path $resources 'prism.dll')) 'PRISM runtime missing'
    Assert-True (-not (Test-Path -LiteralPath (Join-Path (Get-ModRoot $package) 'Scripts'))) 'legacy script directory present'
}
Test-Case 'package carries one profile per route; the HD profile binds the derived dlc\Remaster executable' {
    $original = [IO.File]::ReadAllText((Join-Path $package "Reloaded-II\Apps\$($contract.host.appId)\AppConfig.json")) | ConvertFrom-Json
    $hd = [IO.File]::ReadAllText((Join-Path $package "Reloaded-II\$($contract.host.hd.appsDirectory)\$($contract.host.appId)\AppConfig.json")) | ConvertFrom-Json
    Assert-True ($original.AppLocation -ceq $fixtureHost -and $original.WorkingDirectory -ceq $game -and $original.AppArguments -ceq 'AT') 'original profile wrong'
    Assert-True ($hd.AppLocation -ceq $hdHost -and $hd.WorkingDirectory -ceq $hdRoot -and $hd.AppArguments -ceq 'AT') "HD profile wrong: $($hd.AppLocation) / $($hd.WorkingDirectory)"
    Assert-True ($original.AppId -ceq $hd.AppId -and $hd.AppId -ceq 'at-win64-shipping.exe') 'both profiles must carry the shared AppId'
    $payload = [IO.File]::ReadAllLines((Join-Path $package $contract.package.payloadManifest))
    Assert-True ($payload[2] -ceq "host`t$fixtureHost" -and $payload[3] -ceq "host-hd`t$hdHost") "payload bindings: $($payload[2]) / $($payload[3])"
}
Test-Case 'verifier refuses an HD profile that points elsewhere, and a package missing the HD profile' {
    $root = New-Variant 'hdprofile'
    $path = Join-Path $root "Reloaded-II\$($contract.host.hd.appsDirectory)\$($contract.host.appId)\AppConfig.json"
    Set-PackageFile -Path $path -Text (New-AppConfigJson -Contract $contract -HostPath $fixtureHost -Route hd)
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'not the expected profile for the bound hd executable'
    $root = New-Variant 'nohdprofile'
    Remove-Item -LiteralPath (Join-Path $root "Reloaded-II\$($contract.host.hd.appsDirectory)") -Recurse -Force
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'Unexpected Reloaded-II layout'
}
Test-Case 'verifier refuses a payload whose HD binding is not derived from the original' {
    $root = New-Variant 'hdbinding'
    Update-PackageManifests $root
    $path = Join-Path $root $contract.package.payloadManifest
    $lines = [IO.File]::ReadAllLines($path)
    $lines[3] = "host-hd`t$fixtureHost"
    Set-PackageFile -Path $path -Text (($lines -join "`n") + "`n")
    Remove-Item -LiteralPath (Join-Path $root $contract.package.packageManifest) -Force
    Write-KakarotPackageManifest -Root $root -HostPath $fixtureHost -Version $version -Provenance ([ordered]@{ fixture = 'hd binding tamper' })
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'binds the HD build to'
}
Test-Case 'verifier refuses a path other than the requested Steam installation' {
    Assert-Throws { Test-KakarotReloadedPackage -Path $package -ExpectedGameExecutable $hdHost } 'bound to a different game executable'
}
Test-Case 'verifier refuses a managed-entry ModConfig (ModDll set)' {
    $root = New-Variant 'moddll'
    $path = Join-Path (Get-ModRoot $root) 'ModConfig.json'
    $text = [IO.File]::ReadAllText($path).Replace('"ModDll": ""', '"ModDll": "KakarotAccess.dll"')
    Set-PackageFile -Path $path -Text $text
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'official native-mod configuration'
}
Test-Case 'verifier refuses a ModConfig naming another native DLL' {
    $root = New-Variant 'modnative'
    $path = Join-Path (Get-ModRoot $root) 'ModConfig.json'
    Set-PackageFile -Path $path -Text ([IO.File]::ReadAllText($path).Replace('KakarotAccess.Native.dll', 'Other.Native.dll'))
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'official native-mod configuration'
}
Test-Case 'verifier refuses a native DLL without ReloadedStart' {
    $root = New-Variant 'noexport'
    Set-PackageFile -Path (Join-Path (Get-ModRoot $root) 'KakarotAccess.Native.dll') -FromFile (Join-Path $bin 'fake_native_missing_export.dll')
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'does not export ReloadedStart'
}
Test-Case 'verifier refuses the retired script host export layout' {
    $root = New-Variant 'legacy-reader'
    Set-PackageFile -Path (Join-Path (Get-ModRoot $root) 'KakarotAccess.Native.dll') -FromFile (Join-Path $bin 'fake_legacy_reader.dll')
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'does not export KakarotAccessNativeRuntime'
}
Test-Case 'verifier refuses an x86 native DLL' {
    $root = New-Variant 'x86'
    Set-PackageFile -Path (Join-Path (Get-ModRoot $root) 'KakarotAccess.Native.dll') -FromFile (Join-Path $bin 'fake_native_mod_x86.dll')
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'not an x64'
}
Test-Case 'verifier refuses an incomplete payload (missing runtime file)' {
    $root = New-Variant 'missing'
    Remove-Item -LiteralPath (Join-Path $root "$($contract.package.runtimeDirectory)\ThirdPartyNotices.txt") -Force
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'Missing file'
}
Test-Case 'verifier refuses an unlisted extra file' {
    $root = New-Variant 'extra'
    Set-PackageFile -Path (Join-Path (Get-ModRoot $root) 'Scripts\extra.lua') -Text 'return 1'
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'Unexpected file'
}
Test-Case 'verifier refuses a modified Reloaded loader even with regenerated manifests' {
    $root = New-Variant 'loader'
    $path = Join-Path $root "$($contract.package.reloadedDirectory)\Loader\X64\Reloaded.Mod.Loader.deps.json"
    Set-PackageFile -Path $path -Text ([IO.File]::ReadAllText($path) + ' ')
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'not the pinned 1\.30\.3'
}
Test-Case 'verifier refuses a mod outside the allowlist' {
    $root = New-Variant 'secondmod'
    Set-PackageFile -Path (Join-Path $root "$($contract.package.reloadedDirectory)\Mods\Other\ModConfig.json") -Text '{}'
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'exactly KakarotAccess and the pinned Shared Hooks'
}
Test-Case 'verifier refuses a missing mandatory Shared Hooks file even with new manifests' {
    $root = New-Variant 'missing-shared-hooks'
    $file = Join-Path $root "$($contract.package.reloadedDirectory)\Mods\$($contract.reloaded.sharedHooks.id)\x64\Reloaded.Hooks.ReloadedII.dll"
    Remove-Item -LiteralPath $file
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'Shared Hooks file differs from its official pin'
}
Test-Case 'verifier refuses an AppConfig for another executable' {
    $root = New-Variant 'appconfig'
    $path = Join-Path $root "$($contract.package.reloadedDirectory)\Apps\$($contract.host.appId)\AppConfig.json"
    Set-PackageFile -Path $path -Text ([IO.File]::ReadAllText($path).Replace('"AutoInject": false', '"AutoInject": true'))
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'expected profile'
}
Test-Case 'verifier refuses a Lua file even after the manifests have been regenerated' {
    $root = New-Variant 'devjunk'
    Set-PackageFile -Path (Join-Path (Get-ModRoot $root) 'Resources\lang\dev_log.lua') -Text 'return {}'
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'legacy runtime file'
}
Test-Case 'verifier refuses a packaged TEST launcher' {
    $root = New-Variant 'testlauncher'
    Set-PackageFile -Path (Join-Path $root $contract.package.launcherName) -FromFile $testLauncher
    Update-PackageManifests $root
    Assert-Throws { Test-KakarotReloadedPackage -Path $root } 'TEST build'
}
Test-Case 'packager refuses a native DLL without ReloadedStart before staging' {
    Assert-Throws {
        Build-KakarotReloadedPackage -Options @{ OutputPath = (Join-Path $WorkRoot 'never'); Version = $version
            NativeDllPath = (Join-Path $bin 'fake_native_missing_export.dll'); PrismDllPath = $prism; LauncherPath = $releaseLauncher
            GameExecutable = $fixtureHost }
    } 'does not export ReloadedStart'
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $WorkRoot 'never'))) 'output was created'
}

# ---- 2. release launcher: wrong-EXE rejection (preflight only) --------------------------------------------

Test-Case 'release launcher refuses the fixture executable (hash is not the original Steam x64)' {
    $code = Invoke-Launcher -Root $package -Arguments @('--verify', '--quiet')
    Assert-True ($code -eq 11) "expected 11 UnsupportedHost, got $code"
    Assert-True ((Get-Content -LiteralPath (Join-Path $package 'Logs\launcher.log') -Raw) -match 'Host rejected') 'log lacks the rejection'
}
Test-Case 'release launcher refuses a package bound to the HD-path executable as its original' {
    $root = New-Variant 'hdhost'
    $appPath = Join-Path $root "$($contract.package.reloadedDirectory)\Apps\$($contract.host.appId)\AppConfig.json"
    Set-PackageFile -Path $appPath -Text (New-AppConfigJson -Contract $contract -HostPath $hdHost)
    Update-PackageManifests $root -HostPath $hdHost
    $code = Invoke-Launcher -Root $root -Arguments @('--verify', '--quiet')
    Assert-True ($code -eq 11) "expected 11 UnsupportedHost, got $code"
}
Test-Case 'release launcher routes Steam HD/original wrappers but refuses the fixture images (real pins)' {
    # The fixture wrappers are not the pinned Steam files, so routing itself must refuse first (11),
    # naming the wrapper in the log; the shipping images are never reached.
    foreach ($case in @(@{ Cmd = $wrapper; Label = 'original' }, @{ Cmd = $hdWrapper; Label = 'HD' })) {
        $code = Invoke-Launcher -Root $package -Arguments @('--verify', '--quiet', '--steam', $case.Cmd)
        Assert-True ($code -eq 11) "$($case.Label) wrapper returned $code"
        $log = Get-Content -LiteralPath (Join-Path $package 'Logs\launcher.log') -Raw
        Assert-True ($log -match 'is not the pinned file') "$($case.Label): log lacks the wrapper pin failure"
    }
    $code = Invoke-Launcher -Root $package -Arguments @('--verify', '--quiet', '--hd')
    Assert-True ($code -eq 11) "--hd with the fixture HD image returned $code"
    Assert-True ((Get-Content -LiteralPath (Join-Path $package 'Logs\launcher.log') -Raw) -match 'Route hd .*Host rejected|Host rejected') '--hd log lacks the host rejection'
}
Test-Case 'release launcher: --bind moves the package to another game folder and back' {
    $root = New-Variant 'bind'
    foreach ($name in @($contract.package.payloadManifest, "$($contract.package.reloadedDirectory)\Apps\$($contract.host.appId)\AppConfig.json",
                        "$($contract.package.reloadedDirectory)\$($contract.host.hd.appsDirectory)\$($contract.host.appId)\AppConfig.json")) {
        $path = Join-Path $root $name
        Set-PackageFile -Path $path -Bytes ([IO.File]::ReadAllBytes($path))   # own copy, not the shared hard link
    }
    $moved = Copy-LinkedPackage -Source $game -Destination (Join-Path $WorkRoot 'moved game folder')
    $code = Invoke-Launcher -Root $root -Arguments @('--quiet', '--bind', $moved)
    Assert-True ($code -eq 0) "bind returned $code"
    $payload = Get-Content -LiteralPath (Join-Path $root $contract.package.payloadManifest)
    Assert-True ($payload[2] -eq "host`t$(Join-Path $moved ($fixtureHost.Substring($game.Length).TrimStart('\')))") "host line: $($payload[2])"
    $config = Get-Content -Raw -LiteralPath (Join-Path $root "$($contract.package.reloadedDirectory)\$($contract.host.hd.appsDirectory)\$($contract.host.appId)\AppConfig.json")
    Assert-True ($config.Contains(((Join-Path $moved 'dlc') -replace '\\', '\\'))) 'HD profile does not name the new folder with its separator'
    # The payload still verifies: the fixture host is refused for its hash (11), not the package (12).
    $code = Invoke-Launcher -Root $root -Arguments @('--verify', '--quiet')
    Assert-True ($code -eq 11) "verify after bind returned $code"
    $code = Invoke-Launcher -Root $root -Arguments @('--quiet', '--bind', $game)
    Assert-True ($code -eq 0) "bind back returned $code"
    $code = Invoke-Launcher -Root $root -Arguments @('--quiet', '--bind', (Join-Path $WorkRoot 'not a game'))
    Assert-True ($code -eq 12) "bind to a folder without the game returned $code"
    Assert-True ((Get-Content -LiteralPath (Join-Path $root $contract.package.payloadManifest))[2] -eq "host`t$fixtureHost") 'a refused bind changed the package'
}
Test-Case 'release launcher: --hd and --steam are exclusive' {
    $code = Invoke-Launcher -Root $package -Arguments @('--verify', '--quiet', '--hd', '--steam', $hdWrapper)
    Assert-True ($code -eq 10) "expected 10 InvalidArguments, got $code"
}
Test-Case 'release launcher enforces the official Reloaded pins even with regenerated manifests' {
    $root = New-Variant 'pins'
    $path = Join-Path $root "$($contract.package.reloadedDirectory)\Loader\X64\Reloaded.Mod.Loader.deps.json"
    Set-PackageFile -Path $path -Text ([IO.File]::ReadAllText($path) + ' ')
    Update-PackageManifests $root
    $code = Invoke-Launcher -Root $root -Arguments @('--verify', '--quiet')
    Assert-True ($code -eq 12) "expected 12 MissingPayload, got $code"
    Assert-True ((Get-Content -LiteralPath (Join-Path $root 'Logs\launcher.log') -Raw) -match 'differs from its official pin') 'log lacks the pin failure'
}
Test-Case 'release launcher rejects unknown arguments' {
    $code = Invoke-Launcher -Root $package -Arguments @('--quiet', '--game', 'C:\x.exe')
    Assert-True ($code -eq 10) "expected 10 InvalidArguments, got $code"
}

# ---- 3. TEST launcher (fixture hash allowed): legacy proxy, payload, lease and launch ---------------------

$e2e = New-Variant 'e2e'
Set-PackageFile -Path (Join-Path $e2e $contract.package.launcherName) -FromFile $testLauncher
$bootstrapperPath = Join-Path $e2e "$($contract.package.reloadedDirectory)\Loader\X64\Bootstrapper\Reloaded.Mod.Loader.Bootstrapper.dll"
Set-PackageFile -Path $bootstrapperPath -FromFile (Join-Path $bin 'fake_bootstrapper.dll')
Update-PackageManifests $e2e
$skip = @('--quiet', '--test-skip-steam')

Test-Case 'test launcher preflight passes for the fixture host' {
    $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip)
    Assert-True ($code -eq 0) "expected 0, got $code"
}
Test-Case 'Steam command routes by wrapper: original -> original build, dlc\Remaster -> HD build, else refused' {
    $log = Join-Path $e2e 'Logs\launcher.log'
    $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip + @('--steam', $wrapper))
    Assert-True ($code -eq 0) "original wrapper returned $code"
    Assert-True ((Get-Content -LiteralPath $log -Raw) -match 'Steam supplied the DRAGON BALL Z: KAKAROT \(original\) launch wrapper.*\n.*Route original') 'original route not logged'
    $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip + @('--steam', $hdWrapper))
    Assert-True ($code -eq 0) "HD wrapper returned $code"
    $text = Get-Content -LiteralPath $log -Raw
    Assert-True ($text -match 'Steam supplied the DRAGON BALL Z: KAKAROT HD \(dlc\\Remaster\) launch wrapper') 'HD wrapper not recognised'
    Assert-True ($text -match "Route hd \(.*UE4\.27\); executable [^\r\n]*dlc\\Remaster\\AT\\Binaries\\Win64\\AT-Win64-Shipping\.exe") 'HD route did not select the dlc\Remaster executable'
    Assert-True ($text -match 'Host validated: DRAGON BALL Z: KAKAROT HD') 'HD image was not validated'
    $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip + @('--steam', $fixtureHost))
    Assert-True ($code -eq 11) "a shipping executable as the Steam command returned $code"
    $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip + @('--steam', (Join-Path $WorkRoot 'bin\fake_game.exe')))
    Assert-True ($code -eq 11) "a foreign path as the Steam command returned $code"
}
Test-Case 'an unquoted Steam command (path with spaces) is reassembled; extra launch arguments are refused' {
    $log = Join-Path $e2e 'Logs\launcher.log'
    $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip + @('--steam', $hdWrapper)) -NoQuoting
    Assert-True ($code -eq 0) "unquoted HD wrapper path returned $code"
    Assert-True ((Get-Content -LiteralPath $log -Raw) -match 'arrived as several unquoted arguments') 'unquoted arrival not logged'
    $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip + @('--steam', $hdWrapper, '-windowed'))
    Assert-True ($code -eq 10) "extra Steam argument returned $code"
    Assert-True ((Get-Content -LiteralPath $log -Raw) -match 'received 2 arguments instead of one launch command') 'extra-argument refusal not logged'
    $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip + @('--steam'))
    Assert-True ($code -eq 10) "bare --steam returned $code"
}
Test-Case 'a Steam wrapper with the right path but a changed file is refused (hash pin)' {
    $saved = [IO.File]::ReadAllBytes($hdWrapper)
    [IO.File]::WriteAllText($hdWrapper, 'tampered HD bootstrap placeholder')
    try {
        $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip + @('--steam', $hdWrapper))
        Assert-True ($code -eq 11) "tampered HD wrapper returned $code"
        Assert-True ((Get-Content -LiteralPath (Join-Path $e2e 'Logs\launcher.log') -Raw) -match 'is not the pinned file') 'log lacks the wrapper pin failure'
    } finally { [IO.File]::WriteAllBytes($hdWrapper, $saved) }
}
Test-Case 'HD route: --hd preflight passes; a changed HD image is refused; a UE4SS proxy beside the HD exe blocks only HD' {
    $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify', '--hd') + $skip)
    Assert-True ($code -eq 0) "--hd preflight returned $code"
    $saved = [IO.File]::ReadAllBytes($hdHost)
    [IO.File]::WriteAllBytes($hdHost, [byte[]]($saved + [Text.Encoding]::ASCII.GetBytes('X')))
    try {
        $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify', '--hd') + $skip)
        Assert-True ($code -eq 11) "changed HD image returned $code"
    } finally { [IO.File]::WriteAllBytes($hdHost, $saved) }
    $proxy = Join-Path $hdWin64 'dwmapi.dll'
    [IO.File]::WriteAllBytes($proxy, [Text.Encoding]::ASCII.GetBytes('MZ...proxy for UE4SS.dll...'))
    try {
        $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify', '--hd') + $skip)
        Assert-True ($code -eq 21) "HD route with a UE4SS proxy returned $code"
        $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip)
        Assert-True ($code -eq 0) "original route was blocked by the HD-side proxy ($code)"
    } finally { Remove-Item -LiteralPath $proxy -Force }
}
Test-Case 'either edition running blocks a launch of the other' {
    $process = $null
    Set-ProcessVariable 'KA_FIXTURE_HOLD_MS' '20000'
    try {
        $process = Start-Process -FilePath $hdHost -PassThru
        Start-Sleep -Milliseconds 300
        $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip)
        Assert-True ($code -eq 23) "original route with the HD build running returned $code"
    } finally {
        Set-ProcessVariable 'KA_FIXTURE_HOLD_MS' $null
        if ($process) { Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue }
    }
}
Test-Case 'refuses to start while a UE4SS proxy (dwmapi.dll) would load' {
    $proxy = Join-Path $win64 'dwmapi.dll'
    [IO.File]::WriteAllBytes($proxy, [Text.Encoding]::ASCII.GetBytes("MZ...proxy for UE4SS.dll..."))
    try {
        $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip)
        Assert-True ($code -eq 21) "expected 21 LegacyLoaderPresent, got $code"
    } finally { Remove-Item -LiteralPath $proxy -Force }
}
Test-Case 'refuses an unmarked proxy beside UE4SS.dll' {
    $proxy = Join-Path $win64 'version.dll'
    $loader = Join-Path $win64 'UE4SS.dll'
    [IO.File]::WriteAllBytes($proxy, [byte[]](1..64))
    [IO.File]::WriteAllBytes($loader, [byte[]](1..64))
    try {
        $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip)
        Assert-True ($code -eq 21) "expected 21 LegacyLoaderPresent, got $code"
    } finally { Remove-Item -LiteralPath $proxy, $loader -Force }
}
Test-Case 'UE4SS.dll without any proxy does not block (it would not load)' {
    $loader = Join-Path $win64 'UE4SS.dll'
    [IO.File]::WriteAllBytes($loader, [byte[]](1..64))
    try {
        $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip)
        Assert-True ($code -eq 0) "expected 0, got $code"
    } finally { Remove-Item -LiteralPath $loader -Force }
}
Test-Case 'launcher refuses an incomplete payload' {
    $root = Copy-LinkedPackage -Source $e2e -Destination (Join-Path $WorkRoot 'e2e-missing')
    Remove-Item -LiteralPath (Join-Path $root "$($contract.package.runtimeDirectory)\ThirdPartyNotices.txt") -Force
    $code = Invoke-Launcher -Root $root -Arguments (@('--verify') + $skip)
    Assert-True ($code -eq 12) "expected 12 MissingPayload, got $code"
}
Test-Case 'launcher refuses a same-size modification of a critical file' {
    $root = Copy-LinkedPackage -Source $e2e -Destination (Join-Path $WorkRoot 'e2e-tamper')
    $path = Join-Path (Get-ModRoot $root) 'Resources\lang\en.txt'
    $bytes = [IO.File]::ReadAllBytes($path)
    $bytes[0] = [byte](($bytes[0] + 1) % 256)
    Set-PackageFile -Path $path -Bytes $bytes
    $code = Invoke-Launcher -Root $root -Arguments (@('--verify') + $skip)
    Assert-True ($code -eq 12) "expected 12 MissingPayload, got $code"
}
Test-Case 'launcher refuses an extra Reloaded mod folder' {
    $root = Copy-LinkedPackage -Source $e2e -Destination (Join-Path $WorkRoot 'e2e-secondmod')
    New-Item -ItemType Directory -Path (Join-Path $root "$($contract.package.reloadedDirectory)\Mods\Universal") | Out-Null
    $code = Invoke-Launcher -Root $root -Arguments (@('--verify') + $skip)
    Assert-True ($code -eq 12) "expected 12 MissingPayload, got $code"
}
Test-Case 'launcher refuses while the bound executable is already running' {
    $process = $null
    Set-ProcessVariable 'KA_FIXTURE_HOLD_MS' '20000'
    try {
        $process = Start-Process -FilePath $fixtureHost -PassThru
        Start-Sleep -Milliseconds 300
        $code = Invoke-Launcher -Root $e2e -Arguments (@('--verify') + $skip)
        Assert-True ($code -eq 23) "expected 23 AlreadyRunning, got $code"
    } finally {
        Set-ProcessVariable 'KA_FIXTURE_HOLD_MS' $null
        if ($process) { Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue }
    }
}
Test-Case 'test build refuses to launch without --test-pointer (real AppData is never leased)' {
    $code = Invoke-Launcher -Root $e2e -Arguments $skip
    Assert-True ($code -eq 10) "expected 10 InvalidArguments, got $code"
    Assert-True (@(Get-FixtureHostProcesses).Count -eq 0) 'a fixture process was started'
}

$pointerDir = Join-Path $WorkRoot 'appdata\Reloaded-Mod-Loader-II'
New-Item -ItemType Directory -Path $pointerDir -Force | Out-Null
$pointer = Join-Path $pointerDir 'ReloadedII.json'
$backup = "$pointer.kakarotaccess_backup"
$markerDir = Join-Path $WorkRoot 'markers'
New-Item -ItemType Directory -Path $markerDir | Out-Null
$leaseContent = $null
function Invoke-FixtureLaunch {
    param([string] $Root, [string] $Name, [string[]] $Extra = @())
    $marker = Join-Path $markerDir "$Name.txt"
    $code = Invoke-Launcher -Root $Root -Arguments (@('--test-pointer', $pointer) + $skip + $Extra) -Environment @{
        KA_FIXTURE_MARKER = $marker; KA_FIXTURE_POINTER = $pointer }
    return [pscustomobject]@{ Code = $code; Marker = $marker }
}
function Read-Marker {
    param([string] $Path)
    $map = @{}
    foreach ($line in [IO.File]::ReadAllLines($Path)) { $i = $line.IndexOf('='); if ($i -gt 0) { $map[$line.Substring(0, $i)] = $line.Substring($i + 1) } }
    return $map
}

Test-Case 'end-to-end: suspended start, image check, bootstrapper injection, lease restored' {
    [IO.File]::WriteAllText($pointer, 'ORIGINAL-POINTER')
    $run = Invoke-FixtureLaunch -Root $e2e -Name 'launch'
    Assert-True ($run.Code -eq 0) "expected 0, got $($run.Code); log: $(Get-Content -LiteralPath (Join-Path $e2e 'Logs\launcher.log') -Raw)"
    Assert-True (Test-Path -LiteralPath $run.Marker) 'the fake bootstrapper never ran inside the fixture process'
    $seen = Read-Marker $run.Marker
    $runtime = Join-Path $e2e $contract.package.runtimeDirectory
    Assert-True ($seen.process -ieq $fixtureHost) "wrong process image: $($seen.process)"
    Assert-True ($seen.commandLine -ceq "`"$fixtureHost`" AT") "wrong command line: $($seen.commandLine)"
    Assert-True ($seen.cwd.TrimEnd('\') -ieq $game) "wrong working directory: $($seen.cwd)"
    Assert-True ($seen.DOTNET_ROOT -ieq $runtime -and $seen.DOTNET_ROOT_X64 -ieq $runtime) "wrong private runtime: $($seen.DOTNET_ROOT)"
    Assert-True ($seen.SteamAppId -ceq '851850' -and $seen.SteamGameId -ceq '851850') "wrong Steam environment: $($seen.SteamAppId)"
    Assert-True ($seen.KAKAROT_ACCESS_HOST -ceq 'original') "wrong route variable: $($seen.KAKAROT_ACCESS_HOST)"
    Assert-True ($seen.pointerCopied -ceq 'yes') 'pointer not readable during the session'
    $script:leaseContent = [IO.File]::ReadAllText("$($run.Marker).pointer")
    $lease = $script:leaseContent | ConvertFrom-Json
    $reloadedRoot = Join-Path $e2e $contract.package.reloadedDirectory
    Assert-True ($lease.LoaderPath64 -ieq (Join-Path $reloadedRoot 'Loader\X64\Reloaded.Mod.Loader.dll')) "lease LoaderPath64: $($lease.LoaderPath64)"
    Assert-True ($lease.ModConfigDirectory -ieq (Join-Path $reloadedRoot 'Mods') -and $lease.ApplicationConfigDirectory -ieq (Join-Path $reloadedRoot 'Apps')) 'lease directories'
    Assert-True ([IO.File]::ReadAllText($pointer) -ceq 'ORIGINAL-POINTER') 'original pointer not restored'
    Assert-True (-not (Test-Path -LiteralPath $backup)) 'backup left behind'
    Assert-True (@(Get-FixtureHostProcesses).Count -eq 0) 'fixture process still running'
    $log = Get-Content -LiteralPath (Join-Path $e2e 'Logs\launcher.log') -Raw
    Assert-True ($log -match '(?s)Injected the Reloaded bootstrapper.*native reader reported ready.*restored the original Reloaded pointer.*Game exited') 'startup did not restore the profile before game exit'
}
Test-Case 'end-to-end HD route (--steam dlc\Remaster\AT.exe): HD image, HD working directory, Apps-HD lease, pointer restored' {
    [IO.File]::WriteAllText($pointer, 'ORIGINAL-BEFORE-HD')
    $run = Invoke-FixtureLaunch -Root $e2e -Name 'launch-hd' -Extra @('--steam', $hdWrapper)
    Assert-True ($run.Code -eq 0) "expected 0, got $($run.Code); log: $(Get-Content -LiteralPath (Join-Path $e2e 'Logs\launcher.log') -Raw)"
    Assert-True (Test-Path -LiteralPath $run.Marker) 'the fake bootstrapper never ran inside the HD fixture process'
    $seen = Read-Marker $run.Marker
    Assert-True ($seen.process -ieq $hdHost) "wrong process image: $($seen.process)"
    Assert-True ($seen.commandLine -ceq "`"$hdHost`" AT") "wrong command line: $($seen.commandLine)"
    Assert-True ($seen.cwd.TrimEnd('\') -ieq $hdRoot) "wrong working directory: $($seen.cwd) (expected the HD wrapper folder $hdRoot)"
    Assert-True ($seen.KAKAROT_ACCESS_HOST -ceq 'hd') "wrong route variable: $($seen.KAKAROT_ACCESS_HOST)"
    Assert-True ($seen.SteamAppId -ceq '851850') "wrong Steam environment: $($seen.SteamAppId)"
    $lease = [IO.File]::ReadAllText("$($run.Marker).pointer") | ConvertFrom-Json
    $reloadedRoot = Join-Path $e2e $contract.package.reloadedDirectory
    Assert-True ($lease.ApplicationConfigDirectory -ieq (Join-Path $reloadedRoot $contract.host.hd.appsDirectory)) "HD lease must expose only Apps-HD: $($lease.ApplicationConfigDirectory)"
    Assert-True ($lease.ModConfigDirectory -ieq (Join-Path $reloadedRoot 'Mods') -and $lease.LoaderPath64 -ieq (Join-Path $reloadedRoot 'Loader\X64\Reloaded.Mod.Loader.dll')) 'HD lease shares the loader and mods'
    Assert-True ([IO.File]::ReadAllText($pointer) -ceq 'ORIGINAL-BEFORE-HD') 'original pointer not restored after the HD session'
    Assert-True (-not (Test-Path -LiteralPath $backup)) 'backup left behind'
    Assert-True (@(Get-FixtureHostProcesses).Count -eq 0) 'HD fixture process still running'
    $hdAppId = Join-Path $hdWin64 'steam_appid.txt'
    Assert-True (-not (Test-Path -LiteralPath $hdAppId)) 'a steam_appid.txt was left beside the HD executable'
}
Test-Case 'end-to-end HD route via --hd matches the Steam-routed HD launch' {
    [IO.File]::WriteAllText($pointer, 'ORIGINAL-BEFORE-HD-FLAG')
    $run = Invoke-FixtureLaunch -Root $e2e -Name 'launch-hd-flag' -Extra @('--hd')
    Assert-True ($run.Code -eq 0) "expected 0, got $($run.Code)"
    $seen = Read-Marker $run.Marker
    Assert-True ($seen.process -ieq $hdHost -and $seen.KAKAROT_ACCESS_HOST -ceq 'hd' -and $seen.cwd.TrimEnd('\') -ieq $hdRoot) 'the --hd launch differs from the Steam-routed HD launch'
    Assert-True ([IO.File]::ReadAllText($pointer) -ceq 'ORIGINAL-BEFORE-HD-FLAG') 'pointer not restored'
}
Test-Case 'an abandoned HD-route pointer is recognised as ours and replaced by the original route' {
    $hdContent = [IO.File]::ReadAllText((Join-Path $markerDir 'launch-hd.txt.pointer'))
    Remove-Item -LiteralPath $pointer -Force -ErrorAction SilentlyContinue
    [IO.File]::WriteAllText($pointer, $hdContent, (New-Object Text.UTF8Encoding($false)))   # stale, no backup
    $run = Invoke-FixtureLaunch -Root $e2e -Name 'stale-hd-pointer'
    Assert-True ($run.Code -eq 0) "expected 0, got $($run.Code)"
    Assert-True (-not (Test-Path -LiteralPath $pointer) -and -not (Test-Path -LiteralPath $backup)) 'a stale KakarotAccess pointer was preserved as if it were the user''s'
    Assert-True ((Get-Content -LiteralPath (Join-Path $e2e 'Logs\launcher.log') -Raw) -match 'removed an abandoned KakarotAccess pointer') 'log lacks the abandoned-pointer recovery'
}
Test-Case 'lease recovers an interrupted session (durable backup + abandoned pointer)' {
    Assert-True ($null -ne $script:leaseContent) 'needs the end-to-end lease content'
    [IO.File]::WriteAllText($pointer, $script:leaseContent, (New-Object Text.UTF8Encoding($false)))
    [IO.File]::WriteAllText($backup, 'ORIGINAL-AFTER-CRASH')
    $run = Invoke-FixtureLaunch -Root $e2e -Name 'recover'
    Assert-True ($run.Code -eq 0) "expected 0, got $($run.Code)"
    Assert-True ([IO.File]::ReadAllText($pointer) -ceq 'ORIGINAL-AFTER-CRASH') 'original not recovered'
    Assert-True (-not (Test-Path -LiteralPath $backup)) 'backup left behind'
}
Test-Case 'lease refuses (and changes nothing) when a backup and a foreign pointer both exist' {
    [IO.File]::WriteAllText($pointer, 'FOREIGN-POINTER')
    [IO.File]::WriteAllText($backup, 'KAKAROT-BACKUP')
    try {
        $run = Invoke-FixtureLaunch -Root $e2e -Name 'conflict'
        Assert-True ($run.Code -eq 13) "expected 13 PointerLeaseUnavailable, got $($run.Code)"
        Assert-True ([IO.File]::ReadAllText($pointer) -ceq 'FOREIGN-POINTER' -and [IO.File]::ReadAllText($backup) -ceq 'KAKAROT-BACKUP') 'files changed'
        Assert-True (-not (Test-Path -LiteralPath $run.Marker)) 'the game was started'
    } finally { Remove-Item -LiteralPath $backup -Force -ErrorAction SilentlyContinue }
}
Test-Case 'lease without an original pointer leaves none behind' {
    Remove-Item -LiteralPath $pointer -Force -ErrorAction SilentlyContinue
    $run = Invoke-FixtureLaunch -Root $e2e -Name 'nooriginal'
    Assert-True ($run.Code -eq 0) "expected 0, got $($run.Code)"
    Assert-True (-not (Test-Path -LiteralPath $pointer) -and -not (Test-Path -LiteralPath $backup)) 'pointer left behind'
}
Test-Case 'the child always receives the original game Steam ID' {
    [Environment]::SetEnvironmentVariable('SteamAppId', [string]::Empty)   # defined, empty
    try {
        Assert-True ($null -ne [Environment]::GetEnvironmentVariables()['SteamAppId']) 'could not create an empty variable'
        $run = Invoke-FixtureLaunch -Root $e2e -Name 'emptysteam'
        Assert-True ($run.Code -eq 0) "expected 0, got $($run.Code)"
        Assert-True ((Read-Marker $run.Marker).SteamAppId -ceq '851850') 'empty SteamAppId was not replaced'
    } finally { Set-ProcessVariable 'SteamAppId' $null }
    Set-ProcessVariable 'SteamGameId' '12345'
    try {
        $run = Invoke-FixtureLaunch -Root $e2e -Name 'keepsteam'
        Assert-True ($run.Code -eq 0) "expected 0, got $($run.Code)"
        Assert-True ((Read-Marker $run.Marker).SteamGameId -ceq '851850') 'an unrelated SteamGameId reached the game'
    } finally { Set-ProcessVariable 'SteamGameId' $null }
}
Test-Case 'a bootstrapper without a native ready signal fails startup' {
    [IO.File]::WriteAllText($pointer, 'ORIGINAL-NO-READY')
    Set-ProcessVariable 'KA_FIXTURE_SKIP_READY' '1'
    try {
        $run = Invoke-FixtureLaunch -Root $e2e -Name 'noready'
        Assert-True ($run.Code -eq 25) "expected NativeStartupFailed, got $($run.Code)"
        Assert-True ([IO.File]::ReadAllText($pointer) -ceq 'ORIGINAL-NO-READY') 'profile was not restored'
    } finally { Set-ProcessVariable 'KA_FIXTURE_SKIP_READY' $null }
}
Test-Case 'the generated Steam AppID is cleared and a pre-existing file is preserved' {
    $appid = Join-Path (Split-Path -Parent $fixtureHost) 'steam_appid.txt'
    Set-ProcessVariable 'KA_FIXTURE_WRITE_APPID' '1'
    try {
        $run = Invoke-FixtureLaunch -Root $e2e -Name 'created-appid'
        Assert-True ($run.Code -eq 0 -and -not (Test-Path -LiteralPath $appid)) 'generated Steam AppID was not cleared'
        [IO.File]::WriteAllText($appid, 'FIXTURE-EXISTING')
        $run = Invoke-FixtureLaunch -Root $e2e -Name 'existing-appid'
        Assert-True ($run.Code -eq 26 -and [IO.File]::ReadAllText($appid) -ceq 'FIXTURE-EXISTING') 'an existing Steam AppID was not preserved'
        Assert-True (-not (Test-Path -LiteralPath $run.Marker)) 'the fixture started despite the conflict'
    } finally {
        Set-ProcessVariable 'KA_FIXTURE_WRITE_APPID' $null
        Remove-Item -LiteralPath $appid -ErrorAction SilentlyContinue
    }
}
Test-Case 'a Steam-style relaunch outside the launcher is reported (exit 24), lease still restored' {
    [IO.File]::WriteAllText($pointer, 'ORIGINAL-RELAUNCH')
    Set-ProcessVariable 'KA_FIXTURE_RELAUNCH' '1'
    try {
        $run = Invoke-FixtureLaunch -Root $e2e -Name 'relaunch'
        Assert-True ($run.Code -eq 24) "expected 24 RelaunchedOutsideLauncher, got $($run.Code)"
        Assert-True ([IO.File]::ReadAllText($pointer) -ceq 'ORIGINAL-RELAUNCH') 'pointer not restored'
    } finally {
        Set-ProcessVariable 'KA_FIXTURE_RELAUNCH' $null
        foreach ($process in Get-FixtureHostProcesses) { Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue }
    }
}
Test-Case 'failed injection terminates the target instead of running without speech' {
    $root = Copy-LinkedPackage -Source $e2e -Destination (Join-Path $WorkRoot 'e2e-refuses')
    Set-PackageFile -Path (Join-Path $root "$($contract.package.reloadedDirectory)\Loader\X64\Bootstrapper\Reloaded.Mod.Loader.Bootstrapper.dll") `
        -FromFile (Join-Path $bin 'fake_bootstrapper_refuses.dll')
    Update-PackageManifests $root
    [IO.File]::WriteAllText($pointer, 'ORIGINAL-INJECTION')
    $run = Invoke-FixtureLaunch -Root $root -Name 'refuses'
    Assert-True ($run.Code -eq 17) "expected 17 InjectionFailed, got $($run.Code)"
    Assert-True (@(Get-FixtureHostProcesses).Count -eq 0) 'fixture process left running'
    Assert-True ([IO.File]::ReadAllText($pointer) -ceq 'ORIGINAL-INJECTION') 'pointer not restored after failure'
}

# ---- 4. optional read-only preflight of the real install -------------------------------------------------

if ($LiveGameExecutable) {
    $LiveGameExecutable = [IO.Path]::GetFullPath($LiveGameExecutable)
    Test-Case 'LIVE (read-only): release launcher preflight against the installed original executable' {
        $root = New-Variant 'live'
        $appPath = Join-Path $root "$($contract.package.reloadedDirectory)\Apps\$($contract.host.appId)\AppConfig.json"
        Set-PackageFile -Path $appPath -Text (New-AppConfigJson -Contract $contract -HostPath $LiveGameExecutable -Route original)
        $hdAppPath = Join-Path $root "$($contract.package.reloadedDirectory)\$($contract.host.hd.appsDirectory)\$($contract.host.appId)\AppConfig.json"
        $realHd = (Get-HdHostPaths -Contract $contract -OriginalHostPath $LiveGameExecutable).Executable
        Set-PackageFile -Path $hdAppPath -Text (New-AppConfigJson -Contract $contract -HostPath $realHd -Route hd)
        Update-PackageManifests $root -HostPath $LiveGameExecutable
        $code = Invoke-Launcher -Root $root -Arguments @('--verify', '--quiet')
        $log = Get-Content -LiteralPath (Join-Path $root 'Logs\launcher.log') -Raw
        Write-Host "  live preflight exit $code"
        $log -split "`r?`n" | Where-Object { $_ -match 'Host|Legacy|legacy|Steam|Preflight|Exit' } | ForEach-Object { Write-Host "  $_" }
        Assert-True ($code -in 0, 21, 22, 23) "unexpected live preflight result $code"
    }
}

# ---- summary ------------------------------------------------------------------------------------------------

foreach ($process in Get-FixtureHostProcesses) { Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue }
$failed = @($results | Where-Object Result -eq 'FAIL')
Write-Host ''
Write-Host ("{0} tests, {1} passed, {2} failed" -f $results.Count, ($results.Count - $failed.Count), $failed.Count)
if (-not $Keep -and $failed.Count -eq 0) { Remove-Item -LiteralPath $WorkRoot -Recurse -Force -ErrorAction SilentlyContinue }
else { Write-Host "Artifacts kept at $WorkRoot" }
if ($failed.Count -gt 0) { exit 1 }
