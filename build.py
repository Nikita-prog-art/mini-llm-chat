import os
import subprocess
import sys

import build

# The project builds cxmol (the widget toolkit) and stdwin (the standard
# library) from the committed submodules, exactly the way cxmol builds itself:
# mol sources + generated view trees + the embedded font, one static library,
# one program per app directory. Nothing here is copied into the submodules.
root = os.path.dirname(os.path.abspath(__file__))

cxmol = "$(S)/third_party/cxmol"
stdwin = "$(S)/third_party/cxmol/third_party/stdwin"

target_is_windows = "windows" in build.target or "mingw" in build.target
exe_suffix = ".exe" if target_is_windows else ""

build.cxxflags += [
    "-std=c++26",
    "-W",
    "-Wall",
    "-O2",
    "-g",
    "-fno-omit-frame-pointer",
    # The app reports errors as values (a failed request, a bad URL) and asserts
    # the rest: no throw, no catch, no unwinding.
    "-fno-exceptions",
]
if build.target.startswith("x86_64"):
    build.cxxflags += ["-mcx16"]

# System libraries. They are optional: every optional backend under mol/ guards
# itself with __has_include and degrades to a stub, so a machine without SDL_ttf
# still builds the app (and paints through the deterministic stub backend).
system_deps = []

if target_is_windows:
    # The Windows target is cross-compiled with the nix mingw-clang toolchain
    # (same as cxmol's dev/win.sh); no SDL, no pkg-config: Win32Host and the
    # DirectWrite text backend are the Windows path.
    build.cxxflags += [
        "-D_WIN32_WINNT=0x0A00",
        "-DWIN32_LEAN_AND_MEAN",
        "-DNOMINMAX",
        "-D_CRT_SECURE_NO_WARNINGS",
    ]
    build.ldflags += [
        "-static",
        "-lws2_32",
        "-liphlpapi",
        "-ldbghelp",
        "-lole32",
        "-loleaut32",
        "-luuid",
        "-ldwrite",
        "-luser32",
        "-lgdi32",
        "-limm32",
        "-lcomctl32",
        "-luiautomationcore",
        "-loleacc",
        "-lshcore",
        "-lopengl32",
    ]
else:
    for package in (
        "sdl3",
        "sdl3-ttf",
        "freetype2",
        "egl",
        "glesv2",
        "pango",
        "pangoft2",
        "fontconfig",
        "harfbuzz",
    ):
        system_deps.append(pkg_config(package, required=False))
    # stdwin's hash.cpp picks the system xxhash header when it is installed, so
    # the produced libstd.a carries XXH3_64bits references. The library has no
    # pkg-config file here; the plain -lxxhash is what the linker needs.
    if os.path.exists("/usr/include/xxhash.h") or os.path.exists("/usr/local/include/xxhash.h"):
        system_deps.append(dependency(ldflags=["-lxxhash"]))


def stdwin_library():
    override = os.environ.get("CX_STDWIN_LIB")
    if override:
        if not os.path.isfile(override):
            raise SystemExit(f"build.py: CX_STDWIN_LIB does not exist: {override}")
        return os.path.abspath(override)
    directories = (".build-win", ".build-win-san") if target_is_windows else (".build-c22", ".build-nix", ".build")
    for directory in directories:
        path = os.path.join(root, "third_party", "cxmol", "third_party", "stdwin", directory, "libstd.a")
        if os.path.isfile(path):
            return os.path.abspath(path)
    raise SystemExit(
        "build.py: third_party/cxmol/third_party/stdwin/libstd.a not found; run"
        " 'third_party/cxmol/third_party/stdwin/build libstd' (native) or set"
        " CX_STDWIN_LIB to a Windows build of libstd.a"
    )


def check_stdwin_archive(archive):
    # stdwin is linked as a prebuilt archive, so a change *inside* it (a header
    # even more than a source) is invisible to this build: the runner hashes our
    # sources, finds nothing new and links the old archive. That turns a fix into
    # "still broken" and the compiler cannot help. Fail loudly instead.
    stdwin_root = os.path.dirname(os.path.dirname(os.path.abspath(archive)))
    std = os.path.join(stdwin_root, "std")

    if not os.path.isdir(std):
        return

    # The archive is a link into the build's content-addressed store, and a build
    # that changes nothing keeps the same target file: the link's own timestamp is
    # what says "the library was rebuilt after this source was edited".
    stamp = os.lstat(archive).st_mtime
    newest = None

    for dirpath, _, names in os.walk(std):
        for name in names:
            if not name.endswith((".h", ".cpp")):
                continue

            path = os.path.join(dirpath, name)

            if newest is None or os.path.getmtime(path) > os.path.getmtime(newest):
                newest = path

    if newest is not None and os.path.getmtime(newest) > stamp:
        raise SystemExit(
            f"build.py: {archive} is older than {newest}\n"
            f"build.py: rebuild the library first: cd {stdwin_root} && ./build libstd"
            " (add --target/-B for a cross build), then build again"
        )


libstd = stdwin_library()
check_stdwin_archive(libstd)

# The runner hashes a target's sources, not the prebuilt archive it links through
# ldflags, so a rebuilt libstd.a would never relink the program: staging it
# through a command target puts the archive's content in the dependency graph.
staged_libstd = command(
    inputs=[libstd],
    outputs=["$(B)/libstd.a"],
    cmd=["cp", libstd, "$(B)/libstd.a"],
)
libstd_staged = "$(B)/libstd.a"

# ---- generated view trees (molc) -------------------------------------------
# Our trees live under app/; molc scans only that root so cxmol's own trees are
# not generated a second time.


def molc_outputs():
    result = subprocess.run(
        [sys.executable, os.path.join(root, "third_party", "cxmol", "tools", "molc", "molc.py"), "outputs", "--root", os.path.join(root, "app")],
        cwd=root,
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        raise SystemExit(result.stderr.strip() or "molc outputs failed")

    return result.stdout.split()


view_trees = sorted(build.glob("$(S)/app/**/*.view.tree"))
localization_catalogs = sorted(build.glob("$(S)/app/**/loc/*.json"))
gen_outputs = ["$(B)/gen"]
if view_trees:
    gen_outputs += [f"$(B)/{name}" for name in molc_outputs()]

generate = command(
    name="gen",
    inputs=view_trees + localization_catalogs,
    outputs=gen_outputs,
    cmd=[
        "python3",
        "$(S)/third_party/cxmol/tools/molc/molc.py",
        "gen",
        "--root",
        "$(S)/app",
        "--out",
        "$(B)/gen",
    ],
    cwd="$(S)",
    descr="GN",
)

# ---- embedded font blob ------------------------------------------------------
# libmol paints text through an embedded DejaVuSans.ttf, so no runtime font file
# is required. The generator lives in cxmol; the blob lands in our $(B)/gen.
font_source = "$(S)/third_party/cxmol/mol/text/sdl_ttf/DejaVuSans.ttf"
font_label = "mol/text/sdl_ttf/DejaVuSans.ttf"
font_source_output = "$(B)/gen/DejaVuSans_ttf.cpp"
font_blob = command(
    name="font",
    inputs=[font_source],
    outputs=[font_source_output],
    cmd=[
        "python3",
        "$(S)/third_party/cxmol/tools/embed_font.py",
        "gen",
        "--input",
        font_source,
        "--label",
        font_label,
        "--output",
        font_source_output,
    ],
    cwd="$(S)",
    descr="FN",
)

# ---- libmol ------------------------------------------------------------------
# cxmol's library sources, minus its unit tests and minus the modules this app
# does not use: the Vulkan renderer (no SPIR-V step in this build), the AT-SPI
# provider (needs libdbus), and the Qt5/Qt6/GTK4 embedding adapters (no toolkit
# here). Everything else guards its own optional backend with __has_include.
mol_skip_prefixes = (
    "mol/vk/",
    "mol/a11y/atspi",
    "mol/host/qt5",
    "mol/host/qt6",
    "mol/host/gtk4",
)
mol_skip_files = ()


def skipped(source):
    relative = source.removeprefix(cxmol + "/")
    return relative.endswith("_ut.cpp") or relative.startswith(mol_skip_prefixes) or relative in mol_skip_files


mol_sources = [source for source in sorted(build.glob("$(S)/third_party/cxmol/mol/**/*.cpp")) if not skipped(source)]

mol_library_sources = list(mol_sources)
mol_library_sources.append({
    "src": font_source_output,
    "inputs": [font_source, "$(S)/third_party/cxmol/mol/text/sdl_ttf/embedded_font.h"],
})

libmol = library(
    name="libmol",
    srcs=mol_library_sources,
    output="$(B)/libmol.a",
    includes=["$(S)", cxmol, stdwin, "$(B)"],
    deps=[generate, font_blob, *system_deps],
)

# ---- the app -----------------------------------------------------------------
# Everything except main.cpp and the tests lives in libchat: the test binary links
# the same controller, store and view tree the program runs, so the UI tests
# exercise the shipping code rather than a copy.
app_sources = [
    source
    for source in sorted(build.glob("$(S)/app/chat/*.cpp"))
    if not source.endswith("_ut.cpp") and not source.endswith("/main.cpp")
]

libchat = library(
    name="libchat",
    srcs=app_sources,
    output="$(B)/libchat.a",
    includes=["$(S)", cxmol, stdwin, "$(B)"],
    deps=[libmol],
)

chat = program(
    name="chat",
    srcs=["$(S)/app/chat/main.cpp"],
    output=f"$(B)/app/chat{exe_suffix}",
    deps=[libchat, libmol, staged_libstd],
    ldflags=[libstd_staged],
    includes=["$(S)", cxmol, stdwin, "$(B)"],
)

# ---- tests -------------------------------------------------------------------
# Our own *_ut.cpp files plus cxmol's test runner. The cxmol suite itself is run
# from the submodule (`third_party/cxmol/build`), not duplicated here.
unit_sources = sorted(build.glob("$(S)/app/**/*_ut.cpp"))
test = program(
    name="test",
    srcs=["$(S)/third_party/cxmol/tst/test.cpp", *unit_sources],
    output=f"$(B)/tst/test{exe_suffix}",
    deps=[libchat, libmol, staged_libstd],
    ldflags=[libstd_staged],
    includes=["$(S)", cxmol, stdwin, "$(B)"],
)

# The root symlinks are a convenience of the native build; installing them from
# a cross build would point ./chat at the .exe.
if not target_is_windows:
    install(libmol, libchat, chat, test)
