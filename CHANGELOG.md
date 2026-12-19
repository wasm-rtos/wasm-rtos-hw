# Changelog

## Unreleased

- **The bus ports are objects, one call a transaction**: `hw_i2c_port`
  and `hw_spi_port` name `transaction` `i(iiiiB)` (bus, the address or the
  mode, the frequency, the count, the ops array) and `finish` `v(i)`;
  `hw_onewire_port` names `transaction` `i(iiB)`, `triplet` `i(ii)` (it
  answers the three bits) and `finish` (`HW_SPI_PORT_TRANSACTION`…). A
  native port gets the library's ops array, as before. A .wasm module's
  port is listed through `HwBusWasmPort` (kind `hw_bus_wasm_port`) and
  gets the transaction laid out in one buffer: the ops as programs write
  them, each address an offset in the buffer, then the bytes; what it
  reads is copied back. Not listed, that code is not linked.
  `HwI2cPort`, `HwSpiPort` and `HwOneWirePort` are gone. Why: decision 1.
  `test/port_wasm` drives the spi driver through a native and a .wasm
  port.

- **The display and pulse ports are objects** (wasm-rtos-vm decisions 68
  and 69): `hw_display_port` names `write` `i(iiiiiib)` (the pixels as a
  buffer), `fill` `i(iiiiiii)`, `flush` `i(i)` and `set_brightness`
  `i(ii)`, the last three may be NULL (`HW_DISPLAY_WRITE`…);
  `hw_pulse_port` names `configure` `i(ii)`, `send` `i(ibi)` (the items as
  bytes), `send_bits` `i(ibiiii)` (the four times as numbers), `receive`
  `i(iBii)` (it answers how many items it wrote), `finish` and `release`
  `v(i)`, and `resolution` `i()` in place of `resolution_ns`
  (`HW_PULSE_PORT_CONFIGURE`…; `HW_PULSE_RECEIVE` is the open flag).
  `HwDisplayPort` and `HwPulsePort` are gone. `test/port_wasm` drives both
  drivers through a native and a .wasm port.

- **The uart port is an object** (wasm-rtos-vm decision 69): `hw_uart_port`
  names `configure` `i(iii)`, `write` `i(ib)` (the bytes as a buffer) and
  `close` `v(i)`, which may be NULL (`HW_UART_CONFIGURE`…); configure
  answers the baud it set, write how many bytes it took. `HwUartPort` is
  gone. `test/port_wasm` drives the uart driver through a native and a
  .wasm port, which gets the bytes in its own memory.

- **Ports are objects** (wasm-rtos-vm decision 68): the kinds
  `hw_gpio_port`, `hw_adc_port`, `hw_dac_port`, `hw_pwm_port` and
  `hw_counter_port` name their methods (`HW_GPIO_CONFIGURE`,
  `HW_ADC_READ`…), and a port is a `WmObject`, native or made of a .wasm
  module's exports with `wm_object_wasm`; a method a port may lack is
  NULL in either. `HwGpioPort`, `HwAdcPort`, `HwDacPort`, `HwPwmPort`
  and `HwCounterPort` are gone. `test/port_wasm` drives the gpio driver
  through both.

- **Ports and devices are the default engine's**: every kind of the
  devices is marked `default_engine` (wasm-rtos-vm decision 67), so
  another engine refuses it before it replaces a port or registers a
  device for all. A port's detach clears only the port that part set: a
  port attached since stays. `test/single` detaches an older port after
  the board's, `test/imports` checks a second engine's refusal.

- **Device imports in the program's engine**: the part `hw_driver_imports`
  (a `WmHostImports`) binds a program's device calls with
  `wm_host_function_shared_in` in the engine of its store;
  `hw_driver_resolve` keeps its path on the default engine.
  `hw_signature` reads as `wm_signature` does. A refused part fails in the
  engine it attaches to (wasm-rtos-vm decision 65).
  `test/imports` checks both paths on the public API: two engines of
  `wm_engine_new`, each binding the call in its own memory and freed with
  it, and the default engine through `hw_driver_resolve` and the part.

- **Parts' kinds have `first`** (wasm-rtos-vm decision 38): every kind sets
  it, 0; the engine attaches allocators first wherever they are listed.

- **Errors are the engine's codes** (wasm-rtos-vm decision 37): `HwStatus` is
  gone, every call and port returns 0 or `-WM_E...`; the devices' reasons are
  0x1000 on (`hw_reasons.def`), their texts the part `hw_error_texts`. A device
  taken by another is `-WM_EINUSE`; programs see what they saw.

- **A board as parts** (the engine's parts, `wm.h`): every port and what
  is on it is a part — a constant structure whose first field is its kind,
  the board a list of pointers to them, the same in C and C++. The ports
  (`HwGpioPort`…`HwPulsePort`) have that field first; what is on them is
  `HwPin`, `HwDisplay`, `HwInput`, `HwI2cBus`, `HwSpiBus`, `HwOneWireBus`,
  `HwAdcChannel`, `HwDacChannel`, `HwUart`, `HwCounter`; a bus trace is
  `HwBusTracer`, a driver of the host's own a `HwDriver` with `hw_driver`.
  A port can be detached. The calls they replace (`hw_*_port_set`,
  `hw_*_add*`, `hw_driver_add`, `hw_bus_trace_set`) are no longer public.
  Each driver's file holds its kinds; the library's own state types are
  `*State`. `hw.h` includes `wm.h` and declares its names `extern "C"`
  for C++ itself. The simple host lists its board.

- **Buses: a file for each kind, and only the kinds a board adds** (the
  public API and the ABI unchanged): `bus.c` (1988 lines) is now `bus.c`,
  what every bus shares, and `i2c.c`, `spi.c`, `onewire.c`, each a kind
  whole — its port, buses, devices, the checks of its transactions, its
  part of a saved system and the interface programs import. A kind
  describes itself to the shared code once, in flash (`HwBusKind`: its
  buses and devices, the sizes of its ops, the port's transaction and
  finish, how a program's op is read, its device's own fields in a saved
  system), and comes in with its first bus; a bus knows its kind, so the
  shared code has no branch for any of them, and `hw_bus_complete` finds
  a bus through the kinds that have buses. A device starts with what all
  devices have (`HwBusDevice`: bus, owner); finding it, its handle,
  saving and restoring it and a program's transaction are written once.
  A program's ops are read straight into the bus's own copy, without a
  copy on the stack. A firmware with I2C alone no longer carries the
  state of SPI and 1-Wire (440 bytes of RAM). Code: Xtensa 2150 bytes
  smaller, Cortex-M4 1670; RAM 52 bytes less; a program's transaction
  takes 190-270 bytes less stack; the same speed.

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
