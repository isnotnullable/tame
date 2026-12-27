# Performance

How much memory and processor time TAME uses, next to two other launchers for
ARK: Survival Ascended servers.

**Read this first.** The numbers come from one run on one PC, with a stand-in
instead of a real ARK server, and with other programs running on that PC. Small
differences mean nothing. The test was made and run for TAME, by TAME's side.
It compares cost only, not features: the other launchers can do things that TAME can't.

**TAME 0.9.0 itself was not measured.** The figures are from a development build
of the day before its release, and TAME has changed since.

**The `-gpu` rows are history.** That option had the graphics card draw the window. It
was removed in 0.9.1, because it took far more memory to save very little processor
time. TAME now always draws the way the plain "TAME" rows were measured.

## Results

Measured on 26 December 2026 (UTC). Lower is better. Processor use is in percent
of **one core**, so 1% here is about 0.016% of that whole 64-thread processor.

### Nothing set up

| | Processor, window open | Processor, minimised | Wakeups a second, open | Private memory | Working set | Graphics memory |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| TAME | 0.08% | 0.07% | 1.5 | 3.1 MB | 13.4 MB | 0 |
| TAME with `-gpu` (removed) | 0.23% | 0.18% | 72.6 | 57.5 MB | 37.4 MB | 24.5 MB |
| ARK Ascended Server Manager | **0.04%** | **0.04%** | 13.5 | 25.2 MB | 49.3 MB | 0 |
| ASA Server Manager | 0.17% | 0.14% | 42.9 | 8.3 MB | 22.7 MB | 0 |

### Watching one running server

| | Processor, window open | Processor, minimised | Wakeups a second, open | Private memory | Working set | Graphics memory |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| TAME | 0.82% | 0.11% | 38.5 | 3.8 MB | 16.3 MB | 0 |
| TAME with `-gpu` (removed) | 0.35% | 0.21% | 68.7 | 58.4 MB | 38.4 MB | 24.5 MB |
| ARK Ascended Server Manager | **0.47%** | 0.14% | 57.1 | 25.5 MB | 50.1 MB | 0 |
| ASA Server Manager | 4.80% | 4.54% | 502.0 | 14.4 MB | 31.8 MB | 0 |

### Time to the first window

One start each, in the same run, so take these as rough.

| | Nothing set up | Watching a server |
| --- | ---: | ---: |
| TAME | 0.16 s | 0.17 s |
| TAME with `-gpu` (removed) | 0.32 s | 0.27 s |
| ARK Ascended Server Manager | 2.53 s | 2.17 s |
| ASA Server Manager | 0.58 s | 0.49 s |

### What this says

- **TAME used the least memory.** With `-gpu`, which is gone now, it used the most.
- **ARK Ascended Server Manager used the least processor time with nothing set up**,
  about half of what TAME used.
- **ARK Ascended Server Manager also used less than TAME with the window open and a
  server running**: 0.47% against 0.82%. TAME's figure may be too high, because that
  build redrew its window whenever the mouse passed over it, and the PC may have been in
  use. That was not proven, so the number stands as measured.
- Minimised with a server running, TAME used slightly less. The gap is too small to matter.

## What was measured

| Launcher | Version | SHA-256 of the program |
| --- | --- | --- |
| TAME | development build, 26 December 2026, 01:05 UTC | `25df206db5f740c4d813e04ea09bc3701e25a5c21b4087564876f46b4dc490fc` |
| [ARK Ascended Server Manager](https://github.com/Ch4r0ne/ARK-Ascended-Server-Manager) | 2.4.1, the latest release at the time | `798b39b1fdf212ed19baf9ca120574e6f2147d3c5d7fe669b8024be0595a4ad8` |
| [ASA Server Manager](https://sites.google.com/view/asa-server-manager/home) | 0.5.3.3162 | `e43eaeb1ef65a187d51c4689d11ba943e4cfe3bd0fec223284b688c80f453436` |

Not measured:

- **[ASAM](https://justsomebritishguy.itch.io/asam)** needs Microsoft's .NET 8
  Desktop Runtime, which the PC didn't have. Only its message about that opened.
- **PowerShellGSM** has no window. It is a set of scheduled scripts, so there is
  nothing comparable to measure.

## How it was measured

- **PC:** AMD Ryzen Threadripper 2990WX (64 threads), NVIDIA GeForce GTX 1080 Ti,
  64-bit Windows. The test didn't record the Windows version.
- **Each launcher** was started, left alone for 15 seconds, measured for 30 seconds with
  its window open, minimised, and measured for another 30 seconds. Nothing was clicked.
  Child processes count with their launcher. ARK Ascended Server Manager runs as two processes.
- **Processor use** is counted in processor cycles, because processor times miss or
  overstate short bursts. Before the run, the tool measured programs with a known load:
  0.10%, 1.00% and 5.00% came out as 0.112%, 1.025% and 5.019%.
- **"Watching a server"** means a stand-in called `ArkAscendedServer.exe` that writes a
  log line every two seconds and does nothing else. It has no command port, so what
  launchers do through RCON isn't in the numbers. ARK Ascended Server Manager started
  the stand-in itself. For the others it was already running.
- **Settings** were each launcher's own defaults, apart from what it took to point it at
  the stand-in. ARK Ascended Server Manager was started with `--no-admin-prompt`.

The [tool's full output](performance-results.txt) is unedited, except that lines about
the PC's memory and its other programs were taken out. In it, "TAME now" is
the build above, and "TAME before" is an older one from before its speed work.

The tool is in [`tests/compare`](../tests/compare), with the measuring itself in
[`tests/measure.c`](../tests/measure.c). To repeat the test, run `build.bat` there and
write a `targets.txt` like the example. The other launchers aren't included.

**Is something wrong or unfair here?** Please [open an issue](https://github.com/isnotnullable/tame/issues),
above all if you wrote one of these launchers.

## TAME's own tests

These are separate tests on the same PC with later development builds, and a stand-in
that writes a line every second. **Don't compare them with the tables above.** The other
launchers were not measured this way.

| TAME, one stand-in server running | Processor, one core | Private memory |
| --- | ---: | ---: |
| Window open, not touched | 0.46% | 4.0 MB |
| Small mouse movements over the log | 1.70% | 3.7 MB |
| Mouse all over the window | 2.10% | 3.7 MB |
| Typing | 1.85% | 4.4 MB |
| Scrolling the log without a break | 8.63% | 4.4 MB |

The first row is from an earlier build than the others.
