# Porting the devices

How to give programs the devices of a board: pins, displays, input devices,
buses, analog inputs and outputs, PWM, serial ports, pulse trains, 1-Wire and
counters. The [README](../README.md) has the overview and the limits; `hw.h`
and `hw_driver.h` document every call. The clock, paging, program output,
snapshots and deep sleep belong to the operating system (the wasm-rtos
kernel's `docs/porting.md`).

A board gives its ports and devices as parts in one list (the README's "A
board as parts"): each a constant structure whose first field is its kind,
the list pointers to them. The structures below go in that list.

## GPIO

The library lends pins to programs by name and drives them through a GPIO
port: an object (the engine's `WmObject`) whose methods `configure`,
`write` and `read` take one pin number of the chip as their first argument
(`HW_GPIO_CONFIGURE`, `HW_GPIO_WRITE`, `HW_GPIO_READ`), native functions
or a .wasm module's exports (`wm_object_wasm`).
List the pins of the device profile once; a program then opens `"led"`
on every board that has one.

```c
static const WmMethodCall pins[] = { board_configure, board_write, board_read };
static const WmObject gpio = { &hw_gpio_port, pins };
static const HwPin led = { &hw_pin, "led", 2, HW_GPIO_CAN_OUTPUT, HW_GPIO_ACTIVE_LOW };
static const HwPin button = { &hw_pin, "button-a", 0, HW_GPIO_CAN_INPUT | HW_GPIO_CAN_PULL_UP | HW_GPIO_CAN_EDGES, 0 };
static const WmPart* const board[] = { &gpio.part, &led.part, &button.part };

void IRAM_ATTR button_isr(void) { hw_gpio_edge(0, HW_GPIO_EDGE_FALLING); }
```

`configure` gets the physical mode and the edges to report; the interrupt
handler only calls `hw_gpio_edge`, which counts and is safe there, and the
next scheduling decision (`hw_drivers_poll`) wakes the program waiting for that pin. A program owns a
pin until it closes it or ends, even by a trap; the library then configures
it as an input without pulls.

## Display

List each display of the device profile with its size, shape, pixel
formats and density, and draw through a display port. The library checks
every call, so `write` only ever gets a whole rectangle inside the display
in a format it accepts; the pixels are the program's buffer (or the library's
copy of it, when the program's memory is paged) and are valid during the
call. `fill` and `flush` are optional: without `fill`, or
when it returns `-WM_EUNSUPPORTED` for a display or format, the library
writes rows, and `flush` is for displays that buffer (e-paper, a frame
sent whole).

```c
static const WmMethodCall lcd_calls[] = { lcd_write, lcd_fill, NULL, lcd_backlight };   /* no flush */
static const WmObject display = { &hw_display_port, lcd_calls };
static const HwDisplayInfo round_lcd = {
    .width = 240, .height = 240, .shape = HW_DISPLAY_ROUND, .format = HW_DISPLAY_RGB565, .dpi = 260,
    .formats = HW_DISPLAY_FORMAT_BIT(HW_DISPLAY_RGB565), .has_brightness = 1, .brightness = 200,
};
static const HwDisplay main_display = { &hw_display, "main", 0, &round_lcd };
```

A port converts to the panel's own order, such as big-endian RGB565 over SPI.

## Input

List the input devices of the device profile and report what happens;
the library queues events for the program that owns each device and makes
long presses and key repeat from the timings given, so they feel the same in
every program. Keys use the Linux input event codes.

```c
static const HwInputInfo bezel = { .kind = HW_INPUT_ROTARY, .steps_per_turn = 24 };
static const HwInputInfo buttons = { .kind = HW_INPUT_BUTTONS, .long_press_ms = 600 };
static const HwInput bezel_input = { &hw_input, "bezel", 0, &bezel };
static const HwInput buttons_input = { &hw_input, "buttons", 1, &buttons };

hw_input_rotate(0, 7 /* REL_DIAL */, -1);      /* one detent counter-clockwise */
hw_input_key(1, 158 /* KEY_BACK */, 1);        /* pressed */
```

Report from the context that schedules (`hw_drivers_poll`); an interrupt handler
should only note what happened (as with `hw_gpio_edge`) and let the main
loop report it.

## Buses

List the I2C and SPI buses of the device profile with their speed and
move bytes through a port. The library lends devices on them to programs,
checks every transaction and drives SPI chip selects through the GPIO port,
so the port gets whole transactions, one call each: a list of ops with the
program's buffers (or the library's copies of them, when the program's
memory is paged), valid until the transaction ends. A port is an object
(`wm.h`, `WmObject`) whose `transaction` method takes the bus, what the
bus needs, the count and the ops array. A trace hook sees every finished
transaction, for logs and bus analyzers.

```c
static int64_t board_i2c_transaction(const WmObject* self, uint32_t method, const uint32_t* args)
{
    uint32_t bus = args[0], address = args[1], hz = args[2], count = args[3];
    const HwI2cOp* ops = wm_args_pointer(args + 4);
    return i2c_run(bus, address, hz, ops, count);
}
static const WmMethodCall i2c_calls[] = { board_i2c_transaction, NULL };
static const WmObject i2c = { &hw_i2c_port, i2c_calls };
static const HwI2cBus i2c0 = { &hw_i2c_bus, "i2c0", 0, 400000 };
static const WmMethodCall spi_calls[] = { board_spi_transaction, NULL };   /* synchronous: no finish */
static const WmObject spi = { &hw_spi_port, spi_calls };
static const HwSpiBus spi0 = { &hw_spi_bus, "spi0", 2, 40000000 };
static const HwPin lcd_cs = { &hw_pin, "lcd-cs", 5, HW_GPIO_CAN_OUTPUT, 0 };
static const HwBusTracer tracer = { &hw_bus_tracer, log_transaction, NULL };
```

An I2C port returns `-WM_ENACK`, `-WM_EBUS` or
`-WM_ETIMEOUT` as the bus reports them; programs get `-WR_ENACK`,
`-WR_EBUS` and `-WR_ETIMEOUT`.

A port with DMA starts the transfer and returns `-WM_EINPROGRESS`; only the
calling program waits, the others run. The interrupt at the end of the
transfer calls `hw_bus_complete(kind, bus, status)`, which only records it;
the next scheduling decision raises chip select, traces the transaction and wakes
the program. Until then the buffers belong to the port: the library does not
swap the program out, and before it pauses, cancels or ends the program it
calls the port's `finish`, which returns once the transfer is over and
reported.

```c
static int64_t lcd_spi_transaction(const WmObject* self, uint32_t method, const uint32_t* args)
{
    start_dma(args[0], args[1], args[2], wm_args_pointer(args + 4), args[3]);   /* ops and buffers stay valid */
    return -WM_EINPROGRESS;
}

void IRAM_ATTR spi_dma_done_isr(void) { hw_bus_complete(HW_BUS_SPI, 2, 0); }
static int64_t lcd_spi_finish(const WmObject* self, uint32_t method, const uint32_t* args)
{
    wait_for_dma_done(args[0]);
    return 0;
}
```

A bus port can also be a .wasm module (`wm_object_wasm`), loaded from
flash or an SD card: list it through `HwBusWasmPort`. Its memory is its
own, so pointers mean nothing there: it gets each transaction laid out in
one buffer, the ops as records the way programs write them (an address is
an offset in the buffer), then their bytes. What it reads it writes where
its op points in the buffer; the library copies that back. It never works
in the background.

```c
static WmWasmObject sd_spi;   /* wm_object_wasm(&sd_spi, &hw_spi_port, instance, runtime) */
static const HwBusWasmPort spi = { &hw_bus_wasm_port, &sd_spi.object };
```

## Analog inputs, PWM and serial ports

```c
static const WmMethodCall adc_calls[] = { board_adc_read, board_adc_read_mv };   /* read_mv may be NULL */
static const WmObject adc = { &hw_adc_port, adc_calls };
static const HwAdcInfo pot = { .resolution_bits = 12, .full_scale_mv = 3300 };
static const HwAdcChannel a0 = { &hw_adc_channel, "a0", 6, &pot };

static const WmMethodCall pwm_calls[] = { ledc_start, ledc_set_duty, ledc_set_frequency, ledc_stop };
static const WmObject pwm = { &hw_pwm_port, pwm_calls };
static const HwPin led = { &hw_pin, "led", 2, HW_GPIO_CAN_OUTPUT | HW_GPIO_CAN_PWM, HW_GPIO_ACTIVE_LOW };

static const WmMethodCall uart_calls[] = { uart_configure, uart_write, uart_close };   /* close may be NULL */
static const WmObject uart = { &hw_uart_port, uart_calls };
static const HwUart uart1 = { &hw_uart, "uart1", 1, 921600 };

void IRAM_ATTR uart1_rx_isr(void) { hw_uart_receive(1, fifo, count); }
void IRAM_ATTR uart1_tx_isr(void) { hw_uart_writable(1); }
```

Each port is an object (the engine's `WmObject`): its methods read their
arguments from an array of cells and return their answer (hw.h lists
them). Bytes are a buffer (`b` in a signature): a pointer
(`wm_args_pointer`) and a length. A PWM port gets the duty on the pin, 0 to 65535, after the library has
applied the board's and the program's inversion; it scales to its own
resolution and may round the frequency, reporting what it set. A UART
port's `write` takes what fits in its send buffer and returns how many
bytes; when room comes back it calls `hw_uart_writable`. Received bytes go
to `hw_uart_receive`, errors to `hw_uart_error`; all three are safe in an
interrupt handler.

## Pulse trains

Pins with `HW_GPIO_CAN_PULSE` can send and capture timed pulse trains
through a pulse port backed by hardware made for it: the ESP32's RMT, the
RP2040's PIO, a timer with DMA. Items are a level bit and nanoseconds; the
port rounds to its tick (its `resolution`). `send_bits` encodes bytes bit by
bit on the fly, as an RMT bytes encoder does, so 300 addressable LEDs take
900 bytes, not 28 KB of items. Like background bus transfers, the port may
return `-WM_EINPROGRESS` and report the end with `hw_pulse_complete`
(interrupt-safe); `finish` must end the work at once, and `receive` times
its own timeout. The buffers it keeps past `-WM_EINPROGRESS` are a native
port's: a .wasm port has its copies only during the call, so it ends its
work there.

```c
static const WmMethodCall rmt_calls[] = { rmt_configure, rmt_send, rmt_send_bits, rmt_receive,
                                          rmt_finish, rmt_release, rmt_resolution /* 25 ns at 40 MHz */ };
static const WmObject rmt = { &hw_pulse_port, rmt_calls };
static const HwPin strip = { &hw_pin, "strip", 18, HW_GPIO_CAN_OUTPUT | HW_GPIO_CAN_PULSE, 0 };
static const HwPin ir_in = { &hw_pin, "ir-in", 19, HW_GPIO_CAN_INPUT | HW_GPIO_CAN_PULSE, 0 };
```

## 1-Wire

A 1-Wire port gets the same whole transactions, with ops for resets, bytes,
single time slots and the strong pull-up of parasite power: what the
ESP32's RMT, a UART wired for 1-Wire or a DS2482 bridge can do. For a
program's device the library puts the reset and match ROM in front. Searches
run in the library with the port's `triplet` (one search step: two reads and
the write chosen, as a DS2482 does it in hardware), or with single time
slots when the port has none. A port that cannot drive the line high
returns `-WM_EUNSUPPORTED` for power ops; no presence pulse is
`-WM_ENACK`.

```c
static const WmMethodCall onewire_calls[] = { board_onewire_transaction, board_onewire_triplet, NULL };
static const WmObject onewire = { &hw_onewire_port, onewire_calls };
static const HwOneWireBus ow = { &hw_onewire_bus, "gpio4", 4 };  /* Arduino's OneWire(4) finds it by the pin's name */
```

## Analog outputs

List each converter output with its resolution and full-scale voltage;
the port switches it on, writes raw values the library has checked and
switches it off. List an output under its pin's GPIO name and the
library takes the pin while a program uses the output.

```c
static const WmMethodCall dac_calls[] = { board_dac_start, board_dac_write, board_dac_stop };
static const WmObject dac = { &hw_dac_port, dac_calls };
static const HwDacInfo esp32_dac = { 8, 3300 };
static const HwPin gpio25 = { &hw_pin, "gpio25", 25, HW_GPIO_CAN_ALL, 0 };
static const HwDacChannel dac1 = { &hw_dac_channel, "gpio25", 1, &esp32_dac };
```

## Counters

Pulse counters and quadrature encoders are hardware units the platform
registers by name and kind: the ESP32's PCNT, an STM32 timer in encoder
mode, an RP2040 PIO program. The port starts a unit in a mode with a glitch
filter, reads and sets the count (extending a 16-bit counter to 32 bits on
its overflow interrupt) and stops it. With `watch` the port arms the
hardware's compare or limit events and calls `hw_counter_event` from the
interrupt when the count leaves a program's window; without it the library
reads watched counters every `HW_COUNTER_POLL_MS`.

```c
static const WmMethodCall pcnt_calls[] = { pcnt_start, pcnt_read, pcnt_write, pcnt_watch, pcnt_stop };
static const WmObject pcnt = { &hw_counter_port, pcnt_calls };
static const HwCounterInfo encoder = { HW_COUNTER_QUADRATURE, 40000000 };
static const HwCounter enc0 = { &hw_counter, "enc0", 0, &encoder };
```

## Drivers of your own

A driver of your own is a `HwDriver`: the calls of its interface
(`wasm-rtos:kernel/<name>@1.<minor>.0`), and what the library asks of it when
a program's handle closes, for `wait.any`, on every scheduling decision, when
the clock moves, when a task must be done with the device, and at shutdown.
It is a part too (`hw_driver` as its first field), listed with the board. For deep sleep it gives `save` and `restore`:
it writes, by name, what each task holds and how it is set up, and after the
sleep sets it up again and says what became of each with
`hw_host_system_device` (the operating system then maps the programs' handles); without
them, a program holding one of its devices cannot be saved.

## An operating system of your own

The devices need from the operating system only what `hw_host.h` declares:
the calling program, its memory, waiting, time, handles and saving the
whole system. The wasm-rtos kernel implements it; a scheduler of your own
that implements the same functions and calls `hw_drivers_poll` before each
scheduling decision (and the other `hw_drivers_*` when its clock moves, a
task ends and at shutdown) gets every device and port here as they are.

Device imports are bound by `hw_driver_resolve` (a `WmResolver` on the
default engine): a host chains it after its own calls. Listed as a part,
`hw_driver_imports` binds them instead through `wm_host_imports_resolve`,
each call made in the engine of the program's store. Handles are the
host's (`hw_host_handle_*`), and `handle.close` and `wait.any` are the
host's calls too, since they take any handle.

### The simple host

`single/hw_host_single.c` implements `hw_host.h` for programs run one at a
time: a wait polls the drivers (`hw_drivers_time`, `hw_drivers_poll`) and
calls the host's `idle` until the device answers or the time is up; it has
its own handle table (`HW_SINGLE_HANDLES`, 16) and gives `handle.close` and
`wait.any` through `hw_single_resolve`. Build the devices with
`-DHW_HAS_SYSTEM=0`: it saves no system. The mini-os example of
wasm-rtos-examples is the whole of a system with it.

### Interrupt handlers

A port's interrupt handler calls the library (`hw_gpio_edge`,
`hw_uart_receive` and the others), which records it in values of
`source/hw_isr.h`: C11 atomics where the compiler has them, a section with
interrupts off on AVR. A port with another way to keep its handlers out
defines `HW_ISR_ENTER()` and `HW_ISR_EXIT()`.

## Registry lifetime

The driver registry holds the installed drivers and the host functions
created while resolving their calls. Its shutdown releases those
functions before shutting the drivers down. Bus kinds and the trace
callback belong to the bus registry. Detaching a trace part clears the
trace only if that part's callback and context are current.
