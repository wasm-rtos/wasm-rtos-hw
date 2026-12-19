# Experiments

What was tried on the devices and dropped, with its numbers, so nobody
tries it again without knowing. [decisions.md](decisions.md) says what
was kept and why.

## Bus ports called once per op

**Rejected (decision 1).** The I2C, SPI and 1-Wire ports as objects with
one method per kind of op (write, read, transfer, delay; a start before
the ops), the library calling the port once for each op of a
transaction, and the trace as an object told each op. Its reason: a
method's buffer may not hold addresses (vm decision 69), so a call per op
let each op's bytes be a plain buffer. All tests passed (the eight bus
tests 141 → 145 PASS).

It was slower and bigger. On the computer, ns per transaction:

| | Struct port | A call per op |
|---|---:|---:|
| SPI, 3 ops | 5 | 9.6 |
| SPI, 3 ops, traced | 5.7 | 15 |

Code: +893 bytes on Cortex-M4, +2,308 on AVR. The loss came from the
number of calls, not from objects: the same objects called once a
transaction cost about 1 ns more than the struct port.

## Telling a .wasm port by a field of `WmObject`

**Rejected on paper (decision 1).** A field `own_memory` in `WmObject`,
1 for a .wasm module's object, so that the library would lay out the
transaction for it. It was built in the engine and its test passed, but
every native object written `{&kind, calls}` (about ninety in the
repositories) then warns of a missing field under `-Wextra`, which the
builds treat as an error, and each costs 4 bytes of flash on 32-bit
chips. A part of its own (`hw_bus_wasm_port`) says the same and costs
nothing unless listed.

## The layout of each bus's ops in its kind

**Moved (decision 1).** Each bus kind with a function that says which
bytes its ops point at, for the .wasm layout. Being in the kind, it was
linked wherever the bus is, .wasm port or not: 364 bytes on AVR (the
three functions). In `bus.c` beside the layout it is linked only with
`hw_bus_wasm_port`; what is always linked went from +809 to +436 bytes
on AVR, and from +204 to +28 on Cortex-M4.
