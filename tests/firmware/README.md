# Firmware tests

Compiles the firmware as it is in `stm32/aioc-fw/Src` for this PC and runs it against a
simulated chip and USB host. **No cable or radio is used and no device is opened**, so nothing can
transmit. Needs x86-64 Linux, `gcc` and `make`.

    make                 # build and run
    make V=1             # also show how each known bug fails
    make FILTER=ptt      # only tests with "ptt" in their name

- `PASS`: the firmware does what it should.
- `BUG`: a `KNOWN_BUG` test. It describes correct behaviour that the firmware does not have yet, and
  does not fail the run. Once the firmware is fixed the run fails with "now works": change
  `KNOWN_BUG` to `TEST`.
- `FAIL`: something broke. `make` exits with an error.

Each test runs in its own process, starting from power-on state.

## Hardware safety

`test_safety.c` guards against changes that could harm the radio or the cable:

1. The radio is never left transmitting (random use, repeatable).
2. Transmit time is limited. The firmware has no limit yet, so these are known bugs. The 10 minutes
   in `MAX_KEYED_MINUTES` are a placeholder.
3. PTT1 and serial output, which share a wire on K1 cables, are never on together.
4. Every pin is set up as in the `approved` table. Check the schematics of **all** board versions
   before changing it.
5. Flash is written only by the store command and only in the settings page.
6. Any saved settings still start unkeyed, and firmware update mode still works.

They cannot prove electrical safety. Try changed firmware on the cable alone first, then with the
radio on a dummy load at low power.

## Not covered

- tinyusb is replaced by `sim/tusb.h` and `sim/sim_usb.c`, so the USB configuration descriptor and
  real USB traffic are not tested.
- Interrupts run one at a time. Races between them, timing on the chip and stack use are not tested.
- Analog behaviour, clock setup and the ROM bootloader are not tested.
