# Decisions

Why the devices are built as they are: what was decided, why, what was
considered and what was measured. Rules are in the project's AGENTS.md;
what was tried and dropped is in [experiments.md](experiments.md). The
engine's decisions (wasm-rtos-vm `docs/decisions.md`) are named "vm
decision N".

## 1. A bus port is an object called once a transaction

**Decided.** The I2C, SPI and 1-Wire ports are objects (vm decision 68),
as every other port already was. Each has a `transaction` method that
gets a whole transaction in one call: the bus, what the bus needs (the
address, or the mode and frequency), the count and the ops array. A
native port gets the library's array as before; nothing is copied. A
.wasm module's port is listed through a part of kind `hw_bus_wasm_port`
and gets the transaction laid out in one buffer: the ops as records, in
the form programs already write them, each address an offset in the
buffer, then the bytes; what it reads is copied back after the call.

**Why.**

- *One mechanism.* The buses were the last ports that were a structure of
  function pointers. As objects they are what every port is, native or a
  .wasm module from flash or an SD card, which is the point of parts on a
  board short of flash.
- *A transaction, not an op.* A bus layer that crosses a boundary (a
  driver, another memory) takes a transaction of ops in one call; the
  ops of one transaction belong together (a repeated start, a chip select
  held), and each crossing costs. A call per op was built and measured,
  and lost (experiments.md, "Bus ports called once per op").
- *Addresses inside records.* A .wasm port's memory is its own, so the
  ops' addresses mean nothing there. The Component Model's canonical ABI
  would lower a `list<record>` with an allocation per list in the module;
  it was measured for every object and rejected (vm experiments.md, "A
  .wasm object as the canonical ABI"). The layout here is the buffer of
  vm decision 69 with offsets in place of addresses, so the module needs
  nothing but `cabi_realloc` for its area.
- *Where the layout lives.* Only the devices have records that point at
  bytes, so the layout is in `bus.c`, once for the three buses. When
  another brick needs it, it moves down into the engine.
- *A part says the port is a .wasm module.* The library must know which
  form a port takes. A field in `WmObject` would have changed every native
  object (about ninety in the repositories, written `{&kind, calls}`) and
  cost 4 bytes of flash each on 32-bit chips; a part of its own costs
  nothing unless it is listed, and then it links the layout too.

**Measured.** On the computer (-O2, a port that does nothing, the best of
five runs of two million transactions), ns per transaction:

| | Struct port | Object, native | Object, .wasm |
|---|---:|---:|---:|
| SPI, 1 op | 5.8 | 7.3 | 293 |
| SPI, 3 ops | 5.3–5.8 | 6.5–7.4 | 476 |
| I2C, 2 ops | 6.0–6.5 | 7.1–7.9 | |
| 1-Wire, 3 ops | 7.4–7.9 | 8.6–9.0 | |

The native port costs about 1 ns more a transaction: its arguments go
through cells (`args`) rather than registers, as with every object.

Code of `bus.c`, `spi.c`, `i2c.c` and `onewire.c` (-Os), bytes:

| | Before | Always | With `hw_bus_wasm_port` listed |
|---|---:|---:|---:|
| Cortex-M4 | 5,850 | 5,878 | +800 |
| Xtensa | 6,912 | 6,953 | +796 |
| RISC-V | 8,018 | 8,018 | +944 |
| AVR | 12,528 | 12,964 | +1,745 |

RAM: the registry of .wasm ports, 16 bytes on 32-bit chips, 8 on AVR.

Checks: the full test suite (1811 PASS), and under ASan and UBSan with
one failure that main has too (`instance_fail`, memory left after three
failed creations); the examples; `test/port_wasm` drives the spi driver through a native port and
a .wasm one, with the same results and state, and fails when the .wasm
port is attached without `hw_bus_wasm_port`. Not measured on boards yet.
