-- Microsoft's C++ runtime is linked into what we build, the plugin above all: with the PC's own copy (/MD) a msvcp140.dll that is
-- missing keeps the plugin from loading, and one older than 14.40 crashes at the first std::mutex. Packages and libraries
-- follow this too. Before every includes(), which would read the default otherwise. tools/check-entry.ps1 looks at the built DLL.
set_policy("build.c++.msvc.runtime", "MT")

-- the plugin built for Windows on a Mac (tools/xwin.lua)
if is_host("macosx") then
    includes("tools/xwin.lua")
end

-- Only the plugin needs CommonLibSSE-NG (and MSVC); on Linux the game-free targets below are built with gcc and
-- the plugin is skipped. The test is on the host, not the platform: the platform is not known yet when xmake reads
-- this file for its command line, and the library's options (--skyrim_vr, --skse_patch_safety) must be known by then.
-- On a Mac the toolchain is not known yet either when xmake reads this file for its command line, so configuring sets
-- SKYRIMCOOP_XWIN=1; the saved configuration answers for the builds after it.
if is_host("windows") or (is_host("macosx") and (os.getenv("SKYRIMCOOP_XWIN") or get_config("toolchain") == "xwin")) then
    -- Skyrim VR is not supported (docs/DESIGN.md), and without it the library needs neither the OpenVR headers nor
    -- rapidcsv. The library's "patch safety" option downloads MinHook; nothing here uses it. Both are also given on
    -- the `xmake f` line in CONTRIBUTING.md and the workflows, since a configuration made before this file was read
    -- keeps the library's own defaults.
    set_config("skyrim_vr", false)
    -- One DLL for both lines of the game: 1.5.97 (SE) and 1.6.317 and later (AE). Both are the library's defaults; they
    -- are set here so no configuration can drop one (docs/DESIGN.md, "Both game lines").
    set_config("skyrim_se", true)
    set_config("skyrim_ae", true)
    set_config("skse_patch_safety", false)
    includes("lib/commonlibsse-ng")
end

-- set project constants
set_project("SkyrimCoop")
set_version("0.11.1")
set_license("GPL-3.0")
set_languages("c++23")
set_warnings("allextra")
if not is_plat("windows") or get_config("toolchain") == "xwin" then
    -- gcc's and clang's -Wextra warn on every aggregate init that leaves fields to their defaults, which the
    -- code does on purpose everywhere (MSVC, the plugin's compiler, says nothing)
    add_cxxflags("-Wno-missing-field-initializers")
end

-- add common rules
add_rules("mode.debug", "mode.releasedbg")
add_rules("plugin.vsxmake.autoupdate")

add_requires("enet v1.3.18")  -- pinned: a new enet release must not slip into a release build unnoticed

-- keep the build machine's paths (and so the user name) out of the binaries: __FILE__ loses the
-- project directory, and the .pdb is referred to by name only
if is_plat("windows") then
    add_cxxflags("/d1trimfile:" .. os.projectdir():gsub("/", "\\") .. "\\", { force = true })
    -- common/Server.cpp has more template instances than an object file holds sections for (C1128). It changes the
    -- object files' format alone, nothing in what is linked from them.
    add_cxxflags("/bigobj", { force = true })
    add_ldflags("/PDBALTPATH:%_PDB%", { force = true })
    add_shflags("/PDBALTPATH:%_PDB%", { force = true })
end

-- static analysis: xmake f --analyze=y runs the MSVC analyser on our targets
option("analyze")
    set_default(false)
    set_showmenu(true)
    set_description("Run the MSVC code analyser (/analyze) on our own sources")
option_end()

-- a build for testing alone: xmake f --compare_rules=y has the plugin ask a decision's old text beside the rule that took its
-- place, in the game, and log a difference (src/game/NpcSyncCopies.cpp, ComparePlaces). Never in a release (tools/package.ps1).
option("compare_rules")
    set_default(false)
    set_showmenu(true)
    set_description("Compare rules with the code they replaced while the game runs (testing only)")
option_end()

-- only our own sources are analysed and reported; <...> headers (lib/, enet, the SDK) are external
local function analyze()
    if has_config("analyze") and is_plat("windows") then
        add_cxxflags("/analyze", "/analyze:external-", "/external:anglebrackets", "/external:W0", { force = true })
    end
end

-- protocol, networking helpers and the relay server, shared by every target
target("SkyrimCoopCommon")
    set_kind("static")
    add_files("common/**.cpp")
    add_headerfiles("common/**.h")
    add_includedirs("common", { public = true })
    add_includedirs("src")  -- for headers with no game dependency
    analyze()
    add_packages("enet", { public = true })
    if is_plat("windows") then
        add_syslinks("ws2_32", "winmm", "bcrypt", { public = true })
    end

-- client plugin, loaded into the game by SKSE (Windows and MSVC only: it needs CommonLibSSE-NG and the game)
if is_plat("windows") then
target("SkyrimCoop")
    -- tools/package.ps1 sets it to the label and commit ("rc3 1a2b3c4"), shown in the log
    add_defines('SKYRIMCOOP_BUILD_LABEL="' .. (os.getenv("SKYRIMCOOP_LABEL") or "") .. '"')
    -- Some of the library's headers bring in Windows.h. Without this it brings the old winsock.h with it, and ENet's
    -- winsock2.h then fails to compile (every socket type defined twice).
    add_defines("WIN32_LEAN_AND_MEAN", "NOMINMAX")
    if has_config("compare_rules") then
        add_defines("SKYRIMCOOP_COMPARE_RULES")
    end
    add_rules("commonlibsse-ng.plugin", {
        name = "SkyrimCoop",
        author = "Jolley71717",
        description = "Co-op multiplayer for Skyrim Special Edition",
        options = { address_library = true }
    })

    add_deps("SkyrimCoopCommon")
    analyze()

    -- add src files
    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_includedirs("src")
    set_pcxxheader("src/pch.h")
    add_syslinks("ws2_32", "bcrypt", "crypt32", "shell32", "ole32", "user32")
    -- our own entry point: no static of ours is destroyed once the game is gone (src/PluginEntry.cpp)
    add_shflags("/ENTRY:SkyrimCoopEntry", { force = true })

-- a small DLL with the same entry point, for tests/ExitTests.cpp
target("SkyrimCoopExitProbe")
    set_kind("shared")
    analyze()
    add_files("src/PluginEntry.cpp", "tests/exit/ExitProbe.cpp")
    add_shflags("/ENTRY:SkyrimCoopEntry", { force = true })
end

-- test only, never packaged: lets a second game start on one PC (tools/fastlane/games.ps1, which builds it itself). Here so
-- tools/check-compile.ps1 sees it; a plain xmake build leaves it out.
if is_plat("windows") then
target("SkyrimCoopTwin")
    set_kind("shared")
    set_default(false)
    add_files("tools/fastlane/twin/twin.cpp")
    add_syslinks("user32")
end

-- the movie file the mod's menu is drawn on (src/game/MenuMovie.h): built, then run to write Menu.swf beside the DLL
target("SkyrimCoopMenuMovie")
    set_kind("binary")
    analyze()
    add_files("tools/menu-movie/*.cpp")
    add_includedirs("src")
    after_build(function (target)
        if is_host("macosx") and target:is_plat("windows") then
            return  -- a Windows program: nothing here can run it (tools/xwin.lua)
        end
        os.vrunv(target:targetfile(), { path.join(target:targetdir(), "Menu.swf") })
    end)

-- standalone dedicated server
target("SkyrimCoopServer")
    set_kind("binary")
    add_deps("SkyrimCoopCommon")
    analyze()
    add_files("server/**.cpp")

-- fake player for testing without a second copy of the game
target("SkyrimCoopBot")
    set_kind("binary")
    add_deps("SkyrimCoopCommon")
    analyze()
    add_files("bot/**.cpp")

-- how long the server takes for each message and timed step (tools/server-bench): only when asked for, never packaged
target("SkyrimCoopServerBench")
    set_kind("binary")
    set_default(false)
    add_deps("SkyrimCoopCommon")
    add_files("tools/server-bench/*.cpp")
    add_includedirs("src", "tests")

-- unit tests for the protocol, the server and the game-free client logic (no game needed). Built by a
-- plain `xmake build`, so whatever runs the tests after a build never runs an old binary.
target("SkyrimCoopTests")
    set_kind("binary")
    add_deps("SkyrimCoopCommon")
    if is_plat("windows") then
        add_deps("SkyrimCoopExitProbe", { inherit = false })  -- loaded by a test, never linked
    end
    analyze()
    add_files("tests/**.cpp|exit/**.cpp")
    -- Unoptimised, and with the standard headers every test file would re-read precompiled: test bodies run once,
    -- and optimising them is most of a clean build's time. SkyrimCoopCommon (the server and the protocol) is still
    -- built as it ships; the header-only client logic the tests include is compiled here, unoptimised.
    set_optimize("none")
    set_pcxxheader("tests/pch.h")
    add_includedirs("src")  -- for headers with no game dependency, e.g. Settings.h
    add_headerfiles("tests/**.h")
