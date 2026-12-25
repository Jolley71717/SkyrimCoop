-- Fuzzers, and tests, for what a stranger can send (tools/fuzz/README.md): a project of its own, so the mod's build never sees it.
-- It needs clang with libFuzzer (not Apple's own clang): xmake f -P tools/fuzz --toolchain=llvm --sdk=<llvm>
set_project("SkyrimCoopFuzz")
set_languages("c++23")
set_symbols("debug")
set_optimize("faster")
add_requires("enet v1.3.18")  -- the mod's (xmake.lua)

-- float-cast-overflow is not part of "undefined", and a float off the wire turned into an integer is what it is for
local sanitizers = "address,undefined,float-cast-overflow"

local function fuzzer(a_name, a_clock)
    target(a_name)
        set_kind("binary")
        add_files(a_name .. ".cpp", "../../common/**.cpp")
        add_includedirs("../../common", "../../src", "../../tests")
        add_packages("enet")
        add_cxxflags("-fsanitize=fuzzer," .. sanitizers, "-fno-sanitize-recover=all", "-fno-omit-frame-pointer", { force = true })
        add_ldflags("-fsanitize=fuzzer," .. sanitizers, { force = true })
        if a_clock then  -- first in every source, the server's too
            add_cxxflags({ "-include", path.join(os.scriptdir(), "FuzzClock.h") }, { force = true, expand = false })
        end
    target_end()
end

-- The unit tests of the same kind, with the same checkers: tests/pch.h is what the mod's build gives every test file.
target("HostileTests")
    set_kind("binary")
    add_files("../../tests/HostileTests.cpp", "../../tests/HostileServerTests.cpp", "../../tests/main.cpp", "../../common/**.cpp")
    add_includedirs("../../common", "../../src", "../../tests")
    add_packages("enet")
    add_cxxflags("-fsanitize=" .. sanitizers, "-fno-sanitize-recover=all", "-fno-omit-frame-pointer", { force = true })
    add_cxxflags({ "-include", path.join(os.scriptdir(), "../../tests/pch.h") }, { force = true, expand = false })
    add_ldflags("-fsanitize=" .. sanitizers, { force = true })
target_end()

fuzzer("DecodeFuzz")
fuzzer("ServerFuzz", true)
