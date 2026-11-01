#!/usr/bin/env python3
"""
@file build.py
@brief One command to configure, build, test and install vkl on the PC or in Termux.

Examples:
    python build.py                      # Debug build (library + tests)
    python build.py --test               # build, then run ctest
    python build.py --type release       # optimized, no validation or logs
    python build.py --doctor             # what is missing, and how to install it
    python build.py --install ~/.local   # lib/libvkl.a + every header
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass
from enum import Enum
from pathlib import Path
from typing import Final

ROOT: Final[Path] = Path(__file__).resolve().parent
MIN_GCC: Final[int] = 14     # first GCC with <print> and enough C++23
MIN_CLANG: Final[int] = 18   # first clang whose libc++ has std::ranges::contains


class Platform(Enum):
    """Where the build runs; decides compiler, tests and package manager."""

    DESKTOP = "desktop"
    TERMUX = "termux"


class BuildType(Enum):
    """CMake build types. Debug and RelWithDebInfo keep validation and logs."""

    DEBUG = "Debug"
    REL_WITH_DEB_INFO = "RelWithDebInfo"
    RELEASE = "Release"


@dataclass(frozen=True)
class Options:
    """Command line, converted once into typed fields (argparse values are untyped)."""

    platform: Platform
    build_type: BuildType
    tests: bool
    bench: bool
    pch: bool
    unity: bool
    batch: str
    jobs: int
    cxx: str | None
    deps: Path | None
    clean: bool
    run_tests: bool
    run_bench: bool
    install: Path | None
    doctor: bool


@dataclass(frozen=True)
class Toolchain:
    """The compilers chosen for this build."""

    cc: str
    cxx: str


def detect_platform() -> Platform:
    """
    @brief Tells Termux from a desktop Linux.

    Termux sets TERMUX_VERSION, and its PREFIX lives under com.termux.
    Either one is enough; a desktop has neither.
    @return Platform.TERMUX inside Termux, Platform.DESKTOP otherwise.
    """
    in_termux: bool = "TERMUX_VERSION" in os.environ or "com.termux" in os.environ.get("PREFIX", "")
    return Platform.TERMUX if in_termux else Platform.DESKTOP


def parse_options(argv: list[str]) -> Options:
    """
    @brief Reads the command line into an Options value.

    Defaults follow the platform: Termux has no Wayland window, so the
    SDL3 + ImGui bench is off there unless asked for.
    @param argv Arguments without the program name.
    @return Fully typed options.
    """
    parser = argparse.ArgumentParser(description="Build vkl (libvkl.a) and its tests.")
    parser.add_argument("--type", choices=["debug", "relwithdebinfo", "release"], default="debug")
    parser.add_argument("--platform", choices=["auto", "desktop", "termux"], default="auto")
    parser.add_argument("--no-tests", action="store_true", help="library only")
    parser.add_argument("--no-bench", action="store_true", help="skip the SDL3 + ImGui bench")
    parser.add_argument("--bench", action="store_true", help="build the bench even in Termux")
    parser.add_argument("--no-pch", action="store_true")
    parser.add_argument("--no-unity", action="store_true", help="fastest rebuilds while editing")
    parser.add_argument("--batch", default="auto", help="API sources per unity file (auto, 0 or N)")
    parser.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 2)
    parser.add_argument("--cxx", help="C++ compiler to use (default: picked per platform)")
    parser.add_argument("--deps", type=Path, help="folder with local checkouts (default: ./deps if it exists)")
    parser.add_argument("--clean", action="store_true", help="delete the build folder first")
    parser.add_argument("--test", action="store_true", help="run ctest after building")
    parser.add_argument("--run", action="store_true", help="open the bench after building")
    parser.add_argument("--install", type=Path, metavar="PREFIX")
    parser.add_argument("--doctor", action="store_true", help="check tools and print install commands")
    args = parser.parse_args(argv)

    platform_arg: str = str(args.platform)
    platform: Platform = detect_platform() if platform_arg == "auto" else Platform(platform_arg)
    tests: bool = not bool(args.no_tests)
    # Bench: on with tests on the desktop, off in Termux; --bench / --no-bench override
    bench_default: bool = tests and platform is Platform.DESKTOP
    bench: bool = (bench_default or bool(args.bench)) and not bool(args.no_bench) and tests

    build_types: dict[str, BuildType] = {
        "debug": BuildType.DEBUG,
        "relwithdebinfo": BuildType.REL_WITH_DEB_INFO,
        "release": BuildType.RELEASE,
    }
    # deps/ next to build.py (gitignored) is used automatically when it exists
    local_deps: Path = ROOT / "deps"
    deps: Path | None = (Path(str(args.deps)).expanduser().resolve() if args.deps is not None
                         else local_deps if local_deps.is_dir() else None)
    install: Path | None = Path(str(args.install)).expanduser().resolve() if args.install is not None else None
    cxx: str | None = str(args.cxx) if args.cxx is not None else None

    return Options(
        platform=platform,
        build_type=build_types[str(args.type)],
        tests=tests,
        bench=bench,
        pch=not bool(args.no_pch),
        unity=not bool(args.no_unity),
        batch=str(args.batch),
        jobs=int(args.jobs),
        cxx=cxx,
        deps=deps,
        clean=bool(args.clean),
        run_tests=bool(args.test),
        run_bench=bool(args.run),
        install=install,
        doctor=bool(args.doctor),
    )


def compiler_major(compiler: str) -> int | None:
    """
    @brief Major version of a gcc/clang executable, or None if it isn't there.

    Parses the first "N.N" in `--version`, which both compilers print
    on their first line (e.g. "g++ (GCC) 14.2.1" or "clang version 20.1.2").
    @param compiler Executable name or path.
    @return The major version number.
    """
    if shutil.which(compiler) is None:
        return None
    first_line: str = subprocess.run([compiler, "--version"], capture_output=True, text=True).stdout.split("\n")[0]
    match = re.search(r"(\d+)\.\d+", first_line)
    return int(match.group(1)) if match is not None else None


def pick_toolchain(opts: Options) -> Toolchain:
    """
    @brief Chooses the compilers.

    Termux: its clang (with libc++, the only C++ library there).
    Desktop: the first GCC new enough for C++23, trying versioned names
    because some distros keep the newer GCC as g++-14 next to an older g++.
    @param opts Parsed options; opts.cxx wins when given.
    @return C and C++ compilers.
    """
    if opts.cxx is not None:
        cc: str = opts.cxx.replace("clang++", "clang").replace("g++", "gcc")
        return Toolchain(cc=cc, cxx=opts.cxx)
    if opts.platform is Platform.TERMUX:
        return Toolchain(cc="clang", cxx="clang++")

    for suffix in ("", "-15", "-14"):
        version: int | None = compiler_major(f"g++{suffix}")
        if version is not None and version >= MIN_GCC:
            return Toolchain(cc=f"gcc{suffix}", cxx=f"g++{suffix}")
    clang_version: int | None = compiler_major("clang++")
    if clang_version is not None and clang_version >= MIN_CLANG:
        return Toolchain(cc="clang", cxx="clang++")
    sys.exit(f"error: need g++ >= {MIN_GCC} or clang++ >= {MIN_CLANG} (run: python build.py --doctor)")


def build_dir(opts: Options) -> Path:
    """
    @brief One build folder per type and platform, so builds never overwrite each other.

    e.g. build/debug, build/release, build/termux-debug.
    @param opts Parsed options.
    @return The folder path (not created here).
    """
    prefix: str = "termux-" if opts.platform is Platform.TERMUX else ""
    return ROOT / "build" / f"{prefix}{opts.build_type.value.lower()}"


def run(cmd: list[str], env: dict[str, str] | None = None, cwd: Path | None = None) -> None:
    """
    @brief Runs one command, echoing it first, and stops the script if it fails.

    Echoing makes every step copy-pasteable when something goes wrong.
    @param cmd Command and arguments.
    @param env Full environment for the child, or None to inherit.
    @param cwd Working directory, or None for the current one.
    """
    print("+ " + " ".join(cmd), flush=True)
    result = subprocess.run(cmd, env=env, cwd=cwd)
    if result.returncode != 0:
        sys.exit(result.returncode)


def deps_overrides(deps: Path) -> list[str]:
    """
    @brief FetchContent overrides for local checkouts (offline builds).

    Folder names are the GitHub repository names; any that is missing
    is simply downloaded as usual.
    @param deps Folder holding the checkouts.
    @return -D flags for cmake.
    """
    folders: dict[str, str] = {
        "VULKAN_HEADERS": "Vulkan-Headers",
        "VMA": "VulkanMemoryAllocator",
        "VOLK": "volk",
        "STB": "stb",
        "IMGUI": "imgui",
        "SDL3": "SDL",
    }
    return [
        f"-DFETCHCONTENT_SOURCE_DIR_{name}={deps / folder}"
        for name, folder in folders.items()
        if (deps / folder).is_dir()
    ]


def configure_and_build(opts: Options, tools: Toolchain, folder: Path) -> None:
    """
    @brief cmake configure + build, with every vkl option spelled out.

    Ninja when installed (faster, parallel by default), Makefiles otherwise.
    All options are passed every time, so the cache never keeps a stale value
    (the unity batch once stayed at 0 that way).
    @param opts Parsed options.
    @param tools Chosen compilers.
    @param folder Build folder.
    """
    def on_off(flag: bool) -> str:
        return "ON" if flag else "OFF"

    generator: list[str] = ["-G", "Ninja"] if shutil.which("ninja") is not None else []
    configure: list[str] = [
        "cmake", "-S", str(ROOT), "-B", str(folder), *generator,
        f"-DCMAKE_BUILD_TYPE={opts.build_type.value}",
        f"-DCMAKE_C_COMPILER={tools.cc}",
        f"-DCMAKE_CXX_COMPILER={tools.cxx}",
        f"-DVKL_BUILD_TESTS={on_off(opts.tests)}",
        f"-DVKL_BUILD_BENCH={on_off(opts.bench)}",
        f"-DVKL_PCH={on_off(opts.pch)}",
        f"-DVKL_UNITY={on_off(opts.unity)}",
        f"-DVKL_UNITY_BATCH={opts.batch}",
    ]
    if opts.deps is not None:
        configure += deps_overrides(opts.deps)

    run(configure)
    run(["cmake", "--build", str(folder), "--parallel", str(opts.jobs)])


def run_tests(opts: Options, folder: Path) -> None:
    """
    @brief Runs ctest; the bench test only where a Wayland display exists.

    Without WAYLAND_DISPLAY (Termux, SSH, CI) the "display" label is skipped
    instead of failing for a reason that has nothing to do with vkl.
    @param opts Parsed options.
    @param folder Build folder.
    """
    cmd: list[str] = ["ctest", "--test-dir", str(folder), "--output-on-failure"]
    if not opts.bench or "WAYLAND_DISPLAY" not in os.environ:
        cmd += ["-LE", "display"]
    run(cmd)


def doctor(opts: Options) -> None:
    """
    @brief Checks what the build needs and prints the install command for this system.

    Termux uses pkg; on the desktop the distro family comes from /etc/os-release
    (CachyOS reports ID_LIKE=arch, Fedora ID=fedora).
    @param opts Parsed options (platform).
    """
    tools: dict[str, bool] = {name: shutil.which(name) is not None for name in ("cmake", "ninja", "git")}
    # Best GCC among the versioned names, same search as pick_toolchain
    gcc_versions: list[int] = [v for v in (compiler_major(f"g++{s}") for s in ("", "-15", "-14")) if v is not None]
    gcc: int | None = max(gcc_versions) if gcc_versions else None
    clang: int | None = compiler_major("clang++")
    print(f"platform: {opts.platform.value}")
    for name, found in tools.items():
        print(f"  {name:6} {'ok' if found else 'MISSING'}")
    print(f"  g++    {gcc if gcc is not None else 'missing'} (need >= {MIN_GCC} on the desktop)")
    print(f"  clang  {clang if clang is not None else 'missing'} (need >= {MIN_CLANG} in Termux)")

    layer_dirs: list[Path] = [Path("/usr/share/vulkan/explicit_layer.d"),
                              Path(os.environ.get("PREFIX", "/usr")) / "share/vulkan/explicit_layer.d"]
    has_layer: bool = any((d / "VkLayer_khronos_validation.json").is_file() for d in layer_dirs)
    print(f"  validation layer {'ok' if has_layer else 'missing (vkl runs, but checks nothing)'}")

    print("\ninstall everything with:")
    if opts.platform is Platform.TERMUX:
        print("  pkg install clang cmake ninja git python vulkan-headers vulkan-validation-layers")
        return
    os_release: str = Path("/etc/os-release").read_text() if Path("/etc/os-release").is_file() else ""
    family: str = "arch" if re.search(r"^(ID|ID_LIKE)=.*arch", os_release, re.M) else (
        "fedora" if re.search(r"^ID=.*fedora", os_release, re.M) else "debian")
    commands: dict[str, str] = {
        "fedora": "sudo dnf install -y gcc-c++ cmake ninja-build git wayland-devel wayland-protocols-devel "
                  "libxkbcommon-devel libdecor-devel mesa-libEGL-devel vulkan-loader vulkan-validation-layers",
        "arch": "sudo pacman -S --needed gcc cmake ninja git wayland wayland-protocols libxkbcommon libdecor "
                "vulkan-icd-loader vulkan-validation-layers",
        "debian": "sudo apt install g++-14 cmake ninja-build git libwayland-dev wayland-protocols "
                  "libxkbcommon-dev libdecor-0-dev libegl-dev libvulkan1 vulkan-validationlayers",
    }
    print(f"  {commands[family]}")


def main() -> None:
    """
    @brief Entry point: doctor, or clean -> configure -> build -> test -> install -> run.

    Each step only happens when asked; configure + build always do.
    The bench runs from build/<type>/bin, where test.png is copied.
    """
    opts: Options = parse_options(sys.argv[1:])
    if opts.doctor:
        doctor(opts)
        return

    folder: Path = build_dir(opts)
    if opts.clean and folder.exists():
        shutil.rmtree(folder)

    tools: Toolchain = pick_toolchain(opts)
    print(f"vkl: {opts.platform.value}, {opts.build_type.value}, {tools.cxx}, bench={'on' if opts.bench else 'off'}")
    configure_and_build(opts, tools, folder)

    if opts.run_tests and opts.tests:
        run_tests(opts, folder)
    if opts.install is not None:
        run(["cmake", "--install", str(folder), "--prefix", str(opts.install)])
    if opts.run_bench and opts.bench:
        run([str(folder / "bin" / "vkl_bench")], cwd=folder / "bin")

    print(f"\ndone: {folder / 'lib' / 'libvkl.a'}")


if __name__ == "__main__":
    main()
