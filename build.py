#!/usr/bin/env python3
"""
@file build.py
@brief One command to configure, build, test and install vkl on the PC or in Termux.

Examples:
    python build.py                      # Debug build (library + tests)
    python build.py --test               # build, then run ctest
    python build.py --type release       # optimized, no validation or logs
    python build.py --doctor             # what is missing, and how to install it
    python build.py --configure          # configure + compile_commands.json, no build (setup.py)
    python build.py --install ~/.local   # lib/libvkl.a + every header
    python build.py --emit ast,ir,asm    # per-source AST (vkl decls), LLVM IR and assembly
    python build.py --tidy               # clang-tidy over src/ and tests/ (.clang-tidy)
    python build.py --gcc                # GCC instead of the default clang
    python build.py --mingw --test       # Windows .exe from Linux (MinGW-w64), tests run in wine
    python build.py --meta               # regenerate include/vkl/meta_generated.hpp from the AST
    python build.py --pbr                # recompile shaders/pbr/*.slang into src/pbr/shaders_*.cpp (slangc)
    python build.py --setup-vcpkg        # clone + bootstrap vcpkg
    python build.py --reflect            # + the reflect-cpp example, from vcpkg
    python build.py --qml <Qt folder>    # + libvkqt.a (the vkl inside Qt) and the rock cube on GLES and on Vulkan

Each build leaves its .a files in libs/<build>/, e.g. libs/clang-debug/ (the user,
2026-12-22: "Faz ele deixar o resultado em uma pasta libs").

Every configure exports compile_commands.json and links it at the repo root,
so clangd and clang-tidy see the exact flags of the last build.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
from dataclasses import dataclass
from enum import Enum
from functools import cache
from pathlib import Path
from typing import Final

ROOT: Final[Path] = Path(__file__).resolve().parent
MIN_GCC: Final[int] = 14     # first GCC with <print> and enough C++23
MIN_CLANG: Final[int] = 18   # first clang whose libc++ has std::ranges::contains
TERMUX_HOME: Final[Path] = Path("/data/data/com.termux/files/home")
# Termux's clang targets API 24, whose headers hide what the phone's own libc has
# (pthread_getname_np is API 26): build for the phone's Android 16 (the user,
# 2026-12-22: "configura para o Android 36, que é o que eu tenho aqui")
TERMUX_TARGET: Final[str] = "--target=aarch64-unknown-linux-android36"
CLANGS: Final[tuple[str, ...]] = tuple(f"-{major}" for major in range(30, MIN_CLANG - 1, -1))  # newest first
# What SDL3 needs to open the bench's Wayland window; without it SDL stops the whole configure
BENCH_LIBS: Final[tuple[str, ...]] = ("wayland-client", "wayland-cursor", "wayland-egl", "xkbcommon", "egl")
EMIT_KINDS: Final[frozenset[str]] = frozenset({"ast", "ir", "asm"})
VCPKG_DEFAULT: Final[Path] = Path.home() / ".local" / "share" / "vcpkg"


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
    configure_only: bool
    gcc: bool
    mingw: bool
    emit: frozenset[str]
    tidy: bool
    meta: str | None
    pbr: bool   # recompile pbr's shaders into the library's sources
    vcpkg: Path | None
    setup_vcpkg: Path | None
    reflect: bool   # the reflect-cpp example (VKL_REFLECT), from vcpkg
    ktx: bool   # KTX2 textures (VKL_KTX): the libktx from vcpkg.json's ktx feature
    qml: Path | None   # vkqt and the Qt Quick examples (VKL_VKQT, VKL_BUILD_QML): Qt's folder, or "." for the system's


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


def missing_bench_libs() -> list[str]:
    """
    @brief The development packages the bench needs and this machine lacks.
    @return pkg-config names; all of them without pkg-config.
    """
    if shutil.which("pkg-config") is None:
        return list(BENCH_LIBS)
    return [lib for lib in BENCH_LIBS
            if subprocess.run(["pkg-config", "--exists", lib], check=False).returncode != 0]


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
    parser.add_argument("--bench", action="store_true", help="build the bench even where it is off by default")
    parser.add_argument("--no-pch", action="store_true")
    parser.add_argument("--no-unity", action="store_true", help="fastest rebuilds while editing")
    parser.add_argument("--batch", default="auto", help="API sources per unity file (auto, 0 or N)")
    # On the phone more jobs than this end with Android killing Termux for memory
    parser.add_argument("-j", "--jobs", type=int,
                        default=3 if detect_platform() is Platform.TERMUX else os.cpu_count() or 2)
    parser.add_argument("--cxx", help="C++ compiler to use (default: picked per platform)")
    parser.add_argument("--deps", type=Path, help="folder with local checkouts (default: ./deps if it exists)")
    parser.add_argument("--clean", action="store_true", help="delete the build folder first")
    parser.add_argument("--test", action="store_true", help="run ctest after building")
    parser.add_argument("--run", action="store_true", help="open the bench after building")
    parser.add_argument("--install", type=Path, metavar="PREFIX")
    parser.add_argument("--doctor", action="store_true", help="check tools and print install commands")
    parser.add_argument("--configure", action="store_true",
                        help="configure and link compile_commands.json for clangd; no build (setup.py)")
    parser.add_argument("--gcc", action="store_true", help="GCC instead of clang (desktop)")
    parser.add_argument("--mingw", action="store_true",
                        help="cross-compile for Windows (cmake/mingw64.cmake); --test runs it in wine")
    parser.add_argument("--emit", default="", help="comma list of ast, ir, asm (clang only; turns unity off)")
    parser.add_argument("--meta", action="store_true", help="regenerate vkl/meta_generated.hpp (clang AST)")
    parser.add_argument("--meta-check", action="store_true", help="fail if meta_generated.hpp is stale")
    parser.add_argument("--pbr", action="store_true",
                        help="recompile shaders/pbr/*.slang into src/pbr/shaders_*.cpp (needs slangc on the PATH)")
    parser.add_argument("--tidy", action="store_true", help="run clang-tidy (configures build/tidy without PCH)")
    parser.add_argument("--reflect", action="store_true",
                        help="the reflect-cpp introspection example (VKL_REFLECT); needs vcpkg")
    parser.add_argument("--qml", nargs="?", const=Path(), type=Path, metavar="QT",
                        help="libvkqt.a and the Qt Quick examples, a cube on GLES and on Vulkan (VKL_VKQT, VKL_BUILD_QML); "
                             "QT: Qt's folder (/opt/Qt/6.12.1/gcc_64), default: the system's Qt 6")
    parser.add_argument("--ktx", action="store_true",
                        help="KTX2 textures (VKL_KTX): vkg::Texture::from_ktx2, TextureFactory::from_ktx2; needs vcpkg")
    parser.add_argument("--vcpkg", type=Path, help="vcpkg root (default: $VCPKG_ROOT, then ~/.local/share/vcpkg)")
    parser.add_argument("--setup-vcpkg", nargs="?", const=VCPKG_DEFAULT, type=Path, metavar="DIR",
                        help="clone + bootstrap vcpkg into DIR (default ~/.local/share/vcpkg)")
    args = parser.parse_args(argv)

    emit: frozenset[str] = frozenset(k for k in str(args.emit).split(",") if k)
    if not emit <= EMIT_KINDS:
        parser.error(f"--emit takes {', '.join(sorted(EMIT_KINDS))}")

    mingw: bool = bool(args.mingw)
    if mingw and (emit or args.tidy or args.meta or args.meta_check):
        parser.error("--mingw builds and tests only (--emit, --tidy and --meta need the host clang)")

    platform_arg: str = str(args.platform)
    platform: Platform = detect_platform() if platform_arg == "auto" else Platform(platform_arg)
    tests: bool = not bool(args.no_tests)
    # Bench: on with tests on a desktop that can build its window; --bench / --no-bench override
    bench: bool = tests and not mingw and not bool(args.no_bench)
    if bench and not bool(args.bench):
        lacks: list[str] = missing_bench_libs() if platform is Platform.DESKTOP else []
        bench = platform is Platform.DESKTOP and not lacks
        if lacks:
            print(f"bench off: needs {', '.join(lacks)} (--doctor says how to install; --bench forces it)")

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

    # vcpkg only when something asked for comes from it: having one around used to turn reflect-cpp on
    # by itself, with its ports to compile (and, in Termux, a triplet that needs the NDK).
    # Explicit path, then $VCPKG_ROOT, then the default install place; only if it's really there
    candidates: list[Path] = [Path(str(args.vcpkg)).expanduser()] if args.vcpkg is not None else []
    if "VCPKG_ROOT" in os.environ:
        candidates.append(Path(os.environ["VCPKG_ROOT"]))
    candidates.append(VCPKG_DEFAULT)
    # Not for --mingw: vcpkg.json's reflect-cpp would need a Windows triplet
    wants_vcpkg: bool = bool(args.reflect) or bool(args.ktx)
    vcpkg: Path | None = None if mingw or not wants_vcpkg else next((c.resolve() for c in candidates if (c / "vcpkg").is_file()), None)
    setup: Path | None = Path(str(args.setup_vcpkg)).expanduser().resolve() if args.setup_vcpkg is not None else None
    if mingw and wants_vcpkg:
        parser.error("--reflect and --ktx have no Windows build")
    if wants_vcpkg and vcpkg is None and setup is None:
        parser.error("--reflect and --ktx need vcpkg (their libraries are vcpkg.json's features): --setup-vcpkg first")

    return Options(
        platform=platform,
        build_type=build_types[str(args.type)],
        tests=tests,
        bench=bench,
        pch=not bool(args.no_pch),
        unity=not bool(args.no_unity) and not emit,   # one output per .cpp, not per unity batch
        batch=str(args.batch),
        jobs=int(args.jobs),
        cxx=cxx,
        deps=deps,
        clean=bool(args.clean),
        run_tests=bool(args.test),
        run_bench=bool(args.run),
        install=install,
        doctor=bool(args.doctor),
        configure_only=bool(args.configure),
        gcc=bool(args.gcc),
        mingw=mingw,
        emit=emit,
        tidy=bool(args.tidy),
        meta="check" if bool(args.meta_check) else ("write" if bool(args.meta) else None),
        pbr=bool(args.pbr),
        vcpkg=setup if setup is not None and wants_vcpkg else vcpkg,
        setup_vcpkg=setup,
        reflect=bool(args.reflect),
        ktx=bool(args.ktx),
        qml=args.qml,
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
    Desktop: the newest clang >= 18 (AST/IR dumps, clang-tidy and clangd all
    speak its language), trying versioned names first; GCC with --gcc or when
    no clang is new enough.
    @param opts Parsed options; opts.cxx wins when given.
    @return C and C++ compilers.
    """
    if opts.mingw:
        # Posix threads (std::jthread, std::mutex): "-posix" on Debian/Ubuntu, the only flavor elsewhere.
        # Only for the log line: cmake/mingw64.cmake picks the compiler with the same search
        posix: bool = shutil.which("x86_64-w64-mingw32-g++-posix") is not None
        suffix: str = "-posix" if posix else ""
        return Toolchain(cc=f"x86_64-w64-mingw32-gcc{suffix}", cxx=f"x86_64-w64-mingw32-g++{suffix}")
    if opts.cxx is not None:
        cc: str = opts.cxx.replace("clang++", "clang").replace("g++", "gcc")
        return Toolchain(cc=cc, cxx=opts.cxx)
    if opts.platform is Platform.TERMUX:
        # The phone's own LLVM (~/llvm-23, the newest), as owl-stl's build.py: the plain clang++
        # is Termux's 21 (the user, 2026-12-22: "Pro vkl ele voutou pro clang21")
        own: list[tuple[int, Path]] = [(int(named[1]), cxx.parent) for cxx in TERMUX_HOME.glob("llvm-*/bin/clang++")
                                       if (named := re.fullmatch(r"llvm-(\d+)", cxx.parent.parent.name))]
        if own:
            llvm: Path = max(own)[1]
            return Toolchain(cc=str(llvm / "clang"), cxx=str(llvm / "clang++"))
        return Toolchain(cc="clang", cxx="clang++")

    def find_clang() -> Toolchain | None:
        # The newest, plain "clang++" included: on Fedora it is the newest one
        found: list[tuple[int, str]] = [(version, suffix) for suffix in ("", *CLANGS)
                                        if (version := compiler_major(f"clang++{suffix}")) is not None]
        version, suffix = max(found, key=lambda pair: pair[0], default=(0, ""))
        return Toolchain(cc=f"clang{suffix}", cxx=f"clang++{suffix}") if version >= MIN_CLANG else None

    def find_gcc() -> Toolchain | None:
        for suffix in ("", "-15", "-14"):
            version: int | None = compiler_major(f"g++{suffix}")
            if version is not None and version >= MIN_GCC:
                return Toolchain(cc=f"gcc{suffix}", cxx=f"g++{suffix}")
        return None

    order = (find_gcc, find_clang) if opts.gcc else (find_clang, find_gcc)
    for find in order:
        found: Toolchain | None = find()
        if found is not None:
            return found
    sys.exit(f"error: need g++ >= {MIN_GCC} or clang++ >= {MIN_CLANG} (run: python build.py --doctor)")


def check_print(tools: Toolchain) -> None:
    """
    @brief Stops with the reason when the compiler has no <print>.

    clang uses the system's libstdc++: a new clang over GCC 13's library
    fails deep in the build with "'print' file not found".
    @param tools Chosen compilers.
    """
    probe = subprocess.run([tools.cxx, "-std=c++23", "-E", "-x", "c++", "-"], input="#include <print>\n",
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, text=True, check=False)
    if probe.returncode != 0:
        sys.exit(f"error: {tools.cxx} finds no <print>: install libstdc++ 14 or newer (g++-14), or libc++")


def build_dir(opts: Options) -> Path:
    """
    @brief One build folder per type and platform, so builds never overwrite each other.

    e.g. build/clang-debug, build/gcc-release, build/clang-debug-vcpkg,
    build/termux-debug. The compiler is in the name because CMake can't
    switch compilers in place.
    @param opts Parsed options.
    @return The folder path (not created here).
    """
    if opts.platform is Platform.TERMUX:
        prefix: str = "termux-"
    elif opts.mingw:
        prefix = "mingw-"
    else:
        prefix = "gcc-" if opts.gcc else "clang-"
    # A toolchain file only applies on a folder's first configure: vcpkg builds get their own
    suffix: str = "-vcpkg" if opts.vcpkg is not None else ""
    return ROOT / "build" / f"{prefix}{opts.build_type.value.lower()}{suffix}"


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
        "OWLSTL": "owl-stl",
        "SPIRV_HEADERS": "SPIRV-Headers",
        "SPIRV_TOOLS": "SPIRV-Tools",
        "SPIRV_REFLECT": "SPIRV-Reflect",
        "SPIRV_CROSS": "SPIRV-Cross",
        "IMGUI": "imgui",
        "SDL3": "SDL",
    }
    return [
        f"-DFETCHCONTENT_SOURCE_DIR_{name}={deps / folder}"
        for name, folder in folders.items()
        if (deps / folder).is_dir()
    ]


def configure_args(opts: Options, tools: Toolchain, folder: Path, pch: bool, unity: bool) -> list[str]:
    """
    @brief The full cmake configure command, every vkl option spelled out.

    compile_commands.json is always exported (clangd, clang-tidy, --emit).
    With vcpkg, its toolchain installs vcpkg.json's packages (reflect-cpp)
    into one shared folder, so build directories don't rebuild them.
    @param opts Parsed options.
    @param tools Chosen compilers.
    @param folder Build folder.
    @param pch, unity Overrides (tidy needs both off).
    @return The command line.
    """
    def on_off(flag: bool) -> str:
        return "ON" if flag else "OFF"

    generator: list[str] = ["-G", "Ninja"] if shutil.which("ninja") is not None else []
    args: list[str] = [
        "cmake", "-S", str(ROOT), "-B", str(folder), *generator,
        f"-DCMAKE_BUILD_TYPE={opts.build_type.value}",
        # The MinGW toolchain file names its own compilers (and sysroot, and wine)
        *([f"-DCMAKE_TOOLCHAIN_FILE={ROOT / 'cmake' / 'mingw64.cmake'}"] if opts.mingw
          else [f"-DCMAKE_C_COMPILER={tools.cc}", f"-DCMAKE_CXX_COMPILER={tools.cxx}"]),
        *([f"-DCMAKE_C_FLAGS={TERMUX_TARGET}", f"-DCMAKE_CXX_FLAGS={TERMUX_TARGET}"]
          if opts.platform is Platform.TERMUX else []),
        "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
        f"-DVKL_BUILD_TESTS={on_off(opts.tests)}",
        f"-DVKL_BUILD_BENCH={on_off(opts.bench)}",
        f"-DVKL_PCH={on_off(pch)}",
        f"-DVKL_UNITY={on_off(unity)}",
        f"-DVKL_UNITY_BATCH={opts.batch}",
        f"-DVKL_REFLECT={on_off(opts.reflect)}",
        f"-DVKL_KTX={on_off(opts.ktx)}",
        f"-DVKL_VKQT={on_off(opts.qml is not None)}",
        f"-DVKL_BUILD_QML={on_off(opts.qml is not None and opts.tests)}",
        *([f"-DCMAKE_PREFIX_PATH={opts.qml.resolve()}"] if opts.qml not in (None, Path()) else []),
    ]
    if opts.vcpkg is not None:
        args += [
            f"-DCMAKE_TOOLCHAIN_FILE={opts.vcpkg / 'scripts' / 'buildsystems' / 'vcpkg.cmake'}",
            f"-DVCPKG_INSTALLED_DIR={opts.vcpkg / 'installed-vkl'}",
        ]
        # Only the features asked for (vcpkg.json's default is reflect)
        features: list[str] = [name for name, on in (("reflect", opts.reflect), ("ktx", opts.ktx)) if on]
        args += ["-DVCPKG_MANIFEST_NO_DEFAULT_FEATURES=ON", f"-DVCPKG_MANIFEST_FEATURES={';'.join(features)}"]
        # vcpkg's toolchain ignores this variable; in Termux it names the triplet that works there
        if triplet := os.environ.get("VCPKG_DEFAULT_TRIPLET"):
            args.append(f"-DVCPKG_TARGET_TRIPLET={triplet}")
    if opts.deps is not None:
        args += deps_overrides(opts.deps)
    return args


def start_over_if_stale(opts: Options, tools: Toolchain, folder: Path) -> None:
    """
    @brief Empties a build folder made by another compiler.

    Another path (clang++-18 -> clang++-23) makes CMake throw its cache away
    halfway and forget every -D of the command line. The same path updated is
    no better: ninja goes on with the old one's precompiled header, which the
    new one refuses. A folder with no stamp is from before this check. In Termux
    the target counts too: CMake keeps what its checks found for another API.
    @param opts Parsed options (platform).
    @param tools Chosen compilers.
    @param folder Build folder.
    """
    # -v also names the GCC whose libstdc++ clang uses
    key: str = tools.cxx + "\n" + subprocess.run([tools.cxx, "-v"], capture_output=True, text=True, check=False).stderr
    if opts.platform is Platform.TERMUX:
        key += TERMUX_TARGET
    stamp: Path = folder / "build-py-compiler.txt"
    made_by: str = stamp.read_text() if stamp.is_file() else ""
    if (folder / "CMakeCache.txt").is_file() and made_by != key:
        print(f"the compiler changed: {folder} starts over")
        shutil.rmtree(folder)
    folder.mkdir(parents=True, exist_ok=True)
    stamp.write_text(key)


def collect_libs(folder: Path) -> Path:
    """
    @brief Copies this build's vkl libraries to libs/<build folder's name>/.
    @param folder Build folder; its lib/ holds the archives.
    @return Where they are now.
    """
    libs: Path = ROOT / "libs" / folder.name
    libs.mkdir(parents=True, exist_ok=True)
    print(f"\n{libs}")
    # libowl.a is what all of them link with, the last three what libvkc.a does
    for name in ("libowl.a", "libvkl.a", "libvkg.a", "libglesk.a", "libvkqt.a", "libvkc.a", "libSPIRV-Tools.a",
                 "libspirv-cross-glsl.a", "libspirv-cross-core.a"):
        built: Path = folder / "lib" / name
        if built.is_file():
            shutil.copy2(built, libs / name)
            print(f"  {name:24} {built.stat().st_size / 1000:8.0f} KB")
        else:   # turned off since: an old copy would pass for this build's
            (libs / name).unlink(missing_ok=True)
    return libs


def link_compile_commands(folder: Path) -> None:
    """
    @brief Points ROOT/compile_commands.json at this build's database.

    clangd looks for it at the project root; a symlink follows whichever
    build ran last without copying anything.
    @param folder Build folder holding the real file.
    """
    target: Path = folder / "compile_commands.json"
    link: Path = ROOT / "compile_commands.json"
    if not target.is_file():
        return
    if link.is_symlink() or link.exists():
        link.unlink()
    link.symlink_to(target.relative_to(ROOT))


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
    run(configure_args(opts, tools, folder, opts.pch, opts.unity))
    if not opts.mingw:   # clangd keeps the host build's flags; MinGW's headers would confuse it
        link_compile_commands(folder)
    run(["cmake", "--build", str(folder), "--parallel", str(opts.jobs)])


def vulkan_headers_dir(folder: Path) -> Path:
    """
    @brief The Vulkan-Headers checkout this build uses (it holds registry/vk.xml).

    Taken from the -isystem path in compile_commands.json, so it is whichever
    copy FetchContent picked: ./deps, --deps or the download in _deps.
    @param folder Configured build folder.
    @return Vulkan-Headers root.
    """
    text: str = (folder / "compile_commands.json").read_text()
    match = re.search(r"-isystem (\S+)/include\b", text)
    while match is not None:
        root: Path = Path(match.group(1))
        if (root / "registry" / "vk.xml").is_file():
            return root
        match = re.search(r"-isystem (\S+)/include\b", text[match.end():])
    sys.exit("error: Vulkan-Headers (registry/vk.xml) not found in compile_commands.json")


def own_entries(folder: Path) -> list[dict[str, str]]:
    """
    @brief compile_commands.json entries for vkl's own C++ (src/ and tests/), not deps.
    @param folder Build folder with the database.
    @return Entries with "file", "directory" and "command".
    """
    entries: list[dict[str, str]] = json.loads((folder / "compile_commands.json").read_text())
    roots: tuple[str, ...] = (str(ROOT / "src"), str(ROOT / "tests"))
    return [e for e in entries if e["file"].startswith(roots) and e["file"].endswith(".cpp")]


def emit(opts: Options, tools: Toolchain, folder: Path) -> None:
    """
    @brief Re-runs each own source's exact compile command to dump AST, IR or assembly.

    Starting from compile_commands.json keeps every flag (defines, includes,
    PCH, -std) identical to the real build; only the output part changes:
      ast -> -fsyntax-only -ast-dump, filtered to declarations named *vkl*
             (a whole TU with the standard library is hundreds of MB);
      ir  -> -S -emit-llvm (.ll, readable LLVM IR);
      asm -> -S -masm=intel (.s).
    Results go to <build>/emit/<file>.{ast.txt,ll,s}.
    @param opts Parsed options (emit kinds).
    @param tools Must be clang: GCC has no AST dump nor LLVM IR.
    @param folder Build folder.
    """
    if "clang" not in tools.cxx:
        sys.exit("error: --emit needs clang (drop --gcc)")
    out_dir: Path = folder / "emit"
    out_dir.mkdir(exist_ok=True)

    for entry in own_entries(folder):
        args: list[str] = shlex.split(entry["command"])
        # Drop "-o <object>" and "-c": each kind adds its own output mode
        cleaned: list[str] = []
        skip_next: bool = False
        for arg in args:
            if skip_next:
                skip_next = False
                continue
            if arg == "-o":
                skip_next = True
                continue
            if arg != "-c":
                cleaned.append(arg)
        # Readable output: no debug metadata (it triples IR and assembly) and no
        # .cfi unwind directives in the assembly; the code itself is unchanged
        cleaned += ["-g0", "-fno-asynchronous-unwind-tables"]
        stem: str = Path(entry["file"]).relative_to(ROOT).as_posix().replace("/", "_")

        if "ast" in opts.emit:
            ast_file: Path = out_dir / f"{stem}.ast.txt"
            with ast_file.open("w") as sink:
                subprocess.run([*cleaned, "-fsyntax-only", "-Xclang", "-ast-dump", "-Xclang", "-ast-dump-filter=vkl",
                                "-fno-color-diagnostics"], cwd=entry["directory"], stdout=sink, check=False)
        if "ir" in opts.emit:
            subprocess.run([*cleaned, "-S", "-emit-llvm", "-o", str(out_dir / f"{stem}.ll")],
                           cwd=entry["directory"], check=False)
        if "asm" in opts.emit:
            subprocess.run([*cleaned, "-S", "-masm=intel", "-o", str(out_dir / f"{stem}.s")],
                           cwd=entry["directory"], check=False)
        print(f"  emit {stem}")
    print(f"emit: {out_dir}")


def tidy(opts: Options, tools: Toolchain) -> None:
    """
    @brief clang-tidy over vkl's own sources, with .clang-tidy at the root.

    Uses its own configure (build/tidy): no PCH, because a .pch written by
    one clang version can't be read by another clang-tidy; no unity, so each
    finding points at its real file. Configure only: nothing is compiled.
    The report goes to build/tidy/tidy.txt.
    @param opts Parsed options.
    @param tools Chosen compilers.
    """
    tidy_bin: str | None = next((t for t in ("clang-tidy-23", "clang-tidy-22", "clang-tidy-21", "clang-tidy-20",
                                             "clang-tidy-19", "clang-tidy-18", "clang-tidy") if shutil.which(t) is not None), None)
    if tidy_bin is None:
        sys.exit("error: clang-tidy not found")
    folder: Path = ROOT / "build" / "tidy"
    run(configure_args(opts, tools, folder, pch=False, unity=False))

    files: list[str] = [e["file"] for e in own_entries(folder)]
    report: Path = folder / "tidy.txt"
    print(f"+ {tidy_bin} -p {folder} <{len(files)} files> > {report}", flush=True)
    with report.open("w") as sink:
        subprocess.run([tidy_bin, "-p", str(folder), "--quiet", *files], stdout=sink, stderr=subprocess.DEVNULL,
                       check=False)

    # One line per finding: "file:line:col: warning: text [check-name]"
    findings: list[str] = [ln for ln in report.read_text().splitlines() if re.search(r": (warning|error): ", ln)]
    per_check: dict[str, int] = {}
    for line in findings:
        match = re.search(r"\[([\w.,-]+)\]$", line)
        key: str = match.group(1) if match is not None else "?"
        per_check[key] = per_check.get(key, 0) + 1
    for check, count in sorted(per_check.items(), key=lambda kv: -kv[1]):
        print(f"  {count:4}  {check}")
    print(f"tidy: {len(findings)} finding(s), details in {report}")


def setup_vcpkg(target: Path) -> None:
    """
    @brief Clones and bootstraps vcpkg (once); later builds pick it up from here.
    @param target Folder to clone into.
    """
    if not (target / "vcpkg").is_file():
        if not (target / ".git").is_dir():
            run(["git", "clone", "--depth", "1", "https://github.com/microsoft/vcpkg.git", str(target)])
        run([str(target / "bootstrap-vcpkg.sh"), "-disableMetrics"])
    print(f"vcpkg ready: {target} (export VCPKG_ROOT={target} to use it from other tools)")


def run_tests(opts: Options, folder: Path) -> None:
    """
    @brief Runs ctest; what opens a window only where there is a display.

    The bench ("display") needs Wayland, the Qt Quick example ("window") takes
    X11 too. Without one (Termux, SSH, CI) the label is skipped instead of
    failing for a reason that has nothing to do with vkl.
    @param opts Parsed options.
    @param folder Build folder.
    """
    cmd: list[str] = ["ctest", "--test-dir", str(folder), "--output-on-failure"]
    skipped: list[str] = []
    if not opts.bench or "WAYLAND_DISPLAY" not in os.environ:
        skipped.append("display")
    if "WAYLAND_DISPLAY" not in os.environ and "DISPLAY" not in os.environ:
        skipped.append("window")
    if skipped:
        cmd += ["-LE", f"^({'|'.join(skipped)})$"]
    if not opts.mingw:
        run(cmd)
        return
    # wine reaches Vulkan only through its display driver: no X display, no GPU.
    # Without one (SSH, CI, a container), xvfb-run gives it a virtual one.
    env: dict[str, str] = {**os.environ, "WINEDEBUG": os.environ.get("WINEDEBUG", "-all")}
    if "DISPLAY" not in os.environ and shutil.which("xvfb-run") is not None:
        cmd = ["xvfb-run", "-a", *cmd]
    run(cmd, env=env)


def doctor(opts: Options) -> None:
    """
    @brief Checks what the build needs and prints the install command for this system.

    Termux uses pkg; on the desktop the distro family comes from /etc/os-release
    (CachyOS reports ID_LIKE=arch; Fedora ID=fedora; Nobara ID=nobara with fedora in ID_LIKE).
    @param opts Parsed options (platform).
    """
    tools: dict[str, bool] = {name: shutil.which(name) is not None for name in ("cmake", "ninja", "git")}
    # Best GCC among the versioned names, same search as pick_toolchain
    gcc_versions: list[int] = [v for v in (compiler_major(f"g++{s}") for s in ("", "-15", "-14")) if v is not None]
    gcc: int | None = max(gcc_versions) if gcc_versions else None
    clangs: list[int] = [v for v in (compiler_major(f"clang++{s}") for s in ("", *CLANGS)) if v is not None]
    clang: int | None = max(clangs) if clangs else None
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
        "fedora" if re.search(r"^(ID|ID_LIKE)=.*fedora", os_release, re.M) else "debian")
    commands: dict[str, str] = {
        "fedora": "sudo dnf install -y clang gcc-c++ gdb cmake ninja-build git wayland-devel wayland-protocols-devel "
                  "libxkbcommon-devel libdecor-devel mesa-libEGL-devel vulkan-loader vulkan-validation-layers",
        "arch": "sudo pacman -S --needed clang gcc gdb cmake ninja git wayland wayland-protocols libxkbcommon libdecor "
                "vulkan-icd-loader vulkan-validation-layers",
        "debian": "sudo apt install clang g++-14 gdb cmake ninja-build git libwayland-dev wayland-protocols "
                  "libxkbcommon-dev libdecor-0-dev libegl-dev libvulkan1 vulkan-validationlayers",
    }
    print(f"  {commands[family]}")
    windows: dict[str, str] = {   # optional: python build.py --mingw --test
        "fedora": "sudo dnf install -y mingw64-gcc-c++ mingw64-winpthreads-static wine xorg-x11-server-Xvfb",
        "arch": "sudo pacman -S --needed mingw-w64-gcc wine xorg-server-xvfb",
        "debian": "sudo apt install g++-mingw-w64-x86-64-posix wine64 xvfb",
    }
    print(f"\nWindows builds (--mingw), optional:\n  {windows[family]}")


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
    if opts.setup_vcpkg is not None:
        setup_vcpkg(opts.setup_vcpkg)
    if opts.tidy:
        tidy(opts, tools)
        return

    print(f"vkl: {opts.platform.value}, {opts.build_type.value}, {tools.cxx}, bench={'on' if opts.bench else 'off'}, "
          f"reflect={'on' if opts.reflect else 'off'}")
    if not opts.mingw:   # Ubuntu's MinGW is GCC 13, without <print>: vkl/log.hpp has its own println for it
        check_print(tools)
    start_over_if_stale(opts, tools, folder)
    if opts.configure_only:
        # setup.py: the database for clangd without building (the user, 2026-12-19:
        # "Cria um setup.py por projeto")
        run(configure_args(opts, tools, folder, opts.pch, opts.unity))
        link_compile_commands(folder)
        print(f"\nconfigured: {folder}")
        return
    if opts.pbr:
        # As --meta, before building: the library compiles what this writes
        run(configure_args(opts, tools, folder, opts.pch, opts.unity))
        run(["cmake", "--build", str(folder), "--target", "vkl_pbr_shaders"])
        run([str(folder / "bin" / "vkl_pbr_shaders"), str(ROOT / "shaders" / "pbr"), str(ROOT / "src" / "pbr")])
    if opts.meta is not None:
        # Generate before building: the tests include the generated header
        run(configure_args(opts, tools, folder, opts.pch, opts.unity))
        link_compile_commands(folder)
        check: list[str] = ["--check"] if opts.meta == "check" else []
        # vk.xml first: meta_generated.hpp describes headers that include its output
        headers: Path = vulkan_headers_dir(folder)
        run([sys.executable, str(ROOT / "tools" / "vkl_results.py"), "--headers", str(headers), *check])
        run([sys.executable, str(ROOT / "tools" / "vkl_meta.py"), "--build", str(folder), *check])
    configure_and_build(opts, tools, folder)
    collect_libs(folder)   # before the tests: a failed one doesn't unmake the libraries
    if opts.emit:
        emit(opts, tools, folder)

    if opts.run_tests and opts.tests:
        run_tests(opts, folder)
    if opts.install is not None:
        run(["cmake", "--install", str(folder), "--prefix", str(opts.install)])
    if opts.run_bench and opts.bench:
        run([str(folder / "bin" / "vkl_bench")], cwd=folder / "bin")


if __name__ == "__main__":
    main()
