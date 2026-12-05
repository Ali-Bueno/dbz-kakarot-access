# KakarotAccess native build

KakarotAccess builds as a Windows x64 C++ mod for Reloaded II. The game viewport hook dispatches readers and guidance. PRISM runs on a worker to keep screen-reader calls off the game thread.

## Requirements

- Windows x64, PowerShell 7, CMake 3.23 or newer, and Visual Studio Build Tools with the Desktop development with C++ workload.
- 7-Zip for the pinned Reloaded Shared Hooks archive.
- DRAGON BALL Z: KAKAROT on Steam. Supply the full path to the supported Original shipping executable. The package derives the HD path in the same installation.
- Windows x64 PRISM. In the release's `prism-windows-x64.zip`, use `dynamic/release/bin/prism.dll`. The packager verifies the DLL architecture and the exports used by the native reader. [PRISM v0.18.2](https://github.com/ethindp/prism/releases/tag/v0.18.2)

## Build and verify

Run the commands from the repository root. Set the example paths for your installation.

```powershell
cmake -S src/reloaded_native -B dist/reloaded-build -A x64
cmake --build dist/reloaded-build --config Release
ctest --test-dir dist/reloaded-build -C Release --output-on-failure

$game = 'C:\SteamLibrary\steamapps\common\DRAGON BALL Z KAKAROT\AT\Binaries\Win64\AT-Win64-Shipping.exe'
$prism = 'C:\Dependencies\prism\dynamic\release\bin\prism.dll'
$package = @{
    OutputPath = 'dist/KakarotAccess'
    Version = '0.2.0-reloaded.1'
    GameExecutable = $game
    PrismDllPath = $prism
    NativeDllPath = 'dist/reloaded-build/Release/KakarotAccess.Native.dll'
    AllowDownload = $true
    Zip = $true
}
.\package.ps1 @package
.\package.ps1 -VerifyPath dist/KakarotAccess -ExpectedGameExecutable $game
.\src\reloaded_launcher\tests\Invoke-ReloadedLauncherTests.ps1
```

The packager builds the launcher and caches pinned dependencies in `%LOCALAPPDATA%\KakarotAccess\BuildCache`. Supply `-DependencyCachePath` to reuse an existing cache. `-Zip` also writes an archive and its SHA-256. The package manifest binds the release to the supplied full executable path.

The launcher tests use fixture executables and a temporary profile pointer. `-LiveGameExecutable` adds a read-only preflight against the provided Steam installation.

| Path | Responsibility |
| --- | --- |
| `src/reloaded_native/entry.cpp` | Reloaded entry point, binary identity checks, and the viewport hook |
| `src/reloaded_native/core.cpp`, `core_abi.h` | The core the hook drives: object index, reader runtime, fault backoff |
| `src/reloaded_native/dev_host.cpp` | Development only: hot-swappable core and the `\\.\pipe\KakarotAccess.Dev` pipe |
| `src/reloaded_native/native/` | Native menus, dialogue, descriptions, navigation, input, settings, audio, and PRISM |
| `src/reloaded_native/native/tests/` | Reader, navigation, input, and speech fixtures |
| `src/reloaded_launcher/` | Native launcher, Steam edition routing, dependency pins, and package fixtures |
| `mod/KakarotAccess/Resources/` | UTF-8 messages and WAV cues |
| `package.ps1` | Assemble and verify a native release package |

## Development build (hot reload)

`python tools/dev/kak.py install` (game closed) builds `dist/dev-build` with `-DKAKAROT_HOT_RELOAD=ON`
and deploys it; `python tools/dev/kak.py deploy` then swaps a rebuilt core into the running game.
Never release from that folder: `tools/release/New-KakarotRelease.ps1` refuses its host DLL. Details:
[development tools](reference/dev-tools.md).

See [the launcher contract](src/reloaded_launcher/README.md) for the package layout and [the installation section](README.md#installation-and-steam-launch) for Steam Launch Options. Record gameplay and audible speech results with the exact game edition and mod build. [Native conversion status](STATUS.md)
