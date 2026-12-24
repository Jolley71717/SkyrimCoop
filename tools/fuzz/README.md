# Fuzzing what a stranger can send

Two libFuzzer programs and one of unit tests, with AddressSanitizer and UndefinedBehaviorSanitizer, for macOS
and Linux. F4Multiplayer has the same two fuzzers; the generator (`Seeds.h`, the steps and the mutator of
`ServerFuzz.cpp`) is meant to stay alike in both.

- **DecodeFuzz**: every decoder of `common/Protocol.h` on any bytes, and what a game does with what they let through as far
  as that runs without the game and is called in `tests/MessageReaders.h`: forms numbered for another load order, chat and
  names cleaned for the screen, looks, faces, movement, loot, objects, knockdowns and many of the other rules.
  Thousands of inputs a second.
- **ServerFuzz**: a real server with the host's game, two players and a stranger who never said hello, all sending anything
  in any order, with drops, rejoins and time passing; or with nobody hosting, as on a dedicated server; or with a password.
  It starts from single messages and from the sequences in `Scenarios.h` (an item dropped and taken, a sleep agreed on, a
  duel...). It also checks that a game can read whatever the server passes on. A few inputs a second per process, because
  each gets a server of its own. Its clock moves only when the input says so (`FuzzClock.h`).
- **HostileTests**: no search, but the unit tests of the same kind (`tests/HostileTests.cpp`, `tests/HostileServerTests.cpp`)
  built with the checkers, which the mod's own test build has not. They count that every message the server has a handler
  for reaches it. Seconds.

A crash, an overflow, a hang (10 s) or a huge allocation (256 MB at once) is a finding. The plugin's own handlers in
`src/` need the game and are not covered. A new message type needs its sample in `tests/ProtocolSamples.h` (a unit test
says so); a rule that begins to read a message belongs in `tests/MessageReaders.h`.

## Building

A project of its own: `xmake.lua` in this folder, not the mod's. It needs clang with libFuzzer; Apple's clang has none.
On a Mac, with Homebrew's:

```sh
LLVM=$(brew --prefix llvm)
xmake f -y -P tools/fuzz --toolchain=llvm --sdk=$LLVM --cxflags=-D_LIBCPP_DISABLE_AVAILABILITY \
    --ldflags="-L$LLVM/lib/c++ -Wl,-rpath,$LLVM/lib/c++"
xmake build -y -P tools/fuzz
```

All land in `build/<platform>/<arch>/release/` of the checkout's root, not of this folder. The commands below start at the
root, too.

## Running

```sh
(cd build/macosx/arm64/release && ./HostileTests hostile)
cd build/macosx/arm64/release
mkdir -p server/corpus server/found decode/corpus decode/found
./ServerFuzz --seeds server/seeds      # one valid packet of every message type (tests/ProtocolSamples.h), and the scenarios
./DecodeFuzz --seeds decode/seeds
./DecodeFuzz -fork=6 -ignore_crashes=1 -ignore_timeouts=1 -ignore_ooms=1 -max_total_time=1800 -timeout=10 \
    -malloc_limit_mb=256 -max_len=40000 -artifact_prefix=decode/found/ decode/corpus decode/seeds
./ServerFuzz -fork=6 -ignore_crashes=1 -ignore_timeouts=1 -ignore_ooms=1 -max_total_time=7200 -timeout=10 \
    -malloc_limit_mb=256 -max_len=40000 -artifact_prefix=server/found/ server/corpus server/seeds
FUZZ_COUNT=1 ./ServerFuzz -runs=0 -max_len=40000 server/corpus server/seeds  # afterwards: the handlers reached
```

The last line runs once more what the search began with and what it kept, and prints how often the server's handler for
each message type looked at one (`tests/CountedServer.h`). A handler that never did is named, and the exit code is 1. It
counts these inputs, not all that were tried.

Each finding is a file in `found/`; `./ServerFuzz server/found/<file>` runs it again and prints the stack
(nearly always: how packets fall into the server's rounds still differs a little from run to run). With
`FUZZ_SAY=1` it also lists what the server sent each peer, to see how far a sequence got.

A finding is a security fault until shown otherwise: it does not go into a public issue or pull request.

It runs by hand, not in CI: a useful run takes far longer than a check should, and a finding would stand in a public log.
The two hostile test files keep a small fixed set of broken packets in the unit tests.
