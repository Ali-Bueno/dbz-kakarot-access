#Requires -Version 7
<#
.SYNOPSIS
  Builds and verifies the portable KakarotAccess Reloaded II package (x64, Steam original + HD builds).

.DESCRIPTION
  Package layout (all paths relative to the package root):

    KakarotAccess-Launcher.exe            native launcher (src\reloaded_launcher)
    payload.sha256                        what the launcher verifies before every start
    package-manifest.json                 full inventory (length + SHA-256 of every file)
    README-RELOADED.txt, LICENSES\        player notes, GPL/MIT notices
    Reloaded-II\Loader\X64\...            official Reloaded 1.30.3 loader + bootstrapper (pinned)
    Reloaded-II\Apps\at-win64-shipping.exe\AppConfig.json     profile of the ORIGINAL executable
    Reloaded-II\Apps-HD\at-win64-shipping.exe\AppConfig.json  profile of the HD (dlc\Remaster) one;
                                          the launcher leases exactly one of the two directories
    Reloaded-II\Mods\KakarotAccess\ModConfig.json           official NATIVE mod config
    Reloaded-II\Mods\KakarotAccess\KakarotAccess.Native.dll exports void ReloadedStart()
    Reloaded-II\Mods\KakarotAccess\Resources\...            language files, cues, and PRISM
    Runtime\dotnet\x64\...                private .NET 9.0.8 core + Windows Desktop runtime

  The contract pins Reloaded, the private .NET archives, and third-party notices. Use
  -AllowDownload to fetch missing pinned dependencies. Provide a compatible Windows x64
  PRISM runtime with -PrismDllPath. The verifier checks the native exports and package hashes.

  -GameExecutable supplies the full path to the original executable in the selected Steam
  library. The launcher derives the HD paths from that installation.

.EXAMPLE
  pwsh -File package.ps1 -OutputPath dist\KakarotAccess-Reloaded -Version 0.2.0-reloaded.1 `
       -NativeDllPath <...>\KakarotAccess.Native.dll -GameExecutable <original exe> -PrismDllPath <prism.dll> -Zip
  pwsh -File package.ps1 -VerifyPath dist\KakarotAccess-Reloaded
  . .\package.ps1 -LoadFunctionsOnly      # tests: import the functions only
#>
[CmdletBinding(DefaultParameterSetName = 'Build')]
param(
    [Parameter(ParameterSetName = 'Build', Mandatory = $true)] [string] $OutputPath,
    [Parameter(ParameterSetName = 'Build', Mandatory = $true)] [string] $Version,
    [Parameter(ParameterSetName = 'Build', Mandatory = $true)] [string] $NativeDllPath,
    [Parameter(ParameterSetName = 'Build')] [string] $ResourcesPath,
    [Parameter(ParameterSetName = 'Build')] [string] $PrismDllPath,
    [Parameter(ParameterSetName = 'Build')] [string] $LauncherPath,
    [Parameter(ParameterSetName = 'Build', Mandatory = $true)] [string] $GameExecutable,
    [Parameter(ParameterSetName = 'Build')] [string] $DependencyCachePath,
    [Parameter(ParameterSetName = 'Build')] [switch] $AllowDownload,
    [Parameter(ParameterSetName = 'Build')] [switch] $Zip,
    [Parameter(ParameterSetName = 'Verify', Mandatory = $true)] [string] $VerifyPath,
    [Parameter(ParameterSetName = 'Verify')] [string] $ExpectedGameExecutable,
    [Parameter(ParameterSetName = 'Library', Mandatory = $true)] [switch] $LoadFunctionsOnly
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$script:RepoRoot = $PSScriptRoot
$script:ContractPath = Join-Path $script:RepoRoot 'src\reloaded_launcher\contract.json'
$script:Utf8NoBom = New-Object Text.UTF8Encoding($false)

# ---- small helpers ----------------------------------------------------------------------------------

function Get-KakarotContract {
    $contract = [IO.File]::ReadAllText($script:ContractPath) | ConvertFrom-Json
    if ([int]$contract.schemaVersion -ne 1) { throw 'contract.json schemaVersion must be 1.' }
    return $contract
}

function Assert-OrdinaryTree {
    param([string] $Root, [string] $Label)
    if (-not (Test-Path -LiteralPath $Root -PathType Container)) { throw "$Label is missing: $Root" }
    foreach ($item in @((Get-Item -LiteralPath $Root -Force)) + @(Get-ChildItem -LiteralPath $Root -Force -Recurse)) {
        if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
            throw "$Label contains a reparse point: $($item.FullName)"
        }
    }
}

function Assert-OrdinaryFile {
    param([string] $Path, [string] $Label)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { throw "$Label is missing: $Path" }
    $item = Get-Item -LiteralPath $Path -Force
    if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) { throw "$Label is a reparse point: $Path" }
    return $item
}

function Get-Sha256 { param([string] $Path) (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToUpperInvariant() }

function Get-RelativePackagePath {
    param([string] $Root, [string] $Path)
    $prefix = [IO.Path]::GetFullPath($Root).TrimEnd('\') + '\'
    $full = [IO.Path]::GetFullPath($Path)
    if (-not $full.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) { throw "Path escaped the package root: $full" }
    return $full.Substring($prefix.Length)
}

function Write-TextFile {
    param([string] $Path, [string] $Text)
    New-Item -ItemType Directory -Path (Split-Path -Parent $Path) -Force | Out-Null
    [IO.File]::WriteAllText($Path, $Text, $script:Utf8NoBom)
}

# Minimal PE reader: machine, PE32+, DLL flag, CLR header and exported names.
function Get-PeInfo {
    param([string] $Path)
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 0x40 -or $bytes[0] -ne 0x4D -or $bytes[1] -ne 0x5A) { throw "Not a PE image: $Path" }
    $pe = [BitConverter]::ToInt32($bytes, 0x3C)
    if ($pe -lt 0x40 -or $pe + 24 -gt $bytes.Length -or [BitConverter]::ToUInt32($bytes, $pe) -ne 0x00004550) {
        throw "Invalid PE header: $Path"
    }
    $machine = [BitConverter]::ToUInt16($bytes, $pe + 4)
    $sectionCount = [BitConverter]::ToUInt16($bytes, $pe + 6)
    $optionalSize = [BitConverter]::ToUInt16($bytes, $pe + 20)
    $characteristics = [BitConverter]::ToUInt16($bytes, $pe + 22)
    $optional = $pe + 24
    $magic = [BitConverter]::ToUInt16($bytes, $optional)
    $directories = switch ($magic) { 0x20B { $optional + 112 } 0x10B { $optional + 96 } default { throw "Unknown optional header in $Path" } }
    $directoryCount = [BitConverter]::ToUInt32($bytes, $directories - 4)
    $sections = @()
    $sectionTable = $optional + $optionalSize
    for ($i = 0; $i -lt $sectionCount; $i++) {
        $o = $sectionTable + 40 * $i
        $sections += [pscustomobject]@{
            VirtualSize = [BitConverter]::ToUInt32($bytes, $o + 8); VirtualAddress = [BitConverter]::ToUInt32($bytes, $o + 12)
            RawSize = [BitConverter]::ToUInt32($bytes, $o + 16); RawPointer = [BitConverter]::ToUInt32($bytes, $o + 20)
        }
    }
    $toOffset = {
        param([uint32] $Rva)
        foreach ($s in $sections) {
            $span = [Math]::Max($s.VirtualSize, $s.RawSize)
            if ($Rva -ge $s.VirtualAddress -and $Rva -lt $s.VirtualAddress + $span) { return [int64]($Rva - $s.VirtualAddress + $s.RawPointer) }
        }
        return [int64]-1
    }
    $exports = New-Object System.Collections.Generic.List[string]
    if ($directoryCount -gt 0) {
        $exportRva = [BitConverter]::ToUInt32($bytes, $directories)
        $exportSize = [BitConverter]::ToUInt32($bytes, $directories + 4)
        if ($exportRva -ne 0 -and $exportSize -ne 0) {
            $exportOffset = & $toOffset $exportRva
            if ($exportOffset -lt 0) { throw "Export directory is not file-backed: $Path" }
            $nameCount = [BitConverter]::ToUInt32($bytes, $exportOffset + 24)
            $namesOffset = & $toOffset ([BitConverter]::ToUInt32($bytes, $exportOffset + 32))
            for ($i = 0; $i -lt $nameCount; $i++) {
                $nameOffset = & $toOffset ([BitConverter]::ToUInt32($bytes, $namesOffset + 4 * $i))
                $end = $nameOffset
                while ($end -lt $bytes.Length -and $bytes[$end] -ne 0) { $end++ }
                $exports.Add([Text.Encoding]::ASCII.GetString($bytes, $nameOffset, $end - $nameOffset))
            }
        }
    }
    $managed = $false
    if ($directoryCount -gt 14) { $managed = [BitConverter]::ToUInt32($bytes, $directories + 8 * 14 + 4) -ne 0 }
    return [pscustomobject]@{
        Machine = $machine; IsPe32Plus = $magic -eq 0x20B; IsDll = ($characteristics -band 0x2000) -ne 0
        IsManaged = $managed; Exports = [string[]]$exports.ToArray()
    }
}

function Assert-NativeX64Dll {
    param([string] $Path, [string] $Label, [string[]] $RequiredExports = @())
    [void](Assert-OrdinaryFile -Path $Path -Label $Label)
    $pe = Get-PeInfo -Path $Path
    if ($pe.Machine -ne 0x8664 -or -not $pe.IsPe32Plus) { throw ("{0} is not an x64 PE32+ image (machine 0x{1:X4})." -f $Label, $pe.Machine) }
    if (-not $pe.IsDll) { throw "$Label is not a DLL." }
    if ($pe.IsManaged) { throw "$Label is a .NET assembly, not a native DLL." }
    foreach ($export in $RequiredExports) {
        if ($pe.Exports -cnotcontains $export) { throw "$Label does not export $export." }
    }
    return $pe
}

# ---- deterministic config files ------------------------------------------------------------------

function Get-GameRootFromExecutable {
    param([string] $Executable, $Contract)
    return [IO.Path]::GetFullPath((Join-Path (Split-Path -Parent $Executable) $Contract.host.gameRootRelativeToExecutableDirectory))
}

# The HD build sits inside the same Steam install at a fixed relative location; derive its paths from
# the bound original executable exactly as the launcher does (ResolveHostProfile).
function Get-HdHostPaths {
    param($Contract, [string] $OriginalHostPath)
    $root = Get-GameRootFromExecutable -Executable $OriginalHostPath -Contract $Contract
    return [pscustomobject]@{
        GameRoot = [IO.Path]::GetFullPath((Join-Path $root $Contract.host.hd.rootRelativeToGameRoot))
        Wrapper = [IO.Path]::GetFullPath((Join-Path $root $Contract.host.hd.bootstrapLauncher))
        Executable = [IO.Path]::GetFullPath((Join-Path $root $Contract.host.hd.executable))
    }
}

function New-ModConfigJson {
    param($Contract, [string] $Version)
    $config = [ordered]@{
        ModId = $Contract.mod.id
        ModName = $Contract.mod.name
        ModAuthor = $Contract.mod.author
        ModVersion = $Version
        ModDescription = $Contract.mod.description
        ModDll = ''
        ModIcon = ''
        ModR2RManagedDll32 = ''
        ModR2RManagedDll64 = ''
        ModNativeDll32 = ''
        ModNativeDll64 = $Contract.mod.nativeDll64
        Tags = @()
        CanUnload = $false
        HasExports = $false
        IsLibrary = $false
        ReleaseMetadataFileName = ''
        PluginData = [ordered]@{}
        IsUniversalMod = $false
        ModDependencies = @()
        OptionalDependencies = @()
        SupportedAppId = @($Contract.host.appId)
        ProjectUrl = ''
    }
    return ($config | ConvertTo-Json -Depth 5) + "`n"
}

function New-AppConfigJson {
    param($Contract, [string] $HostPath, [ValidateSet('original', 'hd')] [string] $Route = 'original')
    $hd = $Route -ceq 'hd'
    # Both profiles carry the shared AppId (the mod's SupportedAppId and the loader's AppId fallback
    # both use the executable name). WorkingDirectory follows the same rule for either route: the
    # folder that holds that route's AT.exe wrapper.
    $config = [ordered]@{
        AppId = $Contract.host.appId
        AppName = $(if ($hd) { $Contract.host.hd.appName } else { $Contract.host.appName })
        AppLocation = $HostPath
        AppArguments = $(if ($hd) { $Contract.host.hd.launchArguments } else { $Contract.host.launchArguments })
        AppIcon = ''
        AutoInject = $false
        EnabledMods = @($Contract.mod.id)
        WorkingDirectory = (Get-GameRootFromExecutable -Executable $HostPath -Contract $Contract)
        PluginData = [ordered]@{}
        SortedMods = @($Contract.mod.id)
        PreserveDisabledModOrder = $true
        DontInject = $false
        IsMsStore = $false
    }
    return ($config | ConvertTo-Json -Depth 5) + "`n"
}

# ---- manifests ---------------------------------------------------------------------------------------

function Get-PackageFiles {
    param([string] $Root, [string[]] $Exclude = @())
    $result = New-Object 'System.Collections.Generic.SortedDictionary[string,string]' ([StringComparer]::Ordinal)
    $contract = Get-KakarotContract
    $mutablePrefixes = @($contract.package.logsDirectory, $contract.package.userDataDirectory) | ForEach-Object {
        [IO.Path]::GetFullPath($Root).TrimEnd('\') + '\' + $_ + '\'
    }
    foreach ($file in @(Get-ChildItem -LiteralPath $Root -File -Recurse -Force)) {
        if ($file.FullName.StartsWith($mutablePrefixes[0], [StringComparison]::OrdinalIgnoreCase) -or
            $file.FullName.StartsWith($mutablePrefixes[1], [StringComparison]::OrdinalIgnoreCase)) { continue }
        $relative = Get-RelativePackagePath -Root $Root -Path $file.FullName
        if ($Exclude -contains $relative) { continue }
        $result.Add($relative, $file.FullName)
    }
    return $result
}

function Test-CriticalPayloadFile {
    param([string] $Relative, $Contract)
    $runtime = $Contract.package.runtimeDirectory + '\'
    if (-not $Relative.StartsWith($runtime, [StringComparison]::OrdinalIgnoreCase)) { return $true }
    $inner = $Relative.Substring($runtime.Length).Replace('\', '/')
    $hot = @('dotnet.exe', $Contract.dotnet.hostfxr) + @($Contract.dotnet.requiredFiles)
    if ($hot -contains $inner) { return $true }
    return $inner -match '/(hostpolicy|coreclr|clrjit|System\.Private\.CoreLib)\.dll$'
}

function Write-KakarotPayloadManifest {
    param([string] $Root, [string] $HostPath, [string] $Version)
    $contract = Get-KakarotContract
    $exclude = @($contract.package.launcherName, $contract.package.payloadManifest, $contract.package.packageManifest)
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add("kakarotaccess-payload`t1")
    $lines.Add("version`t$Version")
    $lines.Add("host`t$HostPath")
    $lines.Add("host-hd`t$((Get-HdHostPaths -Contract $contract -OriginalHostPath $HostPath).Executable)")
    $files = Get-PackageFiles -Root $Root -Exclude $exclude
    foreach ($relative in $files.Keys) {
        $class = if (Test-CriticalPayloadFile -Relative $relative -Contract $contract) { 'critical' } else { 'normal' }
        $item = Get-Item -LiteralPath $files[$relative]
        $lines.Add("file`t$(Get-Sha256 $item.FullName)`t$($item.Length)`t$class`t$relative")
    }
    Write-TextFile -Path (Join-Path $Root $contract.package.payloadManifest) -Text (($lines -join "`n") + "`n")
}

function Write-KakarotPackageManifest {
    param([string] $Root, [string] $HostPath, [string] $Version, [System.Collections.IDictionary] $Provenance)
    $contract = Get-KakarotContract
    $files = Get-PackageFiles -Root $Root -Exclude @($contract.package.packageManifest)
    $records = @(foreach ($relative in $files.Keys) {
        $item = Get-Item -LiteralPath $files[$relative]
        [ordered]@{ path = $relative.Replace('\', '/'); length = [int64]$item.Length; sha256 = (Get-Sha256 $item.FullName) }
    })
    $hdPaths = Get-HdHostPaths -Contract $contract -OriginalHostPath $HostPath
    $manifest = [ordered]@{
        schemaVersion = 1
        package = $contract.package.name
        version = $Version
        modId = $contract.mod.id
        host = [ordered]@{
            path = $HostPath; sha256 = $contract.host.sha256; size = $contract.host.size; machine = $contract.host.machine
            engine = $contract.host.engine; steamAppId = $contract.host.steamAppId
            wrapper = (Join-Path (Get-GameRootFromExecutable -Executable $HostPath -Contract $contract) $contract.host.bootstrapLauncher)
            wrapperSha256 = $contract.host.bootstrapLauncherSha256
            hd = [ordered]@{
                path = $hdPaths.Executable; sha256 = $contract.host.hd.sha256; size = $contract.host.hd.size; engine = $contract.host.hd.engine
                wrapper = $hdPaths.Wrapper; wrapperSha256 = $contract.host.hd.bootstrapLauncherSha256
                appsDirectory = $contract.host.hd.appsDirectory
            }
        }
        reloadedVersion = $contract.reloaded.version
        dotnetVersion = $contract.dotnet.version
        provenance = $Provenance
        files = $records
    }
    Write-TextFile -Path (Join-Path $Root $contract.package.packageManifest) -Text (($manifest | ConvertTo-Json -Depth 8) + "`n")
}

# ---- external inputs (pinned) ----------------------------------------------------------------------

function Find-CachedFile {
    param([string[]] $Directories, [string] $Name, [string] $Prefix)
    foreach ($directory in $Directories) {
        if ([string]::IsNullOrWhiteSpace($directory) -or -not (Test-Path -LiteralPath $directory -PathType Container)) { continue }
        foreach ($candidate in @("$Prefix-$Name", $Name)) {
            if ([string]::IsNullOrEmpty($candidate)) { continue }
            $path = Join-Path $directory $candidate
            if (Test-Path -LiteralPath $path -PathType Leaf) { return $path }
        }
        # Shared caches can name a pinned input by SHA-256. The caller checks the full hash.
        if (-not [string]::IsNullOrEmpty($Prefix)) {
            $byHash = @(Get-ChildItem -LiteralPath $directory -File -Filter "$Prefix-*" | Select-Object -First 1)
            if ($byHash.Count -eq 1) { return $byHash[0].FullName }
        }
    }
    return $null
}

function Get-PinnedInput {
    param([string[]] $Directories, [string] $Name, [string] $Url, [string] $Algorithm, [string] $Expected,
          [int64] $Size = -1, [string] $DownloadDirectory, [switch] $AllowDownload)
    $path = Find-CachedFile -Directories $Directories -Name $Name -Prefix $(if ($Algorithm -eq 'SHA256') { $Expected } else { '' })
    if (-not $path) {
        if (-not $AllowDownload) {
            throw "Pinned input $Name is not in the dependency cache ($($Directories -join '; ')). Re-run with -AllowDownload to fetch $Url."
        }
        New-Item -ItemType Directory -Path $DownloadDirectory -Force | Out-Null
        $path = Join-Path $DownloadDirectory $Name
        $partial = "$path.download-" + [Guid]::NewGuid().ToString('N')
        try {
            Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $partial
            Move-Item -LiteralPath $partial -Destination $path -Force
        } finally {
            if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }
        }
    }
    [void](Assert-OrdinaryFile -Path $path -Label "Pinned input $Name")
    $actual = (Get-FileHash -LiteralPath $path -Algorithm $Algorithm).Hash.ToUpperInvariant()
    if ($actual -cne $Expected.ToUpperInvariant() -or ($Size -ge 0 -and (Get-Item -LiteralPath $path).Length -ne $Size)) {
        throw "Pinned input failed its $Algorithm check: $path"
    }
    return $path
}

function Assert-SafeArchiveMember {
    param([string] $Name)
    $normalized = $Name.Replace('\', '/').TrimEnd('/')
    if ([string]::IsNullOrWhiteSpace($normalized) -or $normalized.StartsWith('/') -or $normalized.Contains(':') -or $normalized.Contains([char]0)) {
        throw "Unsafe archive member: $Name"
    }
    foreach ($part in $normalized.Split('/')) {
        if ([string]::IsNullOrWhiteSpace($part) -or $part -ceq '.' -or $part -ceq '..') { throw "Unsafe archive member: $Name" }
    }
    return $normalized
}

function Expand-ReloadedLoader {
    param([string] $ReleaseZip, [string] $ReloadedRoot, [string] $LicenseTarget, $Contract)
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead($ReleaseZip)
    try {
        foreach ($pinned in @($Contract.reloaded.loaderFiles)) {
            $entry = $archive.GetEntry($pinned.path)
            if (-not $entry) { throw "Reloaded release lacks $($pinned.path)." }
            $target = Join-Path $ReloadedRoot ($pinned.path.Replace('/', '\'))
            New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $target, $false)
            if ((Get-Item -LiteralPath $target).Length -ne [int64]$pinned.size -or (Get-Sha256 $target) -cne $pinned.sha256) {
                throw "Reloaded loader file does not match its pin: $($pinned.path)"
            }
        }
        $license = $archive.GetEntry($Contract.reloaded.license.member)
        if (-not $license) { throw 'Reloaded release lacks its licence.' }
        [IO.Compression.ZipFileExtensions]::ExtractToFile($license, $LicenseTarget, $false)
        if ((Get-Item -LiteralPath $LicenseTarget).Length -ne [int64]$Contract.reloaded.license.size -or
            (Get-Sha256 $LicenseTarget) -cne $Contract.reloaded.license.sha256) {
            throw 'Reloaded licence does not match its pin.'
        }
    } finally { $archive.Dispose() }
}

function Expand-SharedHooks {
    param([string] $Archive, [string] $ReloadedRoot, $Contract)
    $hooks = $Contract.reloaded.sharedHooks
    $destination = Join-Path $ReloadedRoot "Mods\$($hooks.id)"
    $command = Get-Command 7z.exe -ErrorAction SilentlyContinue | Select-Object -First 1
    $sevenZip = if ($command) { $command.Source } else { Join-Path $env:ProgramFiles '7-Zip\7z.exe' }
    if (-not (Test-Path -LiteralPath $sevenZip -PathType Leaf)) { throw '7-Zip is required to extract the official Shared Hooks archive.' }
    $members = @($hooks.files | ForEach-Object { $_.path.Replace('/', '\') })
    & $sevenZip x $Archive "-o$destination" @members -y -bso0 -bsp0
    if ($LASTEXITCODE -ne 0) { throw 'Could not extract the pinned Shared Hooks archive.' }

    # Reloaded writes these schema defaults back when it first reads the 1.16.3 profile.
    # Materialize the same bytes before hashing so the profile remains valid after startup.
    $path = Join-Path $destination 'ModConfig.json'
    $source = [IO.File]::ReadAllText($path) | ConvertFrom-Json -AsHashtable
    $defaults = @{
        Tags = @(); CanUnload = $false; HasExports = $true; ProjectUrl = ''
        IgnoreRegexes = @('.*\.json')
        IncludeRegexes = @('\.deps\.json', '\.runtimeconfig\.json', 'ModConfig\.json')
    }
    $config = [ordered]@{}
    foreach ($key in $Contract.reloaded.modConfigProperties) {
        if ($source.Contains($key)) { $config[$key] = $source[$key] }
        elseif ($defaults.ContainsKey($key)) { $config[$key] = $defaults[$key] }
        else { throw "Shared Hooks profile omits the expected $key field." }
    }
    $json = ($config | ConvertTo-Json -Depth 12) -replace "`r?`n", "`r`n"
    Write-TextFile -Path $path -Text ($json + "`r`n")
}

function Expand-PrivateRuntime {
    param([string[]] $Archives, [string] $Destination, $Contract)
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    if (Test-Path -LiteralPath $Destination) { throw "Runtime destination already exists: $Destination" }
    New-Item -ItemType Directory -Path $Destination -Force | Out-Null
    $prefix = [IO.Path]::GetFullPath($Destination).TrimEnd('\') + '\'
    $members = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    foreach ($archivePath in $Archives) {
        $archive = [IO.Compression.ZipFile]::OpenRead($archivePath)
        try {
            foreach ($entry in $archive.Entries) {
                $normalized = Assert-SafeArchiveMember -Name $entry.FullName
                if ([string]::IsNullOrEmpty($entry.Name)) { continue }
                if (-not $members.Add($normalized)) { throw "Runtime archives overlap on $normalized" }
                $target = [IO.Path]::GetFullPath((Join-Path $Destination $normalized.Replace('/', '\')))
                if (-not $target.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) { throw "Runtime member escaped: $normalized" }
                New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
                [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $target, $false)
            }
        } finally { $archive.Dispose() }
    }
    foreach ($required in @($Contract.dotnet.requiredFiles)) {
        if (-not $members.Contains($required)) { throw "Private runtime omits $required" }
    }
}

# ---- package verifier --------------------------------------------------------------------------------

function Test-KakarotReloadedPackage {
    [CmdletBinding()]
    param([Parameter(Mandatory = $true)] [string] $Path, [string] $ExpectedGameExecutable)
    $contract = Get-KakarotContract
    $root = [IO.Path]::GetFullPath($Path)
    Assert-OrdinaryTree -Root $root -Label 'Package'

    # 1. Inventory: package-manifest.json lists exactly the files on disk, byte for byte.
    $manifestPath = Join-Path $root $contract.package.packageManifest
    [void](Assert-OrdinaryFile -Path $manifestPath -Label 'package-manifest.json')
    $manifest = [IO.File]::ReadAllText($manifestPath) | ConvertFrom-Json
    if ([int]$manifest.schemaVersion -ne 1 -or $manifest.package -cne $contract.package.name -or $manifest.modId -cne $contract.mod.id) {
        throw 'package-manifest.json identity is invalid.'
    }
    $version = [string]$manifest.version
    $onDisk = Get-PackageFiles -Root $root -Exclude @($contract.package.packageManifest)
    $listed = @{}
    foreach ($record in @($manifest.files)) {
        $relative = ([string]$record.path).Replace('/', '\')
        if ($listed.ContainsKey($relative)) { throw "Duplicate manifest entry: $relative" }
        $listed[$relative] = $record
        if (-not $onDisk.ContainsKey($relative)) { throw "Missing file: $relative" }
        $item = Get-Item -LiteralPath $onDisk[$relative]
        if ($item.Length -ne [int64]$record.length -or (Get-Sha256 $item.FullName) -cne [string]$record.sha256) {
            throw "File differs from the manifest: $relative"
        }
    }
    foreach ($relative in $onDisk.Keys) {
        if (-not $listed.ContainsKey($relative)) { throw "Unexpected file: $relative" }
    }

    # 2. Top level.
    $allowedTop = @($contract.package.launcherName, $contract.package.payloadManifest, $contract.package.packageManifest,
        'README-RELOADED.txt', $contract.package.licensesDirectory, $contract.package.reloadedDirectory,
        ($contract.package.runtimeDirectory.Split('\')[0]), $contract.package.logsDirectory, $contract.package.userDataDirectory)
    foreach ($item in @(Get-ChildItem -LiteralPath $root -Force)) {
        if ($allowedTop -notcontains $item.Name) { throw "Unexpected top-level entry: $($item.Name)" }
    }

    # 3. payload.sha256 agrees with the inventory and binds the expected hosts (original + derived HD).
    $payloadPath = Join-Path $root $contract.package.payloadManifest
    $payloadLines = @([IO.File]::ReadAllText($payloadPath, $script:Utf8NoBom).Split("`n") | Where-Object { $_ -ne '' })
    if ($payloadLines.Count -lt 5 -or $payloadLines[0] -cne "kakarotaccess-payload`t1" -or
        $payloadLines[1] -cne "version`t$version" -or -not $payloadLines[2].StartsWith("host`t") -or
        -not $payloadLines[3].StartsWith("host-hd`t")) {
        throw 'payload.sha256 header is invalid.'
    }
    $hostPath = $payloadLines[2].Substring(5)
    if (-not [IO.Path]::IsPathFullyQualified($hostPath) -or
        [IO.Path]::GetFileName($hostPath) -cne $contract.host.executableName) {
        throw "payload.sha256 binds an invalid host: $hostPath"
    }
    if ($ExpectedGameExecutable -and $hostPath -ine [IO.Path]::GetFullPath($ExpectedGameExecutable)) {
        throw 'The package is bound to a different game executable.'
    }
    $hdPaths = Get-HdHostPaths -Contract $contract -OriginalHostPath $hostPath
    $hdHostPath = $payloadLines[3].Substring(8)
    if ($hdHostPath -cne $hdPaths.Executable) {
        throw "payload.sha256 binds the HD build to $hdHostPath instead of the derived $($hdPaths.Executable)."
    }
    if ([string]$manifest.host.path -cne $hostPath -or [string]$manifest.host.sha256 -cne $contract.host.sha256 -or
        [string]$manifest.host.hd.path -cne $hdHostPath -or [string]$manifest.host.hd.sha256 -cne $contract.host.hd.sha256) {
        throw 'package-manifest.json host binding disagrees with payload.sha256.'
    }
    $payloadSet = @{}
    foreach ($line in $payloadLines[4..($payloadLines.Count - 1)]) {
        $fields = $line.Split("`t")
        if ($fields.Count -ne 5 -or $fields[0] -cne 'file' -or $fields[3] -notin @('critical', 'normal')) { throw "Invalid payload line: $line" }
        $relative = $fields[4]
        if (-not $listed.ContainsKey($relative)) { throw "payload.sha256 lists a file outside the package: $relative" }
        if ($fields[1] -cne [string]$listed[$relative].sha256 -or [int64]$fields[2] -ne [int64]$listed[$relative].length) {
            throw "payload.sha256 disagrees with the inventory: $relative"
        }
        $expectedClass = if (Test-CriticalPayloadFile -Relative $relative -Contract $contract) { 'critical' } else { 'normal' }
        if ($fields[3] -cne $expectedClass) { throw "payload.sha256 verification class is wrong for $relative" }
        $payloadSet[$relative] = $true
    }
    foreach ($relative in $listed.Keys) {
        $exempt = @($contract.package.launcherName, $contract.package.payloadManifest)
        if ($exempt -notcontains $relative -and -not $payloadSet.ContainsKey($relative)) {
            throw "payload.sha256 omits $relative"
        }
    }

    # 4. Official Reloaded 1.30.3 loader, unchanged and complete.
    $reloaded = Join-Path $root $contract.package.reloadedDirectory
    $pinnedPaths = @{}
    foreach ($pinned in @($contract.reloaded.loaderFiles)) {
        $relative = $contract.package.reloadedDirectory + '\' + $pinned.path.Replace('/', '\')
        $pinnedPaths[$relative] = $true
        if (-not $listed.ContainsKey($relative) -or [string]$listed[$relative].sha256 -cne $pinned.sha256 -or
            [int64]$listed[$relative].length -ne [int64]$pinned.size) {
            throw "Reloaded loader file is missing or not the pinned $($contract.reloaded.version) file: $relative"
        }
        if ($pinned.PSObject.Properties.Name -contains 'machine') {
            $pe = Get-PeInfo -Path (Join-Path $root $relative)
            if ($pe.Machine -ne 0x8664) { throw "Reloaded loader binary is not x64: $relative" }
        }
    }
    foreach ($relative in $listed.Keys) {
        if ($relative.StartsWith($contract.package.reloadedDirectory + '\Loader\', [StringComparison]::OrdinalIgnoreCase) -and
            -not $pinnedPaths.ContainsKey($relative)) {
            throw "Unexpected file in the Reloaded loader: $relative"
        }
    }
    $marker = Join-Path $reloaded $contract.reloaded.portableMarker
    if ((Assert-OrdinaryFile -Path $marker -Label 'Reloaded portable marker').Length -ne 0) { throw 'portable.txt must be empty.' }
    foreach ($keep in @('User\Mods\.keep', 'User\Misc\.keep', 'Plugins\.keep')) {
        [void](Assert-OrdinaryFile -Path (Join-Path $reloaded $keep) -Label "Reloaded directory marker $keep")
    }
    $hdApps = $contract.host.hd.appsDirectory
    $topReloaded = (@(Get-ChildItem -LiteralPath $reloaded -Force | ForEach-Object Name | Sort-Object) -join '|')
    $expectedTop = (@('Apps', $hdApps, 'Loader', 'Mods', 'Plugins', 'User', $contract.reloaded.portableMarker) | Sort-Object) -join '|'
    if ($topReloaded -cne $expectedTop) { throw "Unexpected Reloaded-II layout: $topReloaded" }

    # 5. One application profile per route, each in its own directory (the launcher leases one).
    foreach ($profile in @(
        [pscustomobject]@{ Directory = 'Apps'; Route = 'original'; HostPath = $hostPath },
        [pscustomobject]@{ Directory = $hdApps; Route = 'hd'; HostPath = $hdHostPath })) {
        $apps = @(Get-ChildItem -LiteralPath (Join-Path $reloaded $profile.Directory) -Force)
        if ($apps.Count -ne 1 -or $apps[0].Name -cne $contract.host.appId) { throw "Reloaded $($profile.Directory) must contain exactly the $($profile.Route) executable profile." }
        $appFiles = @(Get-ChildItem -LiteralPath $apps[0].FullName -Force -Recurse)
        if ($appFiles.Count -ne 1 -or $appFiles[0].Name -cne 'AppConfig.json') { throw "The $($profile.Route) application profile must contain only AppConfig.json." }
        $appText = [IO.File]::ReadAllText($appFiles[0].FullName)
        $app = $appText | ConvertFrom-Json
        foreach ($name in @($app.PSObject.Properties.Name)) {
            if (@($contract.reloaded.appConfigProperties) -cnotcontains $name) { throw "AppConfig.json has a non-Reloaded property: $name" }
        }
        if ($appText -cne (New-AppConfigJson -Contract $contract -HostPath $profile.HostPath -Route $profile.Route)) {
            throw "AppConfig.json in $($profile.Directory) is not the expected profile for the bound $($profile.Route) executable."
        }
    }

    # 6. The genuine native mod and the loader's mandatory Shared Hooks library.
    $hooks = $contract.reloaded.sharedHooks
    $mods = @(Get-ChildItem -LiteralPath (Join-Path $reloaded 'Mods') -Force)
    if ($mods.Count -ne 2 -or @($mods | Where-Object { -not $_.PSIsContainer -or $_.Name -cnotin @($contract.mod.directory, $hooks.id) }).Count) {
        throw 'Reloaded Mods must contain exactly KakarotAccess and the pinned Shared Hooks library.'
    }
    $hooksPrefix = "$($contract.package.reloadedDirectory)\Mods\$($hooks.id)\"
    $hooksInventory = @{}
    foreach ($pin in $hooks.files) {
        $relative = $hooksPrefix + $pin.path.Replace('/', '\')
        $hooksInventory[$relative] = $true
        if (-not $listed.ContainsKey($relative) -or [string]$listed[$relative].sha256 -cne $pin.sha256 -or
            [int64]$listed[$relative].length -ne [int64]$pin.size) { throw "Shared Hooks file differs from its official pin: $relative" }
    }
    foreach ($relative in $listed.Keys) {
        if ($relative.StartsWith($hooksPrefix, [StringComparison]::OrdinalIgnoreCase) -and
            -not $hooksInventory.ContainsKey($relative)) { throw "Unexpected Shared Hooks file: $relative" }
    }
    $modRoot = Join-Path $reloaded "Mods\$($contract.mod.directory)"
    $modConfigPath = Join-Path $modRoot 'ModConfig.json'
    $modText = [IO.File]::ReadAllText((Assert-OrdinaryFile -Path $modConfigPath -Label 'ModConfig.json').FullName)
    $mod = $modText | ConvertFrom-Json
    foreach ($name in @($mod.PSObject.Properties.Name)) {
        if (@($contract.reloaded.modConfigProperties) -cnotcontains $name) { throw "ModConfig.json has a non-Reloaded property: $name" }
    }
    if ($mod.ModId -cne $contract.mod.id -or $mod.ModNativeDll64 -cne $contract.mod.nativeDll64 -or
        $mod.ModNativeDll32 -cne '' -or $mod.ModDll -cne '' -or $mod.ModR2RManagedDll32 -cne '' -or
        $mod.ModR2RManagedDll64 -cne '' -or $mod.IsLibrary -ne $false -or $mod.IsUniversalMod -ne $false -or
        (@($mod.SupportedAppId) -join '|') -cne $contract.host.appId -or @($mod.ModDependencies).Count -ne 0 -or
        $mod.ModVersion -cne $version) {
        throw 'ModConfig.json is not the official native-mod configuration for KakarotAccess.'
    }
    if ($modText -cne (New-ModConfigJson -Contract $contract -Version $version)) {
        throw 'ModConfig.json differs from the expected native-mod configuration.'
    }
    [void](Assert-NativeX64Dll -Path (Join-Path $modRoot $contract.mod.nativeDll64) -Label $contract.mod.nativeDll64 `
        -RequiredExports @($contract.mod.requiredNativeExports))
    $versionFile = Join-Path $modRoot 'version.txt'
    if ([IO.File]::ReadAllText((Assert-OrdinaryFile -Path $versionFile -Label 'mod version.txt').FullName) -cne $version) {
        throw 'Mod version.txt does not match the package version.'
    }
    $resources = Join-Path $modRoot $contract.mod.nativeRuntime.directory
    Assert-OrdinaryTree -Root $resources -Label 'Native resources'
    foreach ($file in @($contract.mod.nativeRuntime.requiredResources)) {
        [void](Assert-OrdinaryFile -Path (Join-Path $resources $file) -Label "Resource $file")
    }
    $prism = $contract.mod.nativeRuntime.prismDll
    [void](Assert-NativeX64Dll -Path (Join-Path $resources $prism) -Label $prism `
        -RequiredExports @($contract.mod.nativeRuntime.prismExports))
    if (Test-Path -LiteralPath (Join-Path $modRoot 'Scripts')) {
        throw 'The native mod contains a legacy Scripts directory.'
    }
    $modPrefix = "$($contract.package.reloadedDirectory)\Mods\$($contract.mod.directory)\"
    foreach ($relative in $listed.Keys) {
        if ($relative -match '(?i)(^|\\)(?:UE4SS|lua[^\\]*|[^\\]+_bridge)\.dll$|\.lua$') {
            throw "Package contains a legacy runtime file: $relative"
        }
        if (-not $relative.StartsWith($modPrefix, [StringComparison]::OrdinalIgnoreCase)) { continue }
        $modFile = $relative.Substring($modPrefix.Length)
        if ($modFile -in @('ModConfig.json', 'version.txt', $contract.mod.nativeDll64, "Resources\$prism")) { continue }
        if ($modFile -match '^Resources\\(?:lang\\[^\\]+\.txt|sounds\\[^\\]+\.wav)$') { continue }
        throw "Unexpected file in the native mod: $modFile"
    }

    # 7. Private runtime.
    $runtime = Join-Path $root $contract.package.runtimeDirectory
    foreach ($required in @($contract.dotnet.requiredFiles)) {
        [void](Assert-OrdinaryFile -Path (Join-Path $runtime $required.Replace('/', '\')) -Label "Runtime $required")
    }
    foreach ($binary in @('dotnet.exe', $contract.dotnet.hostfxr)) {
        $pe = Get-PeInfo -Path (Join-Path $runtime $binary.Replace('/', '\'))
        if ($pe.Machine -ne 0x8664) { throw "Private runtime binary is not x64: $binary" }
    }

    # 8. Notices.
    $licenses = Join-Path $root $contract.package.licensesDirectory
    $reloadedLicense = Assert-OrdinaryFile -Path (Join-Path $licenses $contract.reloaded.license.packagedAs) -Label 'Reloaded licence'
    if ((Get-Sha256 $reloadedLicense.FullName) -cne $contract.reloaded.license.sha256) { throw 'Reloaded licence does not match its pin.' }
    foreach ($license in @($contract.dotnet.licenses) + @($hooks.license, $contract.prismLicense, $contract.minHookLicense)) {
        $file = Assert-OrdinaryFile -Path (Join-Path $licenses $license.name) -Label $license.name
        if ((Get-Sha256 $file.FullName) -cne $license.sha256) { throw "Notice does not match its pin: $($license.name)" }
    }
    [void](Assert-OrdinaryFile -Path (Join-Path $licenses 'THIRD-PARTY-NOTICES.md') -Label 'Third-party notice index')

    # 9. The launcher is the release build of this contract.
    $launcher = Join-Path $root $contract.package.launcherName
    $pe = Get-PeInfo -Path ([string](Assert-OrdinaryFile -Path $launcher -Label 'Launcher').FullName)
    if ($pe.Machine -ne 0x8664 -or $pe.IsDll) { throw 'Launcher is not an x64 executable.' }
    $describeOut = Join-Path ([IO.Path]::GetTempPath()) ('kakarot-describe-' + [Guid]::NewGuid().ToString('N') + '.json')
    try {
        $process = Start-Process -FilePath $launcher -ArgumentList '--describe-contract' -NoNewWindow -Wait -PassThru `
            -RedirectStandardOutput $describeOut
        if ($process.ExitCode -ne 0) { throw "Launcher --describe-contract exited with $($process.ExitCode)." }
        $described = [IO.File]::ReadAllText($describeOut) | ConvertFrom-Json
    } finally { Remove-Item -LiteralPath $describeOut -Force -ErrorAction SilentlyContinue }
    if ($described.testBuild -ne $false) { throw 'The packaged launcher is a TEST build.' }
    if ($described.nativeReader -ne $true) {
        throw 'The launcher must select the native resource layout.'
    }
    $pairs = @(
        @($described.modId, $contract.mod.id), @($described.modDirectory, $contract.mod.directory),
        @($described.nativeDll64, $contract.mod.nativeDll64), @($described.hostAppId, $contract.host.appId),
        @($described.hostExecutableName, $contract.host.executableName), @($described.hostSha256, $contract.host.sha256),
        @([string]$described.hostSize, [string]$contract.host.size), @([string]$described.steamAppId, [string]$contract.host.steamAppId),
        @($described.launchArguments, $contract.host.launchArguments), @($described.reloadedVersion, $contract.reloaded.version),
        @($described.dotnetVersion, $contract.dotnet.version), @($described.sharedHooksVersion, $hooks.version),
        @($described.hostWrapper, $contract.host.bootstrapLauncher), @($described.hostWrapperSha256, $contract.host.bootstrapLauncherSha256),
        @([string]$described.hostWrapperSize, [string]$contract.host.bootstrapLauncherSize), @($described.routeVariable, $contract.host.routeVariable),
        @($described.hd.appsDirectory, $contract.host.hd.appsDirectory), @($described.hd.executable, $contract.host.hd.executable),
        @($described.hd.sha256, $contract.host.hd.sha256), @([string]$described.hd.size, [string]$contract.host.hd.size),
        @($described.hd.wrapper, $contract.host.hd.bootstrapLauncher), @($described.hd.wrapperSha256, $contract.host.hd.bootstrapLauncherSha256),
        @([string]$described.hd.wrapperSize, [string]$contract.host.hd.bootstrapLauncherSize),
        @($described.hd.launchArguments, $contract.host.hd.launchArguments), @($described.hd.workingDirectory, $contract.host.hd.workingDirectory))
    foreach ($pair in $pairs) { if ([string]$pair[0] -cne [string]$pair[1]) { throw "Launcher contract differs: $($pair[0]) vs $($pair[1])" } }
    $describedLoader = @($described.loaderFiles | ForEach-Object { "$($_.path)|$($_.size)|$($_.sha256)" })
    $contractLoader = @($contract.reloaded.loaderFiles | ForEach-Object { "$($_.path.Replace('/', '\'))|$($_.size)|$($_.sha256)" })
    if (($describedLoader -join ';') -cne ($contractLoader -join ';')) { throw 'Launcher loader pins differ from contract.json.' }

    return [pscustomobject]@{
        Path = $root; Version = $version; HostPath = $hostPath; HdHostPath = $hdHostPath; Files = $onDisk.Count
        ModId = $contract.mod.id; Reloaded = $contract.reloaded.version; DotNet = $contract.dotnet.version
    }
}

function New-DeterministicZip {
    # -Prefix puts every entry under one folder (the release zip extracts into the game folder).
    param([string] $Root, [string] $Destination, [string] $Prefix = '')
    Add-Type -AssemblyName System.IO.Compression
    $files = Get-PackageFiles -Root $Root
    $stream = New-Object IO.FileStream($Destination, [IO.FileMode]::CreateNew, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
    try {
        $archive = New-Object IO.Compression.ZipArchive($stream, [IO.Compression.ZipArchiveMode]::Create, $true)
        try {
            $timestamp = New-Object DateTimeOffset(2000, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
            foreach ($relative in $files.Keys) {
                $entry = $archive.CreateEntry($Prefix + $relative.Replace('\', '/'), [IO.Compression.CompressionLevel]::Optimal)
                $entry.LastWriteTime = $timestamp
                $source = [IO.File]::OpenRead($files[$relative])
                try { $target = $entry.Open(); try { $source.CopyTo($target) } finally { $target.Dispose() } }
                finally { $source.Dispose() }
            }
        } finally { $archive.Dispose() }
    } finally { $stream.Dispose() }
}

# ---- build -----------------------------------------------------------------------------------------

function Build-KakarotReloadedPackage {
    param([System.Collections.IDictionary] $Options)
    # Every option is defined (strict mode refuses unknown members), and typos are errors.
    $complete = [ordered]@{ OutputPath = $null; Version = $null; NativeDllPath = $null; ResourcesPath = $null; PrismDllPath = $null
        LauncherPath = $null; GameExecutable = $null; DependencyCachePath = $null; AllowDownload = $false; Zip = $false }
    foreach ($key in @($Options.Keys)) {
        if (-not $complete.Contains($key)) { throw "Unknown package option: $key" }
        $complete[$key] = $Options[$key]
    }
    $Options = $complete
    foreach ($required in 'OutputPath', 'Version', 'NativeDllPath', 'GameExecutable') {
        if ([string]::IsNullOrWhiteSpace([string]$Options[$required])) { throw "Package option $required is required." }
    }
    $contract = Get-KakarotContract
    $semver = '^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?$'
    if ($Options.Version -notmatch $semver) { throw "Version must be semantic (for example 0.2.0-reloaded.1): $($Options.Version)" }
    $output = [IO.Path]::GetFullPath($Options.OutputPath)
    if (Test-Path -LiteralPath $output) { throw "Output already exists: $output" }
    $parent = Split-Path -Parent $output
    New-Item -ItemType Directory -Path $parent -Force | Out-Null

    $resourceSource = if ($Options.ResourcesPath) { [IO.Path]::GetFullPath($Options.ResourcesPath) } else {
        Join-Path $script:RepoRoot 'mod\KakarotAccess\Resources'
    }
    $prismSource = if ($Options.PrismDllPath) { [IO.Path]::GetFullPath($Options.PrismDllPath) } else {
        Join-Path $script:RepoRoot 'libs\prism\bin\prism.dll'
    }
    $hostPath = $Options.GameExecutable
    if (-not [IO.Path]::IsPathFullyQualified($hostPath) -or [IO.Path]::GetFileName($hostPath) -cne $contract.host.executableName) {
        throw "GameExecutable must be the full path of $($contract.host.executableName): $hostPath"
    }
    $hostPath = [IO.Path]::GetFullPath($hostPath)

    # Reject a different runtime before assembling the package.
    [void](Assert-NativeX64Dll -Path $Options.NativeDllPath -Label $contract.mod.nativeDll64 `
        -RequiredExports @($contract.mod.requiredNativeExports))
    Assert-OrdinaryTree -Root $resourceSource -Label 'Native resource source'
    foreach ($file in @($contract.mod.nativeRuntime.requiredResources)) {
        [void](Assert-OrdinaryFile -Path (Join-Path $resourceSource $file) -Label "Mod resource $file")
    }
    [void](Assert-NativeX64Dll -Path $prismSource -Label 'PRISM runtime (pass -PrismDllPath)' `
        -RequiredExports @($contract.mod.nativeRuntime.prismExports))
    $launcher = $Options.LauncherPath
    if (-not $launcher) {
        $built = & (Join-Path $script:RepoRoot 'src\reloaded_launcher\build.ps1')
        $launcher = $built.Path
    }
    [void](Assert-OrdinaryFile -Path $launcher -Label 'Launcher')

    $kakarotCache = Join-Path $env:LOCALAPPDATA 'KakarotAccess\BuildCache'
    $cacheRoot = if ($Options.DependencyCachePath) { $Options.DependencyCachePath } else { $kakarotCache }
    $searchDirs = @((Join-Path $cacheRoot 'prerequisites'), (Join-Path $cacheRoot 'portable-dotnet-9.0.8'), $cacheRoot, $kakarotCache)
    $release = Get-PinnedInput -Directories $searchDirs -Name $contract.reloaded.release.assetName -Url $contract.reloaded.release.url `
        -Algorithm SHA256 -Expected $contract.reloaded.release.sha256 -Size ([int64]$contract.reloaded.release.size) `
        -DownloadDirectory $kakarotCache -AllowDownload:$Options.AllowDownload
    $hooks = $contract.reloaded.sharedHooks
    $hooksArchive = Get-PinnedInput -Directories $searchDirs -Name $hooks.asset -Url $hooks.url `
        -Algorithm SHA256 -Expected $hooks.sha256 -Size ([int64]$hooks.size) -DownloadDirectory $kakarotCache -AllowDownload:$Options.AllowDownload
    $runtimeArchives = @(foreach ($archive in @($contract.dotnet.archives)) {
        Get-PinnedInput -Directories $searchDirs -Name $archive.name -Url $archive.url -Algorithm SHA512 -Expected $archive.sha512 `
            -DownloadDirectory $kakarotCache -AllowDownload:$Options.AllowDownload
    })
    $notices = @(foreach ($license in @($contract.dotnet.licenses) + @($hooks.license, $contract.prismLicense, $contract.minHookLicense)) {
        [pscustomobject]@{ Name = $license.name; Path = (Get-PinnedInput -Directories $searchDirs -Name $license.name -Url $license.url `
            -Algorithm SHA256 -Expected $license.sha256 -Size ([int64]$license.size) -DownloadDirectory $kakarotCache -AllowDownload:$Options.AllowDownload) }
    })

    $staging = Join-Path $parent ('.kakarot-reloaded-staging-' + [Guid]::NewGuid().ToString('N'))
    try {
        New-Item -ItemType Directory -Path $staging | Out-Null
        $reloaded = Join-Path $staging $contract.package.reloadedDirectory
        $licenses = Join-Path $staging $contract.package.licensesDirectory
        New-Item -ItemType Directory -Path $reloaded, $licenses -Force | Out-Null

        Copy-Item -LiteralPath $launcher -Destination (Join-Path $staging $contract.package.launcherName)
        Expand-ReloadedLoader -ReleaseZip $release -ReloadedRoot $reloaded -LicenseTarget (Join-Path $licenses $contract.reloaded.license.packagedAs) -Contract $contract
        Expand-SharedHooks -Archive $hooksArchive -ReloadedRoot $reloaded -Contract $contract
        Write-TextFile -Path (Join-Path $reloaded $contract.reloaded.portableMarker) -Text ''
        foreach ($keep in @('User\Mods\.keep', 'User\Misc\.keep', 'Plugins\.keep')) { Write-TextFile -Path (Join-Path $reloaded $keep) -Text '' }
        Write-TextFile -Path (Join-Path $reloaded "Apps\$($contract.host.appId)\AppConfig.json") -Text (New-AppConfigJson -Contract $contract -HostPath $hostPath -Route original)
        $hdPaths = Get-HdHostPaths -Contract $contract -OriginalHostPath $hostPath
        Write-TextFile -Path (Join-Path $reloaded "$($contract.host.hd.appsDirectory)\$($contract.host.appId)\AppConfig.json") `
            -Text (New-AppConfigJson -Contract $contract -HostPath $hdPaths.Executable -Route hd)

        $modRoot = Join-Path $reloaded "Mods\$($contract.mod.directory)"
        New-Item -ItemType Directory -Path $modRoot -Force | Out-Null
        Write-TextFile -Path (Join-Path $modRoot 'ModConfig.json') -Text (New-ModConfigJson -Contract $contract -Version $Options.Version)
        Copy-Item -LiteralPath $Options.NativeDllPath -Destination (Join-Path $modRoot $contract.mod.nativeDll64)
        Write-TextFile -Path (Join-Path $modRoot 'version.txt') -Text $Options.Version
        $resources = Join-Path $modRoot $contract.mod.nativeRuntime.directory
        $resourceExtensions = [ordered]@{ lang = '.txt'; sounds = '.wav' }
        foreach ($group in $resourceExtensions.Keys) {
            $source = Join-Path $resourceSource $group
            $target = Join-Path $resources $group
            New-Item -ItemType Directory -Path $target -Force | Out-Null
            foreach ($file in (Get-ChildItem -LiteralPath $source -File -Filter "*$($resourceExtensions[$group])")) {
                Copy-Item -LiteralPath $file.FullName -Destination $target
            }
        }
        Copy-Item -LiteralPath $prismSource -Destination (Join-Path $resources $contract.mod.nativeRuntime.prismDll)

        Expand-PrivateRuntime -Archives $runtimeArchives -Destination (Join-Path $staging $contract.package.runtimeDirectory) -Contract $contract
        foreach ($notice in $notices) { Copy-Item -LiteralPath $notice.Path -Destination (Join-Path $licenses $notice.Name) }
        $noticeIndex = @"
# Third-party components

| Component | Version | Licence | Source |
|---|---|---|---|
| Reloaded-II (loader and bootstrapper only) | $($contract.reloaded.version) | GPL-3.0 ($($contract.reloaded.license.packagedAs)) | $($contract.reloaded.release.sourceCodeUrl) |
| Reloaded Shared Hooks (x64) | $($hooks.version) | LGPL-3.0 ($($hooks.license.name)) | https://github.com/Sewer56/Reloaded.SharedLib.Hooks.ReloadedII/tree/$($hooks.version) |
| Prism | Bundled x64 build | MPL-2.0 ($($contract.prismLicense.name)) | https://github.com/ethindp/prism |
| MinHook | 1.3.4 | BSD-2-Clause (MinHook-LICENSE.txt) | https://github.com/TsudaKageyu/minhook/tree/v1.3.4 |
| .NET runtime and Windows Desktop runtime (x64) | $($contract.dotnet.version) | MIT (dotnet-LICENSE.txt, dotnet-THIRD-PARTY-NOTICES.txt) | https://github.com/dotnet/runtime/tree/v$($contract.dotnet.version) |

Reloaded-II files are the unmodified official release asset $($contract.reloaded.release.assetName)
(SHA-256 $($contract.reloaded.release.sha256)). The .NET runtime is the unmodified official
portable archive set listed in contract.json (SHA-512 pinned).
"@
        Write-TextFile -Path (Join-Path $licenses 'THIRD-PARTY-NOTICES.md') -Text (($noticeIndex -replace "`r`n", "`n") + "`n")
        $controls = @'

The native reader uses PRISM for speech and braille. Once the game is open, press F8 to
check the selected screen reader. F1 repeats the current item, F2 reads the visible controls,
and Ctrl+F8 silences the reader. Use Ctrl+F2 to toggle automatic control descriptions.

In the field, press R3 or V to open the radar target picker. F3 toggles quest radar, and F5
describes the current target relative to you. Press F10 or hold L3 and tap Y to hear the
current quest objective. Press L3 and R3 together to open mod settings.

Guidance checks nearby terrain as you walk or fly and reports when it cannot verify a route.
Flight directions follow your current movement mode. The World Map reads visible side quest
and Dragon Ball badges. Within a marked area, use the Dragon Balls category in the radar
picker to select a ball. Shift+F3 switches to direct bearing. Press it again to restore
checked guidance with orb detours where supported.
'@
        $playerReadme = @"
KakarotAccess (Reloaded II build) $($Options.Version)

With Steam running, open KakarotAccess-Launcher.exe. To use the Steam shortcut, set this game's
Launch Options to the quoted full path to KakarotAccess-Launcher.exe followed by --steam %command%.
Steam's own "play original" / "play HD" choice then selects the matching build: the launcher
recognises each Steam launch wrapper by its exact path and file hash, and starts that build's game
executable after checking its hash as well.

Supported game builds (the same Steam install, app 851850):
  original  $hostPath
  HD        $($hdPaths.Executable)
Any other copy of the game is refused. Started directly, KakarotAccess-Launcher.exe runs the
original build; KakarotAccess-Launcher.exe --hd runs the HD build.

The launcher refuses to start while the UE4SS version of KakarotAccess is still installed beside the
selected game executable, so the two never load together.

The launcher temporarily points Reloaded II's settings at this folder during startup and restores
your profile when the native reader is ready. Reloaded may create steam_appid.txt during startup.
The launcher clears that temporary marker when it can verify it came from this launch.
Logs go in Logs. Mod preferences go in UserData.
$controls
"@
        Write-TextFile -Path (Join-Path $staging 'README-RELOADED.txt') -Text ((($playerReadme -replace "`r`n", "`n").Trim()) + "`n")

        Assert-OrdinaryTree -Root $staging -Label 'Staged package'
        Write-KakarotPayloadManifest -Root $staging -HostPath $hostPath -Version $Options.Version
        Write-KakarotPackageManifest -Root $staging -HostPath $hostPath -Version $Options.Version -Provenance ([ordered]@{
            nativeDll = [ordered]@{ fileName = [IO.Path]::GetFileName($Options.NativeDllPath); sha256 = (Get-Sha256 $Options.NativeDllPath) }
            launcher = [ordered]@{ sha256 = (Get-Sha256 $launcher) }
            reloadedRelease = $contract.reloaded.release.sha256
            sharedHooksRelease = $hooks.sha256
            resourcesSource = $(if ($Options.ResourcesPath) { 'external' } else { 'mod/KakarotAccess/Resources' })
            prismSha256 = (Get-Sha256 $prismSource)
        })
        [void](Test-KakarotReloadedPackage -Path $staging -ExpectedGameExecutable $hostPath)
        Move-Item -LiteralPath $staging -Destination $output
    } finally {
        if (Test-Path -LiteralPath $staging) { Remove-Item -LiteralPath $staging -Recurse -Force }
    }

    $result = [ordered]@{ PackagePath = $output; Version = $Options.Version; HostPath = $hostPath; HdHostPath = $hdPaths.Executable }
    if ($Options.Zip) {
        $zipPath = Join-Path $parent "$($contract.package.name)-$($Options.Version).zip"
        if (Test-Path -LiteralPath $zipPath) { throw "Zip already exists: $zipPath" }
        New-DeterministicZip -Root $output -Destination $zipPath
        $zipHash = Get-Sha256 $zipPath
        Write-TextFile -Path "$zipPath.sha256" -Text "$zipHash  $([IO.Path]::GetFileName($zipPath))`n"
        $result.ZipPath = $zipPath
        $result.ZipSha256 = $zipHash
    }
    return [pscustomobject]$result
}

# ---- entry point -------------------------------------------------------------------------------------

if ($PSCmdlet.ParameterSetName -eq 'Library') { return }
if ($PSCmdlet.ParameterSetName -eq 'Verify') {
    Test-KakarotReloadedPackage -Path $VerifyPath -ExpectedGameExecutable $ExpectedGameExecutable
    return
}
Build-KakarotReloadedPackage -Options @{
    OutputPath = $OutputPath; Version = $Version; NativeDllPath = $NativeDllPath; ResourcesPath = $ResourcesPath
    PrismDllPath = $PrismDllPath; LauncherPath = $LauncherPath; GameExecutable = $GameExecutable
    DependencyCachePath = $DependencyCachePath; AllowDownload = [bool]$AllowDownload; Zip = [bool]$Zip
}
