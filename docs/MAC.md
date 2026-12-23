# Building on a Mac

The mod is built and released on Windows with MSVC. On a Mac (Apple silicon) the server, the bot and the unit tests build
and run natively, and the plugin compiles for Windows with clang-cl. **That DLL is for checking a change only: it is never
shipped, and nobody has run it in the game.** GitHub's Windows build is still what a pull request needs.

Tried with Homebrew's xmake 3.1.2, LLVM and lld 23.1.4, and xwin 0.10.0. A fresh clone needs
`git submodule update --init --recursive` first.

## Server, bot and tests

Homebrew's LLVM: Apple's own compiler lacks parts of C++23 the code uses.

```sh
brew install xmake llvm
LLVM=$(brew --prefix llvm)
xmake f -y -m releasedbg --toolchain=llvm --sdk=$LLVM --cxflags=-D_LIBCPP_DISABLE_AVAILABILITY \
    --ldflags="-L$LLVM/lib/c++ -Wl,-rpath,$LLVM/lib/c++"
xmake build -y
xmake run SkyrimCoopTests
```

## The plugin

clang-cl against the Microsoft C++ runtime and Windows SDK that [xwin](https://github.com/Jake-Shadle/xwin) downloads
(running it accepts Microsoft's license for them). `tools/xwin.lua` holds the toolchain. `XMAKE_CONFIGDIR` keeps this
configuration apart from the native one, and `SKYRIMCOOP_XWIN=1` is needed while configuring only. Use a shell of its own
for this: the variable stays set in it, and a native build there would take the Windows configuration (or
`unset XMAKE_CONFIGDIR` first).

```sh
brew install lld xwin
xwin --accept-license --arch x86_64 --sdk-version 10.0.26100 --crt-version 14.44.17.14 splat --output ~/.xwin
export XMAKE_CONFIGDIR=$PWD/.xmake/win
SKYRIMCOOP_XWIN=1 xmake f -y -p windows -a x64 -m releasedbg --toolchain=xwin \
    --skyrim_se=y --skyrim_ae=y --skyrim_vr=n --skse_patch_safety=n
xmake build -y SkyrimCoop
```

The library declares many of the game's virtual functions without a body. MSVC calls them through the vtable; clang calls
one directly when the object is held by value, and the link fails with an undefined symbol. Calling through a pointer
mends it.
