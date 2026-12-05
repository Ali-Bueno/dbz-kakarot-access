// Package binding and the release update check.
//
// A release package is built on one machine, so its payload manifest and Reloaded profiles name
// that machine's game folder. BindPackage rewrites them for the game folder on this machine (the
// installer runs `--bind <game folder>` after extracting; a Steam launch rebinds by itself when
// Steam's command names another folder). OfferUpdate asks GitHub for the newest release and, if
// the player agrees, hands over to the installer, which updates the package and starts the game
// again through Steam.
#pragma once

#include "launcher_core.h"

namespace kakarot {

// The game folder (the one holding AT.exe) a Steam command such as
// "<game>\AT.exe" or "<game>\dlc\Remaster\AT.exe" belongs to; empty if it names neither.
fs::path GameRootFromSteamCommand(const fs::path& steamCommand);

// The game folder the manifest is bound to.
fs::path BoundGameRoot(const PayloadManifest& manifest);

// Rebind the package at `root` to the game folder `gameRoot`: the manifest's host lines, both
// Reloaded AppConfig.json files and their manifest hashes. No change when already bound there.
bool BindPackage(const fs::path& root, const fs::path& gameRoot, Logger& log, std::wstring& error);

// -1, 0 or 1 comparing dotted release versions ("v0.2.1" vs "0.2.0"); `comparable` is false if either is not
// a plain dotted number (development builds such as "0.2.0-review" are never compared).
int CompareVersions(const std::wstring& left, const std::wstring& right, bool& comparable);

// Ask GitHub for the newest release; when it is newer than `installedVersion`, ask the player.
// Returns true when the installer was started and the launcher must exit without starting the
// game (the installer starts it again once the update is in place).
bool OfferUpdate(const std::wstring& installedVersion, const fs::path& gameRoot, Logger& log);

}  // namespace kakarot
