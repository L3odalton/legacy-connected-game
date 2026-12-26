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

# FFmpeg as BtbN builds it, the LGPL kind: https://github.com/BtbN/FFmpeg-Builds
FFMPEG = "ffmpeg-n8.1.3-27-g8dca1586f4-win64-lgpl-8.1"
FFMPEG_URL = f"https://github.com/BtbN/FFmpeg-Builds/releases/download/autobuild-2026-10-31-12-59/{FFMPEG}.zip"
FFMPEG_SHA256 = "d4c2a42673917b4a97104a3e9f082729a9730796b98664e37c0b7eba6c6c613d"
RUNTIME = ("msvcp140.dll", "msvcp140_atomic_wait.dll", "vcruntime140.dll", "vcruntime140_1.dll")
LICENSES = {
    "Archivo-OFL.txt": "lc-launcher/third_party/fonts/OFL-Archivo.txt",
    "BigShouldersDisplay-OFL.txt": "lc-launcher/third_party/fonts/OFL-BigShouldersDisplay.txt",
    "SDL3-zlib.txt": "out/launcher/_deps/sdl3-src/LICENSE.txt",
    "dear-imgui-MIT.txt": "lc-launcher/third_party/imgui/LICENSE.txt",
    "ealayer3-BSD.txt": "lc-launcher/third_party/ealayer3/LICENSE",
    "miniz-MIT.txt": "lc-launcher/third_party/miniz/LICENSE",
    "nhl-legacy-native-MIT.txt": "lc-launcher/LICENSE",
}
SEED = ("454109EC.xsh", "454109EC.fbo.vk.xpso", "454109EC.fbo.vk.xrtp")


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


def vcvars():
    with open(os.path.join(ROOT, "lc-launcher", "tools", "devenv.cmd")) as f:
        return f.read().split('call "', 1)[1].split('"', 1)[0]


def runtime_folder():
    """Microsoft's runtime as the Build Tools bring it for shipping, "" when it is not there."""
    vc = os.path.dirname(os.path.dirname(os.path.dirname(vcvars())))
    found = [d for d in glob.glob(os.path.join(vc, "Redist", "MSVC", "*", "x64", "Microsoft.VC143.CRT"))
             if all(os.path.isfile(os.path.join(d, n)) for n in RUNTIME)]
    return max(found, key=lambda d: [int(n) for n in re.findall(r"\d+", d.split("MSVC", 1)[1])], default="")


def check_tools(server):
    missing = []
    if sys.version_info < (3, 11):
        missing.append("Python 3.11 or newer")
    if not os.path.isfile(vcvars()) or not runtime_folder():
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


def get_ffmpeg(program):
    file = os.path.join(ROOT, "toolchain", FFMPEG + ".zip")
    if sha256(file) != FFMPEG_SHA256:
        say("Loading FFmpeg, 168 MB")
        os.makedirs(os.path.dirname(file), exist_ok=True)
        with urllib.request.urlopen(FFMPEG_URL) as r, open(file + ".part", "wb") as f:
            shutil.copyfileobj(r, f, 1 << 20)
        if sha256(file + ".part") != FFMPEG_SHA256:
            sys.exit("The download is damaged. Try again.")
        os.replace(file + ".part", file)
    os.makedirs(os.path.join(program, "ffmpeg"))
    with zipfile.ZipFile(file) as z:
        for name in ("bin/ffmpeg.exe", "LICENSE.txt"):
            with z.open(f"{FFMPEG}/{name}") as r, open(os.path.join(program, "ffmpeg", os.path.basename(name)), "wb") as f:
                shutil.copyfileobj(r, f)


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
    game, seed, licenses = os.path.join(program, "xbox"), os.path.join(program, "xbox", "shader_seed"), os.path.join(program, "licenses")
    shutil.rmtree(program, ignore_errors=True)
    os.makedirs(seed)
    os.makedirs(licenses)
    say("Building the connection helper")
    run("go", "build", "-trimpath", "-ldflags=-s -w", "-o", os.path.join(program, "lcconnect.exe"), "./cmd/lcconnect", cwd=os.path.abspath(a.server),
        env=os.environ | {"CGO_ENABLED": "0", "GOOS": "windows", "GOARCH": "amd64"})
    get_ffmpeg(program)
    for name, path in LICENSES.items():
        shutil.copy2(os.path.join(ROOT, path), os.path.join(licenses, name))
    shutil.copy2(os.path.join(program, "ffmpeg", "LICENSE.txt"), os.path.join(licenses, "ffmpeg-LGPL.txt"))
    shutil.copy2(NEWS, program)
    for n in SEED:
        shutil.copy2(os.path.join(a.seed, n), seed)
    for n in ("nhllegacy.exe", "rexruntime.dll", "amd_fidelityfx_vk.dll"):
        shutil.copy2(os.path.join(a.game, n), game)
    for n in RUNTIME:
        shutil.copy2(os.path.join(runtime_folder(), n), game)

    say("Packing")
    os.makedirs(a.out, exist_ok=True)
    from pack_launcher import pack
    number, out = version(), os.path.join(os.path.abspath(a.out), "NHL Legacy 360.exe")
    pack(os.path.join(ROOT, "out", "launcher", "Launcher.exe"), program, out, number)
    say(f"Done: {out}, version {number}, {os.path.getsize(out) / 1e6:.0f} MB")


if __name__ == "__main__":
    main()
