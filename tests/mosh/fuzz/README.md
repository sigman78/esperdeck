# Host fuzzing for mosh

Five coverage-guided libFuzzer targets, built with AddressSanitizer,
cover every mosh parser that reads bytes from the network or from the
server. They compile the production sources from `components/mosh`
(and `components/tsm` for the screen) into a second, instrumented
library. Design: `docs/mosh.md`, stage 7.

| Target | Code under test | What the input is |
|---|---|---|
| `fuzz_wire` | `mosh_wire_open`, `mosh_frag_parse`, the fragment assembler | a datagram, then a fragment stream |
| `fuzz_inflate` | `mosh_inflate`, `mosh_zlib_stored` | a cap selector, then a zlib stream |
| `fuzz_pb` | `mosh_pb_inst_decode`, the diff reader, the encoders | an Instruction or a diff |
| `fuzz_start` | `mosh_start_line`, `mosh_start_cmd` | mosh-server's start-up output |
| `fuzz_ssp` | `mosh_ssp` as a whole, and `mosh_predict` on its screens | a config byte, then records |

Each target checks more than "no crash":

- **wire:** an opened payload lies inside the datagram. Any payload
  seals and opens back to itself, and the other direction refuses it.
  A joined instruction lies inside the assembler's buffer.
- **inflate:** output never passes the cap; ASan watches an exact-size
  buffer. The input, written as stored blocks, inflates back to itself;
  one byte less of room overflows.
- **pb:** decoded spans lie inside the input. A decoded Instruction
  re-encodes and decodes to the same fields. The reader always moves
  forward and stops. Keys and a resize read back as written.
- **start:** saved lines hold no control characters. A good connect
  line gives a 22-character key and a port, and stays good. Wipe
  clears the whole state. A built command holds no control characters
  and exactly two quotes.
- **ssp:** the client's state and error agree. The screen cursor and
  the local echo cursor stay on the grid. Every datagram the client
  sends opens with the server's direction, inflates, and decodes.

### The ssp records

The first byte picks the grid (80x24, 20x5, 1x1 or 132x50), the
snapshot ring (1 to 4), the fragment limit, and the local echo mode.
Records follow, each an op byte and its fields (`fuzz_common.h`):

| Op | Fields | Effect |
|---|---|---|
| 0 raw | u16 length, bytes | a datagram as it came off the wire |
| 1 sealed | u16 length, bytes | one packet payload, sealed with the key |
| 2 inst | u8 old, new, ack, throwaway; u16 length, diff | an Instruction the harness compresses, fragments and seals |
| 3 host | u8 flags, u8 echo; u16 length, terminal bytes | the next server state, numbered by the harness, with an optional echo ack |
| 4 keys | u8 length, bytes | typed keys, also given to local echo |
| 5 tick | u8 | time passes, 7 ms a step |
| 6 shutdown | none | the user ends the session |

The key is the throwaway key of the recorded session in
`../real_capture.h`, so its datagrams open in every target. Set
`FUZZ_SSP_STATS=1` to print the transport counters for each input: a
seed that never gets past the tag check shows `states_in 0`.

## Build

Use MSVC with the **C++ AddressSanitizer** component (it ships the
libFuzzer libraries), from an x64 developer prompt with CMake and Ninja.
Clang with the GNU driver also works, and adds UBSan. A separate build
directory keeps the unit-test build as it is. From the repository root:

```bat
cmake -S tests/mosh -B tests/mosh/build-fuzz -G Ninja -DCMAKE_C_COMPILER=cl -DCMAKE_BUILD_TYPE=RelWithDebInfo -DMOSH_BUILD_FUZZERS=ON
cmake --build tests/mosh/build-fuzz
ctest --test-dir tests/mosh/build-fuzz -R fuzz_ --output-on-failure
```

CTest replays the checked-in corpus through each target without
changing it.

For Clang with UBSan, use a second build directory. On Windows its
libFuzzer needs the static C runtime. The Unity tests do not compile
there: Unity's `<stdnoreturn.h>` breaks `__declspec(noreturn)` in the
Windows headers. So build the fuzz targets alone:

```bat
cmake -S tests/mosh -B tests/mosh/build-fuzz-clang -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_BUILD_TYPE=RelWithDebInfo -DMOSH_BUILD_FUZZERS=ON -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
cmake --build tests/mosh/build-fuzz-clang --target fuzz_wire fuzz_inflate fuzz_pb fuzz_start fuzz_ssp
```

## Run and replay

```bat
python tests/mosh/fuzz/run_fuzz.py --build tests/mosh/build-fuzz --seconds 600 --jobs 5
python tests/mosh/fuzz/run_fuzz.py --build tests/mosh/build-fuzz --target ssp --replay PATH_TO_CRASH
```

`--seconds` is per target. Each target keeps its own growing corpus,
log and crash files under `build-fuzz/fuzz-results/TARGET/`, and a
later run starts from them. The executables also take the standard
libFuzzer options; for example `fuzz_pb.exe -runs=0 DIR` replays a
directory.

Turn each confirmed failure into a Unity test before fixing the code,
as `tests/tsm/fuzz` does.

## Corpus

`corpus/TARGET/` holds the seeds. `fuzz_seeds` writes them all:

```bat
tests/mosh/build-fuzz/fuzz/fuzz_seeds.exe tests/mosh/fuzz/corpus
```

- **From the recorded session** (`../real_capture.h`, a real mosh 1.3.2
  session with a throwaway key): each datagram raw, its opened payloads
  as a fragment stream, each single-fragment instruction's zlib stream,
  its decoded Instruction and its diff, and the whole session as ssp
  records.
- **Made up here:** fragments joined out of order; a stored stream;
  start-up output for a good connect line, a missing mosh-server, a
  locale error and malformed connect lines; a typed shell line with
  local echo, then a password prompt; colours, an alternate screen,
  wide text and a scroll region on the 20x5 grid; state numbers with an
  old base, a duplicate, an early throwaway and a wrong resize.

`.gitattributes` keeps the seed bytes as they are.

## Limits

- Inflate runs miniz on the host. The device runs the ESP32-S3 ROM's
  tinfl, the same decoder, which this build cannot instrument. So the
  inflate target mostly tests our wrapper and its caps.
- MSVC's ASan finds memory errors. It has no UBSan, so signed overflow
  goes unseen there; the Clang build above covers it.
- The ssp target runs AES on every datagram, so it is the slowest, at
  several hundred inputs a second.
