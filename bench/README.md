# Passing values and editing containers in Limited C++

These microbenchmarks compare different ways to pass the same input through a short call chain. They also compare container operations on integers and unique owners. Ratios are **candidate time divided by baseline time**. A ratio below 1 favors the candidate.

## Reproduce the runs

Run the scripts from the repository root on Linux with Python 3, GCC, Clang 19, `taskset`, `objdump`, and a sibling `../lease` checkout. The LTO runs require linker support for the selected compiler.

```sh
./bench/run.sh
./bench/run.sh --lto
# After building the Clang plugin
./bench/lcpp.sh build/lcpp.so
```

Each script prints its output directory. Set `CPU` to choose an available logical CPU. For `run.sh`, set `OUT` to choose an empty directory for binaries, disassembly, and CSV files. Use a separate directory per run.

Recompute summaries from the archived CSV files without compiling anything.

```sh
python3 bench/report.py bench/results
python3 bench/report.py bench/results/lto
python3 bench/report.py bench/results/v0.2
python3 bench/report.py bench/results/v0.3
```

## Checked value transfers in v0.3

The [checked stages](business/value.cpp) use `lcpp::move` and compile with the plugin. The driver, rvalue-reference baseline, and final receiver use ordinary C++14. The script builds three separate translation units with Clang 19, `-O3 -march=native -DNDEBUG`, and compares builds with and without full LTO.

| Workload | No LTO | Full LTO |
| --- | ---: | ---: |
| 16-byte packet by value | 0.902 | 1.000 |
| 256-byte packet by value | 0.683 | 1.005 |
| 256-byte packet through a read-only pointer | 0.523 | 0.996 |
| `unique_ptr` round trip by value | 1.146 | 1.001 |

The `unique_ptr` chain took about 15% longer without LTO and reached parity with full LTO. For the 256-byte value without LTO, individual process ratios ranged from 0.677 to 1.387. The median hides a reversal in which implementation was faster. See the [v0.3 summary](results/v0.3/summary.txt) and the [storage wrapper experiment](storage/README.md) for the separate vector, deque, sort, and heap rows.

The [v0.2 measurements](results/v0.2/summary.txt) on a Ryzen 5 7640HS used Clang 19.1.7 and the same three-stage design. Full-LTO ratios for 16-byte packets, 256-byte packets, and `unique_ptr` were 0.999, 0.999, and 1.000. Without LTO the `unique_ptr` ratio was 1.143 and the 256-byte value ranged from 0.507 to 1.400 across processes.

## Native C++ baselines

`run.sh` measures generated code for candidate interfaces in ordinary C++14. Its harness uses rvalue references, reusable test data, and `unique_ptr` assignment. The [compatibility header](compat/config.h) supplies the missing DirectUI `NOEXCEPT` macro for [dynamic_array](compat/dynamic_array.h). The driver includes the standard headers.

Each case calibrates a batch to take roughly 2 ms or more on the baseline, verifies equal results, and times 13 pairs in alternating order. The table reports the median of the paired ratios. CSV files preserve both timings and iteration counts. Measurements use one pinned thread and hot data, with CPU frequency free to vary. See the [paired quartiles](results/summary.txt) and [machine and compiler details](results/environment.txt).

In the single translation unit (TU) build, the compiler sees all function bodies and decides whether to inline them. The split build compiles the three stages separately with LTO disabled. The baseline passes concrete rvalue references through the first two stages into a by-value receiver. The pointer variant reads the same object through a pointer at every stage, including the receiver.

| Case | Baseline and candidate | GCC single TU | Clang single TU | GCC split | Clang split |
| --- | --- | ---: | ---: | ---: | ---: |
| adapter | Direct pointer read vs. `access(value(p))` | 1.000 | 1.000 | — | — |
| bare_ro | Direct pointer read vs. bare read Lease by value | 1.000 | 0.999 | — | — |
| shared_ro | Direct pointer read vs. counted read Lease by value | 2.389 | 2.348 | — | — |
| packet16 | Rvalue references vs. passing 16 bytes by value | 1.001 | 0.999 | 1.020 | 0.905 |
| packet256 | Rvalue references vs. passing 256 bytes by value | 1.756 | 1.000 | 0.717 | 0.691 |
| pointer256 | Rvalue references vs. read-only pointer to 256 bytes | 0.967 | 1.005 | 0.497 | 0.509 |
| unique_ptr | Rvalue references vs. values, increment and return the owner | 1.000 | 1.000 | 1.266 | 1.135 |
| grow_8192 | Append 8,192 64-bit integers from capacity 8 | 2.007 | 0.927 | — | — |
| reserved_8192 | Reserve 8,192 slots before appending | 4.211 | 1.083 | — | — |
| insert_erase | Insert halfway through 1,024 integers and erase five positions later | 0.996 | 0.995 | — | — |
| owner_edits | Extract one of 1,024 unique owners, erase its slot, reinsert five positions later | 0.394 | 0.713 | — | — |

The last four rows compare libstdc++ `std::vector` with `dynamic_array`. Append timings include construction and destruction. Edit timings cover an operation pair and amortize setup, validation, and destruction. The owner test reuses resources within the loop. The `shared_ro` case measures uncontended Lease accounting, independent of `std::shared_ptr`.

### What the assembly showed

- Both compilers emitted the same mask, load, and return instructions for `plain_read` and `adapted_read`. GCC retained atomic increments and decrements in the counted Lease loop.
- In the single-TU build, GCC wrote 256 bytes to the stack in `packets<3>` and called `first::value_large`. In the split build, that function could tail-call the next stage. Baseline times differ between builds, so the ratios alone cannot establish absolute speed across builds.
- In the split build, GCC's `first::value_owner` cleared the source pointer and checked whether the intermediate owner needed cleanup on return. With all bodies visible, both paths reduced to an increment loop.
- GCC retained a small initial allocation, a 64 KiB `calloc`, and a capacity check in the reserved `dynamic_array` path. This experiment cannot isolate a single cause of the gap.

The GCC single-TU cases also passed ASan and UBSan. These observations apply to the recorded inputs, compilers, libraries, and hardware.

## Cross-TU link-time optimization

`run.sh --lto` compiles the driver and three stages separately. Each configuration uses matching optimization flags at compile and link time. The runner launches each executable five times, with 13 alternating pairs per process. The report takes the median within each process and then reports the median and range across processes. See the [summary](results/lto/summary.txt), [build settings](results/lto/environment.txt), and [hot loop instructions](results/lto/loops.txt).

| Three-stage `unique_ptr` round trip, ns per iteration | Rvalue references | By value |
| --- | ---: | ---: |
| Clang 19 without LTO | 3.085 | 3.497 |
| Clang 19 ThinLTO | 0.206 | 0.206 |
| Clang 19 full LTO | 0.206 | 0.206 |
| GCC 14 without LTO | 3.085 | 3.907 |
| GCC 14 LTO | 0.206 | 0.411 |
| GCC 14 LTO with 64-byte loop alignment | 0.206 | 0.206 |

Full LTO eliminated intermediate ownership transfers, calls, and destructor checks from the hot loop on both compilers. Each compiler emitted byte-identical loop bodies for the two paths. In GCC's default layout the by-value loop ran from `0x1930` to `0x1944`, crossing a 64-byte boundary. Aligning the loops removed the difference. The timings include the increment and loop control, so they cannot isolate the cost of a move constructor.

For the 256-byte packet, separate processes running the same binary without LTO sometimes reversed the ranking. Full LTO put Clang's value and reference paths at parity, while GCC's value path took about 9% longer. Clang ThinLTO also gave similar times for the two paths but retained a call to `last::large` and took longer than full LTO. These results cover three short functions visible to the linker.
