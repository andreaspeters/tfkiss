# tfkiss

`tfkiss` is a TNC/KISS emulator derived from TheFirmware. It provides a
serial or Bluetooth RFCOMM KISS transport, local console and socket access,
and optional AXIP routing. This version is maintained for current 64-bit
systems and is built **exclusively with CMake**.

## Requirements

- CMake 3.16 or newer
- A C compiler with C17 support
- X11 development libraries (optional; enables the system-tray icon)
- BlueZ development headers on Linux when Bluetooth support is enabled
  (enabled by default on Linux)

## Build and test

Configure out of tree, build, and run the test suite:

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

If BlueZ development headers are unavailable, disable Bluetooth explicitly:

```sh
cmake -S . -B build -DTFKISS_ENABLE_BLUETOOTH=OFF
cmake --build build
```

There is no GNU Configure, Autoconf, Automake, or Makefile build path.

### CMake options

| Option | Default | Description |
| --- | --- | --- |
| `TFKISS_ENABLE_BLUETOOTH` | `ON` on Linux | Bluetooth RFCOMM support |
| `TFKISS_ENABLE_XPID` | `OFF` | Changeable PID support |
| `TFKISS_ENABLE_FLEXNET` | `OFF` | FLEXNET frame decoding |

With `-DTFKISS_ENABLE_TRAY=ON` and X11 development libraries installed, tfkiss
adds a small system-tray icon when `DISPLAY` is available. Clicking the icon
requests an orderly shutdown. Headless and console operation does not depend
on X11. The default is `OFF` so minimal/server builds remain dependency-free.

Example with optional serial features:

```sh
cmake -S . -B build \
  -DTFKISS_ENABLE_XPID=ON
```

## Install

The default installation prefix is `/usr/local`:

```sh
sudo cmake --install build
```

Choose another prefix while configuring:

```sh
cmake -S . -B build -DCMAKE_INSTALL_PREFIX=/opt/tfkiss
cmake --build build
cmake --install build
```

A package build can be staged without root privileges:

```sh
DESTDIR="$PWD/stage" cmake --install build
```

The executable is installed below `sbin`, documentation below
`share/tfkiss`, and the example AXIP route configuration as
`share/tfkiss/conf/tfkiss.cfg`.

## Configuration and operation

All tfkiss settings are passed on the command line. `tfkiss.ini`, `.par`,
and `.pid` files are neither required nor created.

```sh
./build/src/tfkiss --help
./build/src/tfkiss --version
```

Common invocations:

```sh
# Local console with a serial KISS TNC
./build/src/tfkiss -t -d /dev/ttyUSB0 -b 9600

# Kantronics All Mode KAM (default serial speed: 9600 baud). If the KAM
# requests a callsign at boot, tfkiss answers N0CALL; set the real station
# ID later from the KISS console (ESC I).
./build/src/tfkiss -t --kantronics-kam -d /dev/ttyS0

# Select the HF radio channel on a dual-port KAM
./build/src/tfkiss -t --kantronics-kam --kantronics-kam-port 2 -d /dev/ttyS0

# Local console through Bluetooth RFCOMM
./build/src/tfkiss -t -bt 00:11:22:33:44:55

# Unix-domain socket service
./build/src/tfkiss -s /run/tfkiss.sock

# AXIP only, with an explicit route configuration
./build/src/tfkiss --kiss-active 0 --axip-active 1 -a /etc/tfkiss.cfg

# Diagnostic output; socket mode stays in the foreground
./build/src/tfkiss --debug -s /run/tfkiss.sock
```

`-t` selects the local console. In that mode, `Ctrl-C` performs an orderly
shutdown and `Ctrl-Z` uses normal shell job control. It can be combined with
socket mode (`-s` or `--extsocket`); input and output are then available on
both the local console and the connected socket client.

AXIP support is always compiled in and is enabled at runtime with
`--axip-active 1`. An AXIP route configuration supplied by `-a FILE` is then
required; `examples/tfkiss.cfg` is the supplied template.

`--pakratt232` enables AEA PK-232 host mode. It uses 9600 baud unless a
separate `-b BAUD` option is supplied.

`--kantronics-kam` enables the classic Kantronics All Mode KAM startup
handshake and KISS channel handling. For firmware 6.x, tfkiss selects KISS
using `INTFACE KISS` followed by `RESET`; older firmware can use `KISSMODE ON`
and `RESET`. The default serial speed is 9600 baud; override it with `-b BAUD`
when the TNC's `ABAUD` setting differs. The client probes for the command
prompt, and responds to the documented autobaud prompt. If the KAM then
requests a callsign, tfkiss answers with the fixed placeholder `N0CALL` so
startup never aborts; set your real station ID later from the KISS console
with the TheFirmware `I` command (ESC I). Startup detects command, host, or
pre-existing KISS mode automatically. When the initial command probe is silent,
tfkiss sends the documented KISS exit sequence and only continues setup if the
KAM returns a command prompt. If neither probe yields a known state, tfkiss
holds KISS parameter and data frames rather than assuming a mode.
`--kantronics-kam-port N`
selects the KAM radio channel (0-15; channel 2 is the HF port on dual-port
KAMs). On shutdown it sends the KISS exit frame to return the TNC to command
mode. This option targets the classic All Mode KAM and is not the KAM XL
`INTFACE KISS` setup procedure.

For the complete option reference, including KISS framing, directories,
logging, and full-duplex DAMA configuration, use `tfkiss --help`.

## License and provenance

The project is based on the historic tfkiss/TheFirmware sources from
NORD><LINK. License and historical attribution texts are included in the
`doc/` directory.
