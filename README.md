# kt — KAOS Term

`kt` is a simple but effective serial terminal program for Linux and macOS. It
provides an interactive connection to a serial device, with controls for
changing port parameters, sending a break, opening a local shell, and
transferring files.

## History

KAOS Term was written around 1992 by Simon Ford as part of the KAOS Serial Card
project, with input from Mark Fawcett.

It was later modernised by Matt Perkins, and modernised again by Matt Perkins
in 2026 to compile and run on current Linux and macOS systems.

## Building

A C17 compiler and `make` are required. On macOS, install Apple's Command Line
Tools first if necessary:

```sh
xcode-select --install
```

Then build with:

```sh
make
```

This creates the `kt` executable in the project directory. To remove it:

```sh
make clean
```

## Usage

Connect to a serial device by giving either its full path or a short device
name:

```sh
./kt /dev/ttyUSB0
./kt ttyUSB0
```

On macOS, USB serial devices normally appear as `/dev/cu.*`; for example:

```sh
./kt /dev/cu.usbserial-0001
```

For a short name, `kt` tries the name as supplied, `/dev/NAME`, and
`/dev/ttyNAME`.

The default menu escape key is `Ctrl-A`. Press `Ctrl-A`, then one of:

- `X` — exit
- `B` — send a break
- `P` — change speed, character size, parity, stop bits, or flow control
- `H` or `!` — open a local shell
- `S` — send a file with `sx`
- `R` — receive a file with `rz`

Press Enter to leave a menu and return to the connection.

To select a different control-key escape, place it before the device:

```sh
./kt ^X /dev/ttyUSB0
```

## Serial devices and permissions

On many Linux distributions, serial devices are owned by the `dialout` group.
If opening the device reports `Permission denied`, add your user to that group
and then log out and back in:

```sh
sudo usermod -aG dialout "$USER"
```

USB serial adapters commonly appear as `/dev/ttyUSB0` or `/dev/ttyACM0`.
Stable device names may also be available under `/dev/serial/by-id/`.

On macOS, you can list likely serial devices with `ls /dev/cu.*`. Prefer the
`cu.*` device for an outgoing terminal connection; its matching `tty.*` device
is intended for incoming connections.

## File transfers

The send and receive commands invoke the external `sx` and `rz` programs.
These are commonly provided by the `lrzsz` package and are optional unless
file transfer is needed.
