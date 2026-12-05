#Requires -Version 7
<#
.SYNOPSIS
  Builds the two release assets: KakarotAccess.zip and KakarotAccessInstaller.exe.
.DESCRIPTION
  KakarotAccess.zip holds the package under a top-level KakarotAccess\ folder, so the installer
  extracts it straight into the game folder (<game>\KakarotAccess\). The package is bound to the
  game folder of the machine that builds it; the installer rebinds it with
  `KakarotAccess-Launcher.exe --bind <game folder>`, and a Steam launch rebinds by itself.
  The installer is the kakarot build of the mod-installer tool (MOD_CONFIG=kakarot).
  This publishes nothing: it prints the gh command to run when the release is wanted.
.EXAMPLE
  pwsh -File tools\release\New-KakarotRelease.ps1 -Version 0.2.0 -PrismDllPath <prism.dll> `
       -GameExecutable "<steam>\steamapps\common\DRAGON BALL Z KAKAROT\AT\Binaries\Win64\AT-Win64-Shipping.exe"
#>
param(
    [Parameter(Mandatory = $true)] [ValidatePattern('^\d+(\.\d+)+$')] [string] $Version,
    [Parameter(Mandatory = $true)] [string] $GameExecutable,
    [Parameter(Mandatory = $true)] [string] $PrismDllPath,
    [string] $NativeDllPath,
    [string] $InstallerPath = 'D:\code\tools\mod-installer\target\release\installer.exe',
    [string] $OutDir
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $NativeDllPath) { $NativeDllPath = Join-Path $repo 'dist\reloaded-build\Release\KakarotAccess.Native.dll' }
if (-not $OutDir) { $OutDir = Join-Path $repo "dist\release-$Version" }
if (Test-Path -LiteralPath $OutDir) { throw "Output folder already exists: $OutDir" }
if (-not (Test-Path -LiteralPath $InstallerPath)) { throw "Installer not built: $InstallerPath (cargo build --release in the mod-installer repo)" }
# The development host (KAKAROT_HOT_RELOAD) needs a separate core DLL and serves a debug pipe: never ship it.
$dllText = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($NativeDllPath))
if ($dllText.Contains('KakarotAccess.Core.dll')) {
    throw "$NativeDllPath is the development host build; release from dist\reloaded-build (KAKAROT_HOT_RELOAD off)."
}

$package = Join-Path $OutDir 'KakarotAccess'
& (Join-Path $repo 'package.ps1') -OutputPath $package -Version $Version -NativeDllPath $NativeDllPath `
    -GameExecutable $GameExecutable -PrismDllPath $PrismDllPath | Out-Null
$zip = Join-Path $OutDir 'KakarotAccess.zip'
# The packager's functions load in a child scope: its typed parameters would clash with ours.
# Pass the paths in: the dot-sourced script declares $Zip (a switch), and PowerShell names are
# case-insensitive, so it would shadow $zip.
& {
    param($Script, $From, $To)
    . $Script -LoadFunctionsOnly
    New-DeterministicZip -Root $From -Destination $To -Prefix 'KakarotAccess/'
} (Join-Path $repo 'package.ps1') $package $zip
Copy-Item -LiteralPath $InstallerPath -Destination (Join-Path $OutDir 'KakarotAccessInstaller.exe')
Get-ChildItem -LiteralPath $OutDir -File | ForEach-Object {
    '{0}  {1:N1} MB  {2}' -f $_.Name, ($_.Length / 1MB), (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash
}
"Publish with:"
"  gh release create v$Version `"$zip`" `"$(Join-Path $OutDir 'KakarotAccessInstaller.exe')`" --repo Ali-Bueno/dbz-kakarot-access --title `"KakarotAccess v$Version`" --notes-file <notes.md>"
