# KakarotAccess on Reloaded II

KakarotAccess targets two Steam x64 executables for app 851850.

| Steam choice | Executable relative to the game directory | Engine | Steam wrapper |
| --- | --- | --- | --- |
| Original | `AT\Binaries\Win64\AT-Win64-Shipping.exe` | 4.21 | `AT.exe` |
| HD | `dlc\Remaster\AT\Binaries\Win64\AT-Win64-Shipping.exe` | 4.27 | `dlc\Remaster\AT.exe` |

The launcher checks the selected full path, PE architecture, size, and SHA-256. With `--steam %command%`, Steam's expanded wrapper path selects the profile. The launcher starts that edition's executable with the wrapper's `AT` argument and working directory. With Steam running, direct launch selects Original and `--hd` selects HD.

## Package and startup

The native reader exports `ReloadedStart` and `KakarotAccessNativeRuntime`. PRISM, language files, and cues live under `Reloaded-II/Mods/KakarotAccess/Resources`. The launcher brings Reloaded II 1.30.3, Shared Hooks 1.16.3, and private .NET 9.0.8 runtimes. [Reloaded II native mod entry point](https://github.com/Reloaded-Project/Reloaded-II/blob/1.30.3/docs/NativeMods.md)

Both editions have the same Reloaded AppId. The launcher temporarily selects `Apps` for Original or `Apps-HD` for HD through Reloaded's shared profile pointer. It restores the prior pointer when the reader signals readiness and handles interrupted leases. It checks for a conflicting active legacy proxy beside the game before starting. Logs go in `Logs` and accessibility preferences go in `UserData`. [Reloaded II Steam hook](https://github.com/Reloaded-Project/Reloaded-II/blob/1.30.3/source/Reloaded.Mod.Loader/Utilities/Steam/SteamHook.cs)

## Verification

[Build and package instructions](../../BUILD.md) cover the release path. Use `build.ps1` here to compile the launcher separately. The fixture option `-TestHostSha256` builds a test launcher for disposable game processes and a fixture profile pointer. The package verifier requires a release launcher.

`KakarotAccess-Launcher.exe --verify --steam "<full path to AT.exe>"` checks a bound Steam route while the game is closed. Use each wrapper to check both editions. The launcher records the wrapper, executable, result, and reason in `Logs/launcher.log`.
