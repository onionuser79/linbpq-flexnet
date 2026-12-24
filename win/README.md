# Windows build (LinBPQ.exe)

Cross-compiles **LinBPQ for Windows** — the 32-bit console program upstream
distributes as `LinBPQ.exe` — with FlexNet, using
[mingw-w64](https://www.mingw-w64.org/) on Linux or macOS. No Windows
machine or Visual Studio is needed to build it.

> **Status: in production use.** The Windows build compiles the same
> FlexNet code as the Linux build. Since 2026-10-08 (v2.6.0) it has run a
> production node continuously, through every release up to v2.13.0,
> with FlexNet links over AXUDP and over KISS on serial COM ports to
> (X)Net and LinBPQ neighbours. No autostart is provided: where the KISS
> COM ports go through a serial port splitter, start LinBPQ by hand once
> the splitter is confirmed running. From the release after v2.13.0 the
> debug build rotates its `flexnet_axudp.log` itself (`FLEXNETLOGSIZE`,
> `FLEXNETLOGKEEP`), so it can run for long periods; up to v2.13.0 it is
> not rotated, so prefer the release build, which writes no trace at all.

## Requirements

| Host | Install |
|---|---|
| macOS | `brew install mingw-w64` |
| Debian / Ubuntu | `sudo apt install gcc-mingw-w64-i686 binutils-mingw-w64-i686 curl perl` |

Plus `git`, and a clone of this repository with upstream LinBPQ as the
`upstream` remote:

```bash
git clone https://github.com/onionuser79/linbpq-flexnet.git
cd linbpq-flexnet
git remote add upstream https://github.com/g8bpq/LinBPQ.git
git fetch upstream
```

## Build

```bash
win/build-win.sh                                    # standard
EXTRA_CFLAGS=-DFLEXNET_PROD=1 win/build-win.sh      # silent (recommended for production)
EXTRA_CFLAGS=-DFLEXNET_DEBUG=1 win/build-win.sh     # debug trace
```

The result is `win/build/LinBPQ.exe` (about 2.4 MB). The script prints
the LinBPQ and FlexNet versions it contains, and the number of
`FlexNet: ` console strings — at most 6 on a silent build, as on Linux.

An optional argument selects the LinBPQ revision (default
`upstream/master`). It must be the LinBPQ version named at the top of the
main [README](../README.md); the overlay replaces whole upstream files.

Every run builds from a fresh export, so switching flavour needs no
clean. The first run also downloads and builds three libraries
(about 1 MB of source, checksums pinned); later runs reuse them.

## Install

`LinBPQ.exe` needs only DLLs that ship with Windows 10 and later. Put it
in its own directory next to `bpq32.cfg`, as with upstream's
`LinBPQ.exe`, and run it from there. The FlexNet directives are the same
as on Linux — see the main [README](../README.md#configuration).

Check the version on the node console:

```
V
Version 6.0.26.7 and FlexNet v2.13.0
```

## How it differs from upstream's LinBPQ.exe

Upstream builds `LinBPQ.exe` with Microsoft Visual C++ from
`MailNode.vcxproj`. This build compiles the same source files with the
same definitions (`LINBPQ`, `_USE_32BIT_TIME_T`), except that MQTT is
built in (upstream defines `NOMQTT`), and with three further differences:

- **No structured exception handling.** Visual C++ lets upstream catch a
  crash in some routines, log it and carry on; GCC has no equivalent. A
  fault there ends the process — as it does on Linux, where those
  handlers do not exist either.
- **MQTT is available.** paho.mqtt.c 1.3.14 (async client, plain TCP)
  and jansson 2.14 are built from source and linked statically
  (`PAHO_MQTT_STATIC`); `MQTT=1` / `MQTT_HOST` / `MQTT_PORT` / `MQTT_USER` /
  `MQTT_PASS` in `bpq32.cfg` work as on Linux. `mqtt.c` takes its Linux
  (jansson) JSON path: the Windows branch formats frames without escaping.
- **zlib, libconfig and miniupnpc are rebuilt** from source (1.3.1,
  1.7.3 and 2.2.6) because the Visual C++ libraries upstream ships do not
  link with mingw-w64. libconfig is compiled against its own 1.7 header,
  not the 1.4.9 one upstream bundles: the two lay out `config_t`
  differently. zlib and miniupnpc are ABI-compatible with the bundled
  headers.
- **A handful of declarations are corrected** in the exported copy of
  the upstream sources — places where Visual C++ accepts code that GCC
  rejects. Neither upstream nor this repository is changed.

## Files

| File | Purpose |
|---|---|
| `build-win.sh` | Exports upstream, overlays the FlexNet files, compiles and links |
| `build-deps.sh` | Downloads (checksum-verified) and builds the five libraries (zlib, libconfig, miniupnpc, jansson, paho MQTT) |
| `fixups.sh` | Declaration fixes for GCC; each must match exactly once, so a changed upstream file stops the build with the name of the fix |
| `winshim.h` | Included in every file: maps the exception-handling keywords and one name clash |
| `stdexcept.c` | Replaces upstream's crash handler, which uses Visual C++ inline assembly |

## Known limitations

- The debug build writes its trace to `/tmp/flexnet_axudp.log`, which on
  Windows means `\tmp` on the current drive; create that directory to
  get the log. Size rotation is **not in a released build yet**: it is on
  `main` since commit `0835098` and ships with the release after v2.13.0;
  the v2.13.0 debug binary still grows the file without limit. With
  rotation, a viewer that holds the file open without sharing it makes
  the rotation fail, and the file is then emptied instead
  (`LOG-ROTATE-FAILED`).
