#!/usr/bin/env python3
"""Development client for the KakarotAccess development host (reference/dev-tools.md).

    python tools/dev/kak.py install          game CLOSED: build the dev host + core, package, deploy
    python tools/dev/kak.py deploy           game RUNNING: rebuild the core, swap it in, wait for it
    python tools/dev/kak.py log [n]          last n lines of the current session's log
    python tools/dev/kak.py <command ...>    send one pipe command: status, screen, speech [n],
                                             census, find <Class>, props <path|0xaddr> [filter],
                                             pad <buttons..> [ms], reload, host, help

The game folder defaults to the Steam path below; set KAKAROT_GAME to override.
"""
import datetime
import os
import shutil
import subprocess
import sys
import time

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
GAME = os.environ.get("KAKAROT_GAME", r"D:\games\steam\steamapps\common\DRAGON BALL Z KAKAROT")
PACKAGE_ROOT = os.path.join(GAME, "KakarotAccess")
MOD_DIR = os.path.join(PACKAGE_ROOT, "Reloaded-II", "Mods", "KakarotAccess")
LOG = os.path.join(PACKAGE_ROOT, "Logs", "KakarotAccess.Reloaded.log")
BUILD = os.path.join(REPO, "dist", "dev-build")
BUILT = os.path.join(BUILD, "Release")
PIPE = r"\\.\pipe\KakarotAccess.Dev"


class NoHost(Exception):
    pass


def send(line, timeout=45.0):
    """One request per connection; the host closes the pipe after its reply."""
    deadline = time.time() + timeout
    missing_since = None
    while True:
        try:
            pipe = open(PIPE, "r+b", buffering=0)
            break
        except FileNotFoundError:
            # Between two connections the host briefly has no pipe instance.
            missing_since = missing_since or time.time()
            if time.time() - missing_since > 3:
                raise NoHost()
        except OSError:  # busy: another client is being served
            pass
        if time.time() > deadline:
            raise TimeoutError("the development pipe stayed busy")
        time.sleep(0.15)
    with pipe:
        pipe.write((line.strip() + "\n").encode("utf-8"))
        data = bytearray()
        while True:
            try:
                chunk = pipe.read(1 << 16)
            except OSError:
                break
            if not chunk:
                break
            data += chunk
    return data.decode("utf-8", "replace").rstrip("\n")


def run(command, **kwargs):
    print("+", " ".join(command) if isinstance(command, list) else command, flush=True)
    subprocess.run(command, check=True, **kwargs)


def game_running():
    out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq AT-Win64-Shipping.exe", "/NH"],
                         capture_output=True, text=True).stdout
    return "AT-Win64-Shipping.exe" in out


def build(target=None):
    if not os.path.exists(os.path.join(BUILD, "CMakeCache.txt")):
        run(["cmake", "-S", os.path.join(REPO, "src", "reloaded_native"), "-B", BUILD, "-A", "x64",
             "-DKAKAROT_HOT_RELOAD=ON", "-DBUILD_TESTING=OFF"])
    command = ["cmake", "--build", BUILD, "--config", "Release"]
    if target:
        command += ["--target", target]
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode:
        errors = [l for l in result.stdout.splitlines() if " error " in l or "error C" in l]
        print("\n".join(errors[:30]) or result.stdout[-4000:])
        sys.exit("build failed")


def wait_ready(timeout=90):
    """Until the core answers with its status (the object index warms up for ~12 s)."""
    deadline = time.time() + timeout
    last = ""
    while time.time() < deadline:
        try:
            last = send("status", timeout=10)
        except NoHost:
            last = "no development host"
        if last.startswith("version"):
            return last
        time.sleep(1)
    sys.exit("core not ready: " + last)


def deploy():
    build("KakarotAccess.Core")
    try:
        before = send("host", timeout=10)
    except NoHost:
        sys.exit("No development host is running. With the game closed run: kak.py install")
    shutil.copy2(os.path.join(BUILT, "KakarotAccess.Core.dll"), os.path.join(MOD_DIR, "KakarotAccess.Core.dll"))
    print("core copied; waiting for the host to swap it (" + before + ")")
    deadline = time.time() + 15
    while time.time() < deadline and send("host", timeout=10) == before:
        time.sleep(0.5)
    print(wait_ready())


def install():
    if game_running():
        sys.exit("Close the game first: install replaces the resident host DLL.")
    build()
    stamp = datetime.datetime.now().strftime("%Y%m%d%H%M")
    tag = subprocess.run(["git", "describe", "--tags", "--abbrev=0"], cwd=REPO, capture_output=True,
                         text=True).stdout.strip().lstrip("v") or "0.0.0"
    version = f"{tag}-hot.{stamp}"
    package = os.path.join(REPO, "dist", "dev-package")
    shutil.rmtree(package, ignore_errors=True)
    run(["pwsh", "-NoProfile", "-File", os.path.join(REPO, "package.ps1"), "-OutputPath", package,
         "-Version", version, "-NativeDllPath", os.path.join(BUILT, "KakarotAccess.Native.dll"),
         "-GameExecutable", os.path.join(GAME, "AT", "Binaries", "Win64", "AT-Win64-Shipping.exe"),
         "-PrismDllPath", os.path.join(REPO, "libs", "prism", "bin", "prism.dll")])
    code = subprocess.run(["robocopy", package, PACKAGE_ROOT, "/MIR", "/NFL", "/NDL", "/NJH", "/NJS",
                           "/XD", "UserData", "Logs", "/XF", "installed-version.txt"]).returncode
    if code >= 8:
        sys.exit(f"robocopy failed ({code})")
    shutil.copy2(os.path.join(BUILT, "KakarotAccess.Core.dll"), os.path.join(MOD_DIR, "KakarotAccess.Core.dll"))
    logs = os.path.join(PACKAGE_ROOT, "Logs")
    old = os.path.join(logs, "old")
    for name in os.listdir(logs) if os.path.isdir(logs) else []:
        if name.startswith("census-"):
            os.makedirs(old, exist_ok=True)
            shutil.move(os.path.join(logs, name), os.path.join(old, name))
    print(f"installed {version} (development host). Start the game as usual; then use kak.py deploy.")


def tail_log(count):
    with open(LOG, encoding="utf-8", errors="replace") as file:
        lines = file.read().splitlines()
    start = max((i for i, l in enumerate(lines) if "Native reader package" in l), default=0)
    print("\n".join(lines[start:][-count:]))


def main(argv):
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__)
        return
    verb = argv[0]
    if verb == "install":
        install()
    elif verb == "deploy":
        deploy()
    elif verb == "build":
        build("KakarotAccess.Core")
    elif verb == "log":
        tail_log(int(argv[1]) if len(argv) > 1 else 60)
    elif verb == "wait":
        print(wait_ready())
    else:
        try:
            print(send(" ".join(argv)))
        except NoHost:
            sys.exit("No development host is running (game closed, or a release build is installed).")


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    main(sys.argv[1:])
