"""Builds the one file the players of a server get: "NHL Legacy 360.exe", the launcher with the game in it.

    python lc-launcher/tools/build_launcher.py [--seed <folder>] [--game <folder>] [--dev] [--server <folder>] [--out <folder>]

--game    the folder the game was built in, with nhllegacy.exe, rexruntime.dll and amd_fidelityfx_vk.dll
          (default: the release build, out/build/win-amd64-vk-opt/release)
--seed    the shaders the game prepares at its first start (tools/e2e/shader_seed_capture.ps1), three files
          454109EC.* (default: data/shader_seed beside the repositories). They hold the game's own shader code:
          they go into the launcher, never into git
--dev     take a dev build of the game, for a test server: with it a player can switch on what is only for tests
--server  the source of Legacy Connected, which the connection helper is built from (default: the folder server or
          legacy-connected beside this repository)
--out     the folder the file goes to (default: out/dist)

Upload the file on the server under Admin, Game files; the launchers then update themselves.
"""
import argparse
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys
import time
import urllib.request
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
NEWS = os.path.join(ROOT, "lc-launcher", "app", "whats_new.txt")

# FFmpeg, the EALayer3 encoder, SDL3, Microsoft's runtime and the licences, as the port's
# author publishes them. Nothing else is taken from that file.
PARTS_ZIP = "NHL-Legacy-Native_v1.0.5.zip"
PARTS_URL = "https://github.com/csrpfivem/PS3NHLLegacyRecomp/releases/download/v1.0.5/" + PARTS_ZIP
PARTS_SHA256 = "cd4ecf3fff882df63704774b6132b136d1ab7160fd3e99f526e9a116a1b0dc32"
SEED = ("454109EC.xsh", "454109EC.fbo.vk.xpso", "454109EC.fbo.vk.xrtp")
OURS = ("NHLLegacy.exe", "NHLLauncher.exe")


def say(text):
    print(f"[{time.strftime('%H:%M:%S')}] {text}", flush=True)


def run(*cmd, cwd=ROOT, env=None):
    if subprocess.run(cmd, cwd=cwd, env=env).returncode:
        sys.exit("This step failed: " + " ".join(cmd))


def dev(*cmd):
    run("cmd", "/d", "/c", "lc-launcher\\tools\\devenv.cmd", *cmd)


def sha256(path):
    if not os.path.isfile(path):
        return ""
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def check_tools(server):
    missing = []
    if sys.version_info < (3, 11):
        missing.append("Python 3.11 or newer")
    with open(os.path.join(ROOT, "lc-launcher", "tools", "devenv.cmd")) as f:
        vcvars = f.read().split('call "', 1)[1].split('"', 1)[0]
    if not os.path.isfile(vcvars):
        missing.append('Visual Studio 2022 Build Tools with "Desktop development with C++"')
    if not glob.glob(os.path.join(ROOT, "toolchain", "clang+llvm-23.1.3-*", "bin", "clang-cl.exe")):
        missing.append("LLVM 23.1.3 for Windows, unpacked into toolchain\\ (clang+llvm-23.1.3-x86_64-pc-windows-msvc.tar.xz "
                       "from github.com/llvm/llvm-project/releases)")
    for tool, name in (("cmake", "CMake 3.24 or newer"), ("ninja", "Ninja"), ("go", "Go 1.27 or newer")):
        if not shutil.which(tool):
            missing.append(name)
    if not os.path.isdir(os.path.join(server, "cmd", "lcconnect")):
        missing.append("the source of Legacy Connected: name its folder with --server")
    if missing:
        sys.exit("Missing on this computer:\n  " + "\n  ".join(missing))


def build(source, folder, *targets, options=()):
    if not os.path.isfile(os.path.join(ROOT, folder, "build.ninja")):
        dev("cmake", "-S", source, "-B", folder, "-G", "Ninja", "-DCMAKE_C_COMPILER=clang-cl",
            "-DCMAKE_CXX_COMPILER=clang-cl", "-DCMAKE_BUILD_TYPE=Release", *options)
    dev("cmake", "--build", folder, "--target", *targets)


def get_parts(program):
    """The files that are not ours, once."""
    done = os.path.join(program, ".parts")
    if os.path.isfile(done) and open(done).read() == PARTS_SHA256:
        return
    file = os.path.join(ROOT, "toolchain", PARTS_ZIP)
    if sha256(file) != PARTS_SHA256:
        say("Loading FFmpeg and the other parts, 178 MB")
        with urllib.request.urlopen(PARTS_URL) as r, open(file + ".part", "wb") as f:
            shutil.copyfileobj(r, f, 1 << 20)
        if sha256(file + ".part") != PARTS_SHA256:
            sys.exit("The download is damaged. Try again.")
        os.replace(file + ".part", file)
    with zipfile.ZipFile(file) as z:
        for e in z.infolist():
            name = e.filename.split("/", 1)[-1]
            if e.is_dir() or not name or name in OURS or ".." in name:
                continue
            to = os.path.join(program, name)
            os.makedirs(os.path.dirname(to), exist_ok=True)
            with z.open(e) as r, open(to, "wb") as f:
                shutil.copyfileobj(r, f)
    with open(done, "w") as f:
        f.write(PARTS_SHA256)


def version():
    """The number at the top of whats_new.txt, which the launcher shows its player."""
    with open(NEWS, encoding="utf-8") as f:
        number = f.readline().split("|")[0].strip()
    if not re.fullmatch(r"\d+\.\d+\.\d+", number):
        sys.exit(f"{NEWS} does not start with a version")
    return number


def check_kind(exe, dev):
    """Lets only a release build of the Xbox 360 game through, by the text the build has in it."""
    with open(exe, "rb") as f:
        found = re.search(rb"NHL_BUILD_KIND=(\w+) ([\w+]+)", f.read())
    kind, commit = (x.decode() for x in found.groups()) if found else ("dev", "without a mark")
    say(f"Xbox 360 game: {kind} build {commit}")
    if kind != "release" and not dev:
        sys.exit(f"{exe} is not a release build. Players get the one from the folder release; --dev takes this one for a test server.")


def main():
    repos = os.path.dirname(ROOT)
    beside = [p for p in (os.path.join(repos, "server"), os.path.join(repos, "legacy-connected")) if os.path.isdir(p)]
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("--game", default=os.path.join(ROOT, "out", "build", "win-amd64-vk-opt", "release"))
    a.add_argument("--seed", default=os.path.join(os.path.dirname(repos), "data", "shader_seed"))
    a.add_argument("--dev", action="store_true")
    a.add_argument("--server", default=beside[0] if beside else "")
    a.add_argument("--out", default=os.path.join(ROOT, "out", "dist"))
    a = a.parse_args()
    if not os.path.isfile(os.path.join(a.game, "nhllegacy.exe")):
        sys.exit(f"No built game in {a.game}")
    check_kind(os.path.join(a.game, "nhllegacy.exe"), a.dev)
    if not all(os.path.isfile(os.path.join(a.seed, n)) for n in SEED):
        sys.exit("--seed must name the folder with " + ", ".join(SEED))
    check_tools(a.server)

    say("Building the launcher")
    build("lc-launcher\\app", "out\\launcher", "Launcher")
    program = os.path.join(ROOT, "out", "program")
    game = os.path.join(program, "xbox")
    os.makedirs(game, exist_ok=True)
    say("Building the connection helper")
    run("go", "build", "-trimpath", "-ldflags=-s -w", "-o", os.path.join(program, "lcconnect.exe"), "./cmd/lcconnect", cwd=os.path.abspath(a.server),
        env=os.environ | {"CGO_ENABLED": "0", "GOOS": "windows", "GOARCH": "amd64"})
    get_parts(program)
    shutil.copy2(NEWS, program)
    seed = os.path.join(game, "shader_seed")
    shutil.rmtree(seed, ignore_errors=True)
    os.makedirs(seed)
    for n in SEED:
        shutil.copy2(os.path.join(a.seed, n), seed)
    for n in ("nhllegacy.exe", "rexruntime.dll", "amd_fidelityfx_vk.dll"):
        shutil.copy2(os.path.join(a.game, n), game)
    # Microsoft's runtime beside the game: the three files the other parts bring, and a fourth from this computer.
    for n in ("msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll"):
        shutil.copy2(os.path.join(program, n), game)
    shutil.copy2(os.path.join(os.environ["SystemRoot"], "System32", "msvcp140_atomic_wait.dll"), game)

    say("Packing")
    os.makedirs(a.out, exist_ok=True)
    from pack_launcher import pack
    number, out = version(), os.path.join(os.path.abspath(a.out), "NHL Legacy 360.exe")
    pack(os.path.join(ROOT, "out", "launcher", "Launcher.exe"), program, out, number)
    say(f"Done: {out}, version {number}, {os.path.getsize(out) / 1e6:.0f} MB")


if __name__ == "__main__":
    main()
