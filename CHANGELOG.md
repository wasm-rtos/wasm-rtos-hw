# Changelog

## Unreleased

- **Three folders, by who includes what**: `include/` is all a board or a
  host includes (`hw.h`, `hw_driver.h`, `hw_host.h`, `hw_host_single.h`,
  from `single/`); `source/` the devices, built and never included, with
  their own `hw_internal.h` and `hw_isr.h`; `program/wasm-rtos-hw.h` (was
  `include/`) what programs include. Builds take `source/*.c` and
  `-I include`. `hw_driver.h` no longer brings `hw_internal.h` and
  `hw_isr.h` with it: drivers of one's own see only the public headers.
  Nothing else changed: names, the ABI, the object code.

- **Helpers for chips and buses move to wasm-rtos-libraries**
  (`devices/wasm-rtos-devices.h`): `wr_i2c_write`, `wr_i2c_read`,
  `wr_i2c_write_read`, `wr_spi_write`, `wr_spi_transfer`,
  `wr_uart_write_all`, `wr_ws2812_show`, `wr_nec_encode`, `wr_nec_decode`,
  `wr_onewire_crc8`, `wr_onewire_write_read`, `wr_ds18b20_read`. The ABI's
  calls and constants (`WR_NEC_ITEMS`, `WR_NEC_CARRIER_HZ`) stay.
- The devices of wasm-rtos as a library of their own (wasm-rtos decision
  14): moved out of the kernel with the prefix `hw_`, nothing they do
  changed. What they need from an operating system is `hw_host.h`.
- Each layer holds what is its own (wasm-rtos decision 15):
  - `hw_driver_resolve` binds the devices' imports for `wm_instantiate`;
    `hw_driver_find_call`, `hw_abi_module` and `hw_signature` for a host
    that makes its functions itself.
  - `include/wasm-rtos-hw.h`: the program's header for the devices.
  - `single/`: a simple host, programs one at a time with no scheduler,
    tested in CI (`test/single`); the mini OS built on it is in
    wasm-rtos-examples. The devices build for an ATmega328P in CI.
  - `HW_HAS_SYSTEM=0` leaves saving the system out of every driver.
  - `hw_isr.h`: one layer for what interrupt handlers set, also on AVR
    (no 32-bit atomics there), instead of five copies.
  - The public API at 1.0 in `docs/api-1.0.txt`, checked in CI: names
    are only added.
