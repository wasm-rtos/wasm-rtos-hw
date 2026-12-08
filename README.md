# wasm-rtos-hw

**The devices WebAssembly programs reach: pins, buses, displays, input
devices, analog inputs and outputs, PWM, serial ports, pulse trains, 1-Wire
and counters.** A board registers what it has through small ports; programs
open devices by the names of the board (`"led"`, `"i2c0"`, `"main"`) through
the ABI of devices (`wasm-rtos:kernel/gpio@1.8.0` and the others), one owner
at a time. It is the device layer of
[wasm-rtos](https://github.com/wasm-rtos/wasm-rtos), between the interpreter
([wasm-rtos-vm](https://github.com/wasm-rtos/wasm-rtos-vm)) and the
operating system.

## What makes it different

- **A build carries only what its board has.** A driver joins when the
  board registers its first device; nothing else is linked.
- **Programs never see the chip.** They open `"i2c0"` and address 0x76; on
  an ESP32, a Black Pill or in the browser the same `.wasm` reaches the same
  sensor.
- **Any operating system, or none.** What the devices need from one is
  declared in `hw_host.h` and nothing else: the calling program, its memory,
  waiting, time, handles and saving the whole system. The wasm-rtos kernel
  implements it; a scheduler of your own can too, and `single/` is a simple
  host that runs programs one at a time with no scheduler at all.
- **Binding is the library's.** `hw_driver_resolve` answers a program's
  device imports for `wm_instance_new`; a host adds only its own calls.

## Building

Three folders: `include/` is all a board or a host includes (`hw.h`,
and `hw_driver.h`, `hw_host.h`, `hw_host_single.h` when it uses them);
`source/` is the devices, built and never included; `program/` is what
programs include. Add the sources to your build next to the interpreter:

```sh
cc -std=c11 -I include -I<path to wasm-rtos-vm>/include -c source/*.c
```

With the wasm-rtos kernel nothing more is needed: it has this library as a
submodule in `hw/`.

`HW_HAS_SYSTEM=0` leaves saving the whole system (deep sleep) out of every
driver, for a host that has none.

Programs include [`program/wasm-rtos-hw.h`](program/wasm-rtos-hw.h): the
devices' imports and constants, nothing of an operating system. Helpers for
chips and buses (DS18B20, WS2812, NEC infrared, register reads) are in
[wasm-rtos-libraries](https://github.com/wasm-rtos/wasm-rtos-libraries).

### A mini OS: the interpreter, the devices and the simple host

The [mini-os example](https://github.com/wasm-rtos/wasm-rtos-examples/tree/main/mini-os)
in wasm-rtos-examples runs a program that blinks a pin, waits for a button
and prints through WASI, with no kernel: `hw_single_init`, the board's
ports, `wm_instance_new` in a store with `hw_single_resolve`, and a loop of fuel
slices that calls `hw_drivers_poll`. On AVR it takes 49.1 KB of flash and
1.4 KB of static RAM (40.1 KB and 0.9 KB without WASI): more than an Arduino
Uno's 32 KB, so on 8-bit boards it is for an ATmega2560 or larger.

## API

What a board calls (`hw.h`): for each kind of device the port it fills,
what it tells of each device, the call that registers it under the name
programs open, and what its interrupt handlers call. A port's calls happen
from the scheduler or a host call, one at a time, unless said otherwise.
`hw.h` describes each in detail; drivers of your own and each port's rules
are in [docs/porting.md](docs/porting.md).

### A board as parts

A board lists its ports and what is on them, a port before what needs it
(`wm.h` parts, the engine's decision 35); what no list names is not
linked. Each port, pin, bus, channel and device is a constant structure
whose first field is its kind, and the list is pointers to them:

```c
static const HwGpioPort gpio = { &hw_gpio_port, NULL, pin_configure, pin_write, pin_read };
static const HwPin led = { &hw_pin, "led", 2, HW_GPIO_CAN_OUTPUT, HW_GPIO_ACTIVE_LOW };
static const HwSpiPort spi = { &hw_spi_port, NULL, spi_transaction, NULL };
static const HwSpiBus spi0 = { &hw_spi_bus, "spi0", 0, 20000000 };

static const WmPart* const board[] = { &gpio.part, &led.part, &spi.part, &spi0.part };
wm_parts_attach(board, WM_COUNT(board));     /* or in the kernel's list (os_init) */
```

A list can be one part of another (`WmPartList`): the whole board in the
system's list. A port can be detached (`wm_part_detach`): its programs
then get `-WR_EUNSUPPORTED`. Each section below gives its structures; the
kind of each is its type's name in lower case (`HwSpiBus`: `hw_spi_bus`).

### Results

```c
typedef enum HwStatus
{
    HW_STATUS_OK = 0,
    HW_STATUS_ERROR,
    HW_STATUS_INVALID_ARGUMENT,
    HW_STATUS_OUT_OF_MEMORY,
    HW_STATUS_WASM_ERROR,
    HW_STATUS_TASK_DEAD,
    HW_STATUS_TASK_NOT_FOUND,
    HW_STATUS_NO_READY_TASKS,
    HW_STATUS_BUFFER_TOO_SMALL,
    HW_STATUS_UNSUPPORTED,
    HW_STATUS_OUT_OF_BOUNDS,
    HW_STATUS_QUEUE_FULL,
    HW_STATUS_QUEUE_EMPTY,
    HW_STATUS_QUEUE_NOT_FOUND,
    HW_STATUS_TIMEOUT,
    HW_STATUS_BUSY,
    HW_STATUS_NOT_OWNER,
    HW_STATUS_MUTEX_NOT_FOUND,
    HW_STATUS_SEMAPHORE_FULL,
    HW_STATUS_SEMAPHORE_NOT_FOUND,
    HW_STATUS_EVENT_GROUP_NOT_FOUND,
    HW_STATUS_TIMER_NOT_FOUND,
    HW_STATUS_ABORTED,
    HW_STATUS_NOT_WAITING,
    HW_STATUS_LIMIT_REACHED,
    HW_STATUS_FILE_NOT_FOUND,
    HW_STATUS_NOT_A_DIRECTORY,
    HW_STATUS_IS_A_DIRECTORY,
    HW_STATUS_READ_ONLY,
    HW_STATUS_END_OF_DIRECTORY,
    HW_STATUS_NACK,       /* a bus: no device answered */
    HW_STATUS_BUS_ERROR,
    HW_STATUS_PENDING     /* a bus port: the transfer goes on in the background (hw_bus_complete) */
} HwStatus;
```

### Pins

```c
/* configure's flags */
#define HW_GPIO_OUTPUT       0x01U
#define HW_GPIO_PULL_UP      0x02U
#define HW_GPIO_PULL_DOWN    0x04U
#define HW_GPIO_OPEN_DRAIN   0x08U
#define HW_GPIO_INIT_HIGH    0x20U
/* hw_gpio_edge */
#define HW_GPIO_EDGE_RISING  0x40U
#define HW_GPIO_EDGE_FALLING 0x80U
/* what a pin can do */
#define HW_GPIO_CAN_INPUT      0x01U
#define HW_GPIO_CAN_OUTPUT     0x02U
#define HW_GPIO_CAN_PULL_UP    0x04U
#define HW_GPIO_CAN_PULL_DOWN  0x08U
#define HW_GPIO_CAN_OPEN_DRAIN 0x10U
#define HW_GPIO_CAN_EDGES      0x20U
#define HW_GPIO_CAN_PWM        0x40U
#define HW_GPIO_CAN_PULSE      0x80U
#define HW_GPIO_CAN_ALL        0xFFU
/* HwPin options: the board inverts the pin, so programs see 1 for "on" */
#define HW_GPIO_ACTIVE_LOW 0x01U
#define HW_GPIO_NAME_MAX 32U

typedef struct HwGpioPort
{
    WmPart part;   /* hw_gpio_port */
    void* context;
    HwStatus (*configure)(void* context, uint32_t pin, uint32_t flags);
    HwStatus (*write)(void* context, uint32_t pin, uint8_t level);
    HwStatus (*read)(void* context, uint32_t pin, uint8_t* out_level);
} HwGpioPort;
typedef struct HwPin { WmPart part; const char* name; uint32_t pin; uint32_t capabilities; uint32_t options; } HwPin;
void     hw_gpio_edge(uint32_t pin, uint32_t edges);   /* from its interrupt handler */

/* Deep sleep: the pins programs wait on, and their edges, to arm as wake sources. */
typedef struct HwGpioWake
{
    uint32_t pin;
    uint32_t edges;
} HwGpioWake;
uint32_t hw_gpio_wake_pins(HwGpioWake* out, uint32_t max);
```

### Displays

```c
#define HW_DISPLAY_MONO1    1U
#define HW_DISPLAY_RGB565   2U
#define HW_DISPLAY_XRGB8888 3U
#define HW_DISPLAY_FORMAT_BIT(format) (1U << (format))
#define HW_DISPLAY_RECTANGLE 0U
#define HW_DISPLAY_ROUND     1U
#define HW_DISPLAY_NAME_MAX 32U

typedef struct HwDisplayInfo
{
    uint16_t width;
    uint16_t height;
    uint8_t shape;            /* HW_DISPLAY_RECTANGLE or HW_DISPLAY_ROUND */
    uint8_t format;           /* the panel's own format, the fastest to write */
    uint16_t dpi;             /* pixels per inch, 0 when unknown */
    uint32_t formats;         /* HW_DISPLAY_FORMAT_BIT of each format write accepts; includes format */
    uint8_t has_brightness;   /* set_brightness works */
    uint8_t brightness;       /* the level at registration, 0-255 */
    uint8_t keeps_image;      /* keeps its picture while the board sleeps: a saved system may hold it */
} HwDisplayInfo;
typedef struct HwDisplayPort
{
    WmPart part;   /* hw_display_port */
    void* context;
    HwStatus (*write)(void* context, uint32_t display, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                      uint32_t format, const void* pixels, uint32_t size);
    HwStatus (*fill)(void* context, uint32_t display, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                     uint32_t format, uint32_t color);
    HwStatus (*flush)(void* context, uint32_t display);
    HwStatus (*set_brightness)(void* context, uint32_t display, uint8_t level);
} HwDisplayPort;
typedef struct HwDisplay { WmPart part; const char* name; uint32_t display; const HwDisplayInfo* info; } HwDisplay;
```

### Input

Input needs no port: the board reports what happened, and the library
keeps the events, long presses and repeats.

```c
#define HW_INPUT_BUTTONS  1U
#define HW_INPUT_ROTARY   2U
#define HW_INPUT_TOUCH    3U
#define HW_INPUT_KEYBOARD 4U
#define HW_INPUT_NAME_MAX 32U

typedef struct HwInputInfo
{
    uint8_t kind;                /* HW_INPUT_* */
    uint16_t width;              /* touch: coordinates run 0..width-1, 0..height-1 */
    uint16_t height;
    uint16_t steps_per_turn;     /* rotary: detents in a full turn, 0 when unknown */
    uint16_t long_press_ms;      /* keys held this long report a long press; 0: never */
    uint16_t repeat_delay_ms;    /* keys held this long start repeating; 0: never */
    uint16_t repeat_interval_ms; /* then repeat this often */
} HwInputInfo;
typedef struct HwInput { WmPart part; const char* name; uint32_t device; const HwInputInfo* info; } HwInput;

/* From its interrupt handler or poll: codes are the Linux input codes. */
HwStatus hw_input_key(uint32_t device, uint32_t code, uint8_t down);
HwStatus hw_input_rotate(uint32_t device, uint32_t code, int32_t steps);
#define HW_INPUT_TOUCH_UP   0U
#define HW_INPUT_TOUCH_DOWN 1U
#define HW_INPUT_TOUCH_MOVE 2U
HwStatus hw_input_touch(uint32_t device, uint32_t contact, uint32_t phase, uint32_t x, uint32_t y);
HwStatus hw_input_text(uint32_t device, uint32_t code_point);
```

### I2C, SPI and 1-Wire

A transaction is a list of ops; a port that moves the bytes in the
background (DMA) returns `HW_STATUS_PENDING` and calls `hw_bus_complete`
when done, and the other programs run meanwhile.

```c
#define HW_BUS_NAME_MAX 32U
#define HW_BUS_I2C 1U
#define HW_BUS_SPI 2U
#define HW_BUS_ONEWIRE 3U
void hw_bus_complete(uint32_t kind, uint32_t bus, HwStatus status);   /* a PENDING transfer ended */

#define HW_I2C_WRITE 1U
#define HW_I2C_READ  2U
typedef struct HwI2cOp
{
    uint8_t kind;      /* HW_I2C_WRITE or HW_I2C_READ */
    uint8_t* data;     /* written from, or read into */
    uint32_t length;
} HwI2cOp;
typedef struct HwI2cPort
{
    WmPart part;   /* hw_i2c_port */
    void* context;
    HwStatus (*transaction)(void* context, uint32_t bus, uint32_t address, uint32_t frequency_hz,
                            const HwI2cOp* ops, uint32_t count);   /* HW_STATUS_NACK: no device at address */
    void (*finish)(void* context, uint32_t bus);                    /* may be NULL */
} HwI2cPort;
typedef struct HwI2cBus { WmPart part; const char* name; uint32_t bus; uint32_t frequency_hz; } HwI2cBus;

#define HW_SPI_WRITE    1U
#define HW_SPI_READ     2U
#define HW_SPI_TRANSFER 3U
#define HW_SPI_DELAY_US 4U
typedef struct HwSpiOp
{
    uint8_t kind;          /* HW_SPI_* */
    const uint8_t* write;  /* WRITE and TRANSFER */
    uint8_t* read;         /* READ and TRANSFER */
    uint32_t length;       /* bytes, or microseconds for DELAY_US */
} HwSpiOp;
#define HW_SPI_CPHA      0x01U
#define HW_SPI_CPOL      0x02U
#define HW_SPI_LSB_FIRST 0x04U
typedef struct HwSpiPort
{
    WmPart part;   /* hw_spi_port */
    void* context;
    HwStatus (*transaction)(void* context, uint32_t bus, uint32_t mode, uint32_t frequency_hz,
                            const HwSpiOp* ops, uint32_t count);   /* chip select is a pin the library drives */
    void (*finish)(void* context, uint32_t bus);
} HwSpiPort;
typedef struct HwSpiBus { WmPart part; const char* name; uint32_t bus; uint32_t max_hz; } HwSpiBus;

#define HW_ONEWIRE_WRITE      1U
#define HW_ONEWIRE_READ       2U
#define HW_ONEWIRE_WRITE_BITS 3U
#define HW_ONEWIRE_READ_BITS  4U
#define HW_ONEWIRE_POWER      5U
#define HW_ONEWIRE_RESET      6U
#define HW_ONEWIRE_MAX_POWER_MS 65535U
#define HW_ONEWIRE_WHOLE_BUS 0U
typedef struct HwOneWireOp
{
    uint8_t kind;      /* HW_ONEWIRE_* */
    uint8_t* data;     /* written from, or read into; bits least significant first */
    uint32_t length;   /* bytes, bits for the _BITS kinds, milliseconds for POWER */
} HwOneWireOp;
typedef struct HwOneWirePort
{
    WmPart part;   /* hw_onewire_port */
    void* context;
    HwStatus (*transaction)(void* context, uint32_t bus, const HwOneWireOp* ops, uint32_t count);
    /* optional, one step of a ROM search: bit 0 the bit, bit 1 its complement, bit 2 the direction written */
    HwStatus (*triplet)(void* context, uint32_t bus, uint8_t direction, uint8_t* out_bits);
    void (*finish)(void* context, uint32_t bus);
} HwOneWirePort;
/* on a pin, named after it: "gpio4" */
typedef struct HwOneWireBus { WmPart part; const char* name; uint32_t bus; } HwOneWireBus;
```

### Analog inputs and outputs

```c
#define HW_ADC_NAME_MAX 32U
typedef struct HwAdcInfo
{
    uint8_t resolution_bits;   /* raw values run 0 .. 2^bits - 1 */
    uint32_t full_scale_mv;    /* the voltage of the largest raw value */
} HwAdcInfo;
typedef struct HwAdcPort
{
    WmPart part;   /* hw_adc_port */
    void* context;
    HwStatus (*read)(void* context, uint32_t channel, uint32_t* out_raw);
    HwStatus (*read_mv)(void* context, uint32_t channel, uint32_t* out_mv);   /* calibrated where the chip can */
} HwAdcPort;
typedef struct HwAdcChannel { WmPart part; const char* name; uint32_t channel; const HwAdcInfo* info; } HwAdcChannel;

#define HW_DAC_NAME_MAX 32U
typedef struct HwDacInfo
{
    uint8_t resolution_bits;
    uint32_t full_scale_mv;
} HwDacInfo;
typedef struct HwDacPort
{
    WmPart part;   /* hw_dac_port */
    void* context;
    HwStatus (*start)(void* context, uint32_t channel);
    HwStatus (*write)(void* context, uint32_t channel, uint32_t raw);
    void (*stop)(void* context, uint32_t channel);
} HwDacPort;
/* named "gpio25": that pin, taken while a program uses it */
typedef struct HwDacChannel { WmPart part; const char* name; uint32_t channel; const HwDacInfo* info; } HwDacChannel;
```

### PWM and pulse trains

Both run on pins registered with `HW_GPIO_CAN_PWM` or `HW_GPIO_CAN_PULSE`.

```c
#define HW_PWM_DUTY_MAX 65535U
typedef struct HwPwmPort
{
    WmPart part;   /* hw_pwm_port */
    void* context;
    HwStatus (*start)(void* context, uint32_t pin, uint32_t frequency_hz, uint32_t duty, uint32_t* out_frequency_hz);
    HwStatus (*set_duty)(void* context, uint32_t pin, uint32_t duty);
    HwStatus (*set_frequency)(void* context, uint32_t pin, uint32_t frequency_hz, uint32_t* out_frequency_hz);
    void (*stop)(void* context, uint32_t pin);
} HwPwmPort;

#define HW_PULSE_HIGH       0x80000000U
#define HW_PULSE_TIME_MASK  0x7FFFFFFFU
#define HW_PULSE_RECEIVE    0x01U  /* an input that captures; otherwise an output */
#define HW_PULSE_IDLE_HIGH  0x02U  /* outputs: the level between trains */
typedef struct HwPulsePort
{
    WmPart part;   /* hw_pulse_port */
    void* context;
    HwStatus (*configure)(void* context, uint32_t pin, uint32_t flags);
    HwStatus (*send)(void* context, uint32_t pin, const uint32_t* items, uint32_t count, uint32_t carrier_hz);
    HwStatus (*send_bits)(void* context, uint32_t pin, const uint8_t* data, uint32_t length, const uint32_t timing[4]);
    HwStatus (*receive)(void* context, uint32_t pin, uint32_t* items, uint32_t max, uint32_t idle_ns,
                        uint32_t timeout_ms, uint32_t* out_count);   /* may be NULL */
    void (*finish)(void* context, uint32_t pin);
    void (*release)(void* context, uint32_t pin);
    uint32_t resolution_ns;
} HwPulsePort;
void     hw_pulse_complete(uint32_t pin, HwStatus status, uint32_t count);   /* a PENDING train ended */
```

### Serial ports

```c
#define HW_UART_NAME_MAX 32U
#define HW_UART_PARITY_EVEN 0x01U
#define HW_UART_PARITY_ODD  0x02U
#define HW_UART_STOP_2      0x04U
#define HW_UART_DATA_7      0x08U
#define HW_UART_FLOW_RTS_CTS 0x10U
typedef struct HwUartPort
{
    WmPart part;   /* hw_uart_port */
    void* context;
    HwStatus (*configure)(void* context, uint32_t uart, uint32_t baud, uint32_t format, uint32_t* out_baud);
    HwStatus (*write)(void* context, uint32_t uart, const uint8_t* data, uint32_t size, uint32_t* out_written);
    void (*close)(void* context, uint32_t uart);   /* may be NULL */
} HwUartPort;
typedef struct HwUart { WmPart part; const char* name; uint32_t number; uint32_t max_baud; } HwUart;
/* From its interrupt handler: */
void hw_uart_receive(uint32_t uart, const uint8_t* data, uint32_t size);
void hw_uart_error(uint32_t uart);
void hw_uart_writable(uint32_t uart);   /* room to send again */
```

### Counters

```c
#define HW_COUNTER_NAME_MAX 32U
#define HW_COUNTER_PULSE      1U  /* one pin */
#define HW_COUNTER_QUADRATURE 2U  /* two pins, A and B */
#define HW_COUNTER_RISING  1U
#define HW_COUNTER_FALLING 2U
#define HW_COUNTER_BOTH    3U
#define HW_COUNTER_X1      4U
#define HW_COUNTER_X2      5U
#define HW_COUNTER_X4      6U
typedef struct HwCounterInfo
{
    uint8_t kind;      /* HW_COUNTER_PULSE or HW_COUNTER_QUADRATURE */
    uint32_t max_hz;   /* the fastest edges it counts, 0 when unknown */
} HwCounterInfo;
typedef struct HwCounterPort
{
    WmPart part;   /* hw_counter_port */
    void* context;
    HwStatus (*start)(void* context, uint32_t unit, uint32_t mode, uint32_t filter_ns, uint32_t* out_filter_ns);
    HwStatus (*read)(void* context, uint32_t unit, int32_t* out_count);
    HwStatus (*write)(void* context, uint32_t unit, int32_t count);
    HwStatus (*watch)(void* context, uint32_t unit, int32_t low, int32_t high);   /* may be NULL: polled */
    void (*stop)(void* context, uint32_t unit);
} HwCounterPort;
typedef struct HwCounter { WmPart part; const char* name; uint32_t unit; const HwCounterInfo* info; } HwCounter;
void     hw_counter_event(uint32_t unit);   /* from its interrupt handler: the count left the window watched */
```

## Program interface

What a program calls of the devices, for C and C++ in
[`program/wasm-rtos-hw.h`](program/wasm-rtos-hw.h) (the operating system's
`wasm-rtos.h` includes it). A device has a name of the board's (`"led"`,
`"i2c0"`, `"main"`), never a pin number, so a program runs on every board
that has it: a name the board does not have is `-WR_ENOTFOUND`, a kind of
device it has none of `-WR_EUNSUPPORTED`. A pin, a display, a serial port
has one program at a time; another one asking gets `-WR_EINUSE`, and
closing gives it back. Calls return zero or a value, or a negative
`WR_E*` error (listed with the operating system's in
[its README](https://github.com/wasm-rtos/wasm-rtos#errors)); a device
handle is waited for with `wr_wait_any` and given back with `wr_close`.
Programs that use them are in
[wasm-rtos-examples](https://github.com/wasm-rtos/wasm-rtos-examples).

```c
#define WR_WAIT_FOREVER 0xFFFFFFFFu
/* The index of the first ready handle: a watched pin that had an edge, an input device with events, a serial
 * port with bytes, a counter outside its window, and the operating system's objects. Takes nothing. */
int32_t wr_wait_any(const int32_t* handles, uint32_t count, uint32_t timeout_ms);
int32_t wr_close(int32_t handle);   /* the device goes back; every handle closes when the program ends */
```

### Pins

Example: [`pins.c`](https://github.com/wasm-rtos/wasm-rtos-examples/blob/main/programs/pins.c).

Levels are as the program sees them: on a pin wired active-low, 1 still
means "on". Closing gives the pin back as an input.
```c
#define WR_GPIO_OUTPUT     0x01u  /* an output; without it an input */
#define WR_GPIO_PULL_UP    0x02u
#define WR_GPIO_PULL_DOWN  0x04u
#define WR_GPIO_OPEN_DRAIN 0x08u  /* outputs only */
#define WR_GPIO_ACTIVE_LOW 0x10u  /* the program's 1 is the pin's low */
#define WR_GPIO_INIT_HIGH  0x20u  /* an output starts at 1 */
#define WR_GPIO_RISING     0x01u  /* gpio-watch edges, as the program sees levels */
#define WR_GPIO_FALLING    0x02u

int32_t wr_gpio_open(const char* name, uint32_t name_length, uint32_t flags);
#define wr_gpio_open_cstr(name, flags) wr_gpio_open((name), wr_strlen(name), (flags))
int32_t wr_gpio_set(int32_t pin, uint32_t level);
int32_t wr_gpio_get(int32_t pin);                         /* 0 or 1, outputs too */
int32_t wr_gpio_set_mode(int32_t pin, uint32_t flags);    /* for pins that turn around */
int32_t wr_gpio_watch(int32_t pin, uint32_t edges);       /* then ready for wr_wait_any; 0 stops */
int32_t wr_gpio_events(int32_t pin);                      /* edges since the last call, and resets that */
```

### Displays

Example: [`display.c`](https://github.com/wasm-rtos/wasm-rtos-examples/blob/main/programs/display.c).

A program draws by rectangles, so it never needs a whole frame in memory.
The kernel does not convert pixels: write a format the display accepts, at
best its own.
```c
#define WR_DISPLAY_WIDTH      1u
#define WR_DISPLAY_HEIGHT     2u
#define WR_DISPLAY_SHAPE      3u  /* WR_DISPLAY_RECTANGLE or WR_DISPLAY_ROUND */
#define WR_DISPLAY_FORMAT     4u  /* the panel's own format, the fastest to write */
#define WR_DISPLAY_FORMATS    5u  /* WR_DISPLAY_FORMAT_BIT of every format display-write accepts */
#define WR_DISPLAY_DPI        6u  /* pixels per inch, 0 when unknown */
#define WR_DISPLAY_BRIGHTNESS 7u  /* 0-255; -WR_EUNSUPPORTED without brightness control */
#define WR_DISPLAY_RECTANGLE  0u
#define WR_DISPLAY_ROUND      1u  /* a circle inscribed in width x height */
#define WR_PIXEL_MONO1    1u      /* 1 bit a pixel, 1 = lit, rows of whole bytes, leftmost pixel in the top bit */
#define WR_PIXEL_RGB565   2u      /* uint16_t, red in the top 5 bits */
#define WR_PIXEL_XRGB8888 3u      /* uint32_t 0x00RRGGBB */
#define WR_DISPLAY_FORMAT_BIT(format) (1u << (format))

int32_t wr_display_open(const char* name, uint32_t name_length, uint32_t flags);   /* flags 0; "main" */
#define wr_display_open_cstr(name) wr_display_open((name), wr_strlen(name), 0)
int32_t wr_display_get(int32_t display, uint32_t property);
int32_t wr_display_write(int32_t display, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                         uint32_t format, const void* pixels, uint32_t length);   /* length: exactly its bytes */
int32_t wr_display_fill(int32_t display, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                        uint32_t format, uint32_t color);
int32_t wr_display_flush(int32_t display);   /* what was written shows no later than this */
int32_t wr_display_set_brightness(int32_t display, uint32_t level);
```

### Input

Example: [`input.c`](https://github.com/wasm-rtos/wasm-rtos-examples/blob/main/programs/input.c).

Long presses and repeats come from the kernel with the board's timings,
so they feel the same in every program. Turns not read yet add up into one
event.
```c
#define WR_INPUT_KIND           1u  /* WR_INPUT_BUTTONS ... WR_INPUT_KEYBOARD */
#define WR_INPUT_WIDTH          2u  /* touch: x runs 0..width-1 */
#define WR_INPUT_HEIGHT         3u
#define WR_INPUT_STEPS_PER_TURN 4u  /* rotary: detents in a full turn, 0 when unknown */
#define WR_INPUT_BUTTONS  1u
#define WR_INPUT_ROTARY   2u
#define WR_INPUT_TOUCH    3u
#define WR_INPUT_KEYBOARD 4u

typedef struct wr_input_event   /* 16 bytes, little-endian */
{
    uint8_t type;      /* WR_EVENT_KEY ... WR_EVENT_DROPPED */
    uint8_t reserved;
    uint16_t code;     /* key: Linux key code; rotate: REL_* axis; touch: contact */
    int32_t value;     /* see the event types */
    uint16_t x;        /* touch position */
    uint16_t y;
    uint32_t time_ms;  /* kernel time, low 32 bits, when it happened */
} wr_input_event;

#define WR_EVENT_KEY     1u  /* value: WR_KEY_RELEASED, _PRESSED, _REPEATED or _LONG_PRESS */
#define WR_EVENT_ROTATE  2u  /* value: detents, positive clockwise */
#define WR_EVENT_TOUCH   3u  /* value: WR_TOUCH_UP, _DOWN or _MOVE; x, y */
#define WR_EVENT_TEXT    4u  /* value: a Unicode code point the keyboard typed */
#define WR_EVENT_DROPPED 5u  /* value: events lost before the ones that follow */
#define WR_KEY_RELEASED   0
#define WR_KEY_PRESSED    1
#define WR_KEY_REPEATED   2
#define WR_KEY_LONG_PRESS 3
#define WR_TOUCH_UP   0
#define WR_TOUCH_DOWN 1
#define WR_TOUCH_MOVE 2
/* Codes are the Linux input codes; the header names some: WR_KEY_ESC, _ENTER, _UP, _DOWN, _LEFT, _RIGHT,
 * _HOME, _POWER, _MENU, _BACK, _SELECT, WR_BTN_0, WR_REL_DIAL (a bezel), WR_REL_WHEEL, WR_REL_HWHEEL. */

int32_t wr_input_open(const char* name, uint32_t name_length, uint32_t flags);   /* flags 0 */
#define wr_input_open_cstr(name) wr_input_open((name), wr_strlen(name), 0)
int32_t wr_input_get(int32_t device, uint32_t property);
int32_t wr_input_read(int32_t device, wr_input_event* events, uint32_t max_events);   /* how many; 0: none */
```

### I2C

Example: [`i2c.c`](https://github.com/wasm-rtos/wasm-rtos-examples/blob/main/programs/i2c.c).

Programs share a bus, one program per address. Only the calling program
waits for a transaction.
```c
#define WR_I2C_WRITE 1u
#define WR_I2C_READ  2u
typedef struct wr_i2c_op   /* 12 bytes; a repeated start between a write and a read, a stop at the end */
{
    uint32_t kind;
    void* data;
    uint32_t length;
} wr_i2c_op;

int32_t wr_i2c_open(const char* bus, uint32_t bus_length, uint32_t address, uint32_t flags);   /* 7-bit; flags 0 */
#define wr_i2c_open_cstr(bus, address) wr_i2c_open((bus), wr_strlen(bus), (address), 0)
int32_t wr_i2c_transaction(int32_t device, const wr_i2c_op* ops, uint32_t count);   /* up to 16; none: anyone there? */
/* -WR_ENACK: no device, or a byte refused; -WR_EBUS; -WR_ETIMEOUT */
```

### SPI

Example: [`spi.c`](https://github.com/wasm-rtos/wasm-rtos-examples/blob/main/programs/spi.c).

With a chip select pin's name the kernel drives it and programs share the
bus; with `""` the program takes the whole bus and drives chip select
itself through [pins](#pins-1). Data/command and reset lines are pins.
```c
#define WR_SPI_WRITE    1u
#define WR_SPI_READ     2u   /* sends zeros */
#define WR_SPI_TRANSFER 3u   /* sends write and receives into read at once (may be the same buffer) */
#define WR_SPI_DELAY_US 4u   /* waits length microseconds, chip select held */
typedef struct wr_spi_op     /* 16 bytes */
{
    uint32_t kind;
    const void* write;
    void* read;
    uint32_t length;
} wr_spi_op;
#define WR_SPI_CPHA      0x01u
#define WR_SPI_CPOL      0x02u
#define WR_SPI_LSB_FIRST 0x04u
#define WR_SPI_MODE_0 0u
#define WR_SPI_MODE_1 WR_SPI_CPHA
#define WR_SPI_MODE_2 WR_SPI_CPOL
#define WR_SPI_MODE_3 (WR_SPI_CPOL | WR_SPI_CPHA)

int32_t wr_spi_open(const char* bus, uint32_t bus_length, const char* cs, uint32_t cs_length,
                    uint32_t mode, uint32_t frequency_hz);   /* 0 Hz, or above the bus's: its fastest */
#define wr_spi_open_cstr(bus, cs, mode, frequency_hz) \
    wr_spi_open((bus), wr_strlen(bus), (cs), wr_strlen(cs), (mode), (frequency_hz))
int32_t wr_spi_transaction(int32_t device, const wr_spi_op* ops, uint32_t count);   /* 1 to 16 */
```

### Analog inputs

Example: [`analog.c`](https://github.com/wasm-rtos/wasm-rtos-examples/blob/main/programs/analog.c).

Reading changes nothing, so programs share a channel.
```c
#define WR_ADC_RESOLUTION    1u  /* bits of a raw value */
#define WR_ADC_MAX           2u  /* the largest raw value */
#define WR_ADC_FULL_SCALE_MV 3u  /* the voltage of the largest raw value */

int32_t wr_adc_open(const char* name, uint32_t name_length, uint32_t flags);   /* flags 0 */
#define wr_adc_open_cstr(name) wr_adc_open((name), wr_strlen(name), 0)
int32_t wr_adc_read(int32_t channel);      /* raw */
int32_t wr_adc_read_mv(int32_t channel);   /* millivolts, calibrated where the board can */
int32_t wr_adc_get(int32_t channel, uint32_t property);
```

### PWM

Example: [`pwm.c`](https://github.com/wasm-rtos/wasm-rtos-examples/blob/main/programs/pwm.c).
```c
#define WR_PWM_DUTY_MAX   65535u  /* duty runs from 0 (off) to this (fully on) on every chip */
#define WR_PWM_ACTIVE_LOW 0x01u   /* pwm-open: "on" is the pin's low */
#define WR_PWM_FREQUENCY  1u      /* pwm-get: the frequency the hardware runs at */
#define WR_PWM_DUTY       2u      /* pwm-get: the duty last set */

int32_t wr_pwm_open(const char* name, uint32_t name_length, uint32_t frequency_hz, uint32_t flags);   /* starts off */
#define wr_pwm_open_cstr(name, frequency_hz, flags) wr_pwm_open((name), wr_strlen(name), (frequency_hz), (flags))
int32_t wr_pwm_set_duty(int32_t output, uint32_t duty);
int32_t wr_pwm_set_frequency(int32_t output, uint32_t frequency_hz);
int32_t wr_pwm_get(int32_t output, uint32_t property);
/* -WR_ELIMIT: no free channel */
```

### Serial ports

Example: [`uart.c`](https://github.com/wasm-rtos/wasm-rtos-examples/blob/main/programs/uart.c).

The port is ready for `wr_wait_any` while received bytes wait (the kernel
keeps 256; more are dropped and counted).
```c
/* uart-open format; 0 is 8 data bits, no parity, 1 stop bit. */
#define WR_UART_PARITY_EVEN  0x01u
#define WR_UART_PARITY_ODD   0x02u
#define WR_UART_STOP_2       0x04u
#define WR_UART_DATA_7       0x08u
#define WR_UART_FLOW_RTS_CTS 0x10u
#define WR_UART_BAUD      1u  /* uart-get: the speed the port runs at */
#define WR_UART_AVAILABLE 2u  /* received bytes waiting to be read */
#define WR_UART_ERRORS    3u  /* frame, parity and overrun errors and lost bytes since the last ask */

int32_t wr_uart_open(const char* name, uint32_t name_length, uint32_t baud, uint32_t format);
#define wr_uart_open_cstr(name, baud, format) wr_uart_open((name), wr_strlen(name), (baud), (format))
int32_t wr_uart_read(int32_t port, void* buffer, uint32_t max);          /* what has arrived; 0: nothing yet */
int32_t wr_uart_write(int32_t port, const void* data, uint32_t length);  /* what fits: how many */
int32_t wr_uart_wait_writable(int32_t port, uint32_t timeout_ms);        /* until there is room again */
int32_t wr_uart_get(int32_t port, uint32_t property);
```

### Pulse trains

Example: [`pulse.c`](https://github.com/wasm-rtos/wasm-rtos-examples/blob/main/programs/pulse.c).

Addressable LEDs, infrared remotes, echo sensors: timing finer than a
program keeps, by hardware made for it. Item arrays must be 4-byte aligned.
```c
#define WR_PULSE_HIGH       0x80000000u   /* an item: the level, and nanoseconds in the low 31 bits */
#define WR_PULSE_TIME_MASK  0x7FFFFFFFu
#define WR_PULSE_RECEIVE    0x01u         /* pulse-open: capture; otherwise send */
#define WR_PULSE_IDLE_HIGH  0x02u         /* pulse-open: the level between trains */
#define WR_PULSE_RESOLUTION 1u            /* pulse-get: nanoseconds of one hardware tick */
#define WR_PULSE_ITEM(high, ns) ((uint32_t)((high) ? WR_PULSE_HIGH : 0u) | ((uint32_t)(ns) & WR_PULSE_TIME_MASK))

int32_t wr_pulse_open(const char* name, uint32_t name_length, uint32_t flags);
#define wr_pulse_open_cstr(name, flags) wr_pulse_open((name), wr_strlen(name), (flags))
int32_t wr_pulse_send(int32_t channel, const uint32_t* items, uint32_t count, uint32_t carrier_hz);
int32_t wr_pulse_send_bits(int32_t channel, const void* data, uint32_t length, uint32_t zero_high_ns,
                           uint32_t zero_low_ns, uint32_t one_high_ns, uint32_t one_low_ns);   /* MSB first */
int32_t wr_pulse_receive(int32_t channel, uint32_t* items, uint32_t max, uint32_t idle_ns,
                         uint32_t timeout_ms);   /* how many; -WR_ETIMEOUT when no edge comes */
int32_t wr_pulse_get(int32_t channel, uint32_t property);
```

### 1-Wire

Example: [`onewire.c`](https://github.com/wasm-rtos/wasm-rtos-examples/blob/main/programs/onewire.c).

With a ROM code programs share the bus and the kernel sends the reset and
match ROM before each transaction; with the whole bus the program sends
them itself.
```c
#define WR_ONEWIRE_WRITE      1u   /* bytes, least significant bit first */
#define WR_ONEWIRE_READ       2u
#define WR_ONEWIRE_WRITE_BITS 3u   /* length single bits, packed least significant first */
#define WR_ONEWIRE_READ_BITS  4u
#define WR_ONEWIRE_POWER      5u   /* right after a write: a strong pull-up for length ms */
#define WR_ONEWIRE_RESET      6u   /* the whole bus only */
typedef struct wr_onewire_op       /* 12 bytes */
{
    uint32_t kind;
    void* data;
    uint32_t length;
} wr_onewire_op;
#define WR_ONEWIRE_WHOLE_BUS 0u    /* onewire-open rom: the whole bus, no other program on it */
#define WR_ONEWIRE_ALARM     0x01u /* onewire-search: only devices in alarm */
typedef struct wr_onewire_search_state   /* zero it to start; 16 bytes */
{
    uint64_t rom;          /* the ROM found last: family code in the low byte */
    uint32_t discrepancy;
    uint32_t done;
} wr_onewire_search_state;

int32_t wr_onewire_open(const char* bus, uint32_t bus_length, uint64_t rom, uint32_t flags);   /* flags 0 */
#define wr_onewire_open_cstr(bus, rom) wr_onewire_open((bus), wr_strlen(bus), (rom), 0)
int32_t wr_onewire_transaction(int32_t device, const wr_onewire_op* ops, uint32_t count);   /* up to 16 */
int32_t wr_onewire_search(const char* bus, uint32_t bus_length, wr_onewire_search_state* state,
                          uint32_t flags);   /* 1: found the next; 0: no more */
#define wr_onewire_search_cstr(bus, state, flags) wr_onewire_search((bus), wr_strlen(bus), (state), (flags))
/* -WR_ENACK: no device answered */
```

### Counters

Example: [`counter.c`](https://github.com/wasm-rtos/wasm-rtos-examples/blob/main/programs/counter.c).

Pulse counters and quadrature encoders: the hardware counts, so no edge
is lost while the program is busy.
```c
#define WR_COUNTER_RISING  1u   /* counter-open modes: a pulse counter's edges */
#define WR_COUNTER_FALLING 2u
#define WR_COUNTER_BOTH    3u
#define WR_COUNTER_X1      4u   /* an encoder's steps per cycle of A and B */
#define WR_COUNTER_X2      5u
#define WR_COUNTER_X4      6u
#define WR_COUNTER_KIND      1u /* counter-get: WR_COUNTER_PULSE or WR_COUNTER_QUADRATURE */
#define WR_COUNTER_MAX_HZ    2u /* the fastest edges it counts, 0 when unknown */
#define WR_COUNTER_FILTER_NS 3u /* the glitch filter the hardware set */
#define WR_COUNTER_PULSE      1u
#define WR_COUNTER_QUADRATURE 2u

int32_t wr_counter_open(const char* name, uint32_t name_length, uint32_t mode, uint32_t filter_ns);
#define wr_counter_open_cstr(name, mode, filter_ns) wr_counter_open((name), wr_strlen(name), (mode), (filter_ns))
int32_t wr_counter_read(int32_t counter, int32_t* count);   /* 32 bits that wrap: subtract two reads */
int32_t wr_counter_set(int32_t counter, int32_t count);
int32_t wr_counter_watch(int32_t counter, int32_t low, int32_t high);   /* ready while below low or above high;
                                                                           INT32_MIN, INT32_MAX stops */
int32_t wr_counter_get(int32_t counter, uint32_t property);
```

### Analog outputs

Example: [`analog.c`](https://github.com/wasm-rtos/wasm-rtos-examples/blob/main/programs/analog.c).

One program per output; it starts at 0 and switches off when closed.
```c
#define WR_DAC_RESOLUTION    1u  /* bits of a raw value */
#define WR_DAC_MAX           2u  /* the largest raw value */
#define WR_DAC_FULL_SCALE_MV 3u  /* the voltage of the largest raw value */
#define WR_DAC_VALUE         4u  /* the raw value last written */

int32_t wr_dac_open(const char* name, uint32_t name_length, uint32_t flags);   /* flags 0 */
#define wr_dac_open_cstr(name) wr_dac_open((name), wr_strlen(name), 0)
int32_t wr_dac_write(int32_t output, uint32_t raw);   /* up to WR_DAC_MAX */
int32_t wr_dac_write_mv(int32_t output, uint32_t mv); /* the nearest step */
int32_t wr_dac_get(int32_t output, uint32_t property);
```

## Devices

| Interface | Parts | Limits (default) |
|---|---|---|
| `gpio` | `HwGpioPort`, `HwPin` | `HW_GPIO_MAX_PINS` / `HW_GPIO_MAX_NAMES` (32 / 64): pins and pin names |
| `display` | `HwDisplayPort`, `HwDisplay` | `HW_DISPLAY_MAX` (2) |
| `input` | `HwInput` | `HW_INPUT_MAX` / `HW_INPUT_QUEUE` / `HW_INPUT_MAX_HELD` (8 / 32 / 4): devices, events queued per device (16 bytes each), keys tracked for long press and repeat |
| `i2c` | `HwI2cPort`, `HwI2cBus` | `HW_I2C_MAX_BUSES` / `HW_I2C_MAX_DEVICES` (2 / 16): buses, and addresses programs hold open at once |
| `spi` | `HwSpiPort`, `HwSpiBus` | `HW_SPI_MAX_BUSES` / `HW_SPI_MAX_DEVICES` (2 / 8) |
| `onewire` | `HwOneWirePort`, `HwOneWireBus` | `HW_ONEWIRE_MAX_BUSES` / `HW_ONEWIRE_MAX_DEVICES` (2 / 8) |
| | | `HW_BUS_MAX_OPS` (16): ops in one bus transaction |
| `adc` | `HwAdcPort`, `HwAdcChannel` | `HW_ADC_MAX` (8) |
| `dac` | `HwDacPort`, `HwDacChannel` | `HW_DAC_MAX` (4) |
| `pwm` | `HwPwmPort` | `HW_PWM_MAX` (8): outputs at once, on GPIO pins with `HW_GPIO_CAN_PWM` |
| `pulse` | `HwPulsePort` | `HW_PULSE_MAX` (4): channels at once, on GPIO pins with `HW_GPIO_CAN_PULSE` |
| `uart` | `HwUartPort`, `HwUart` | `HW_UART_MAX` / `HW_UART_RX_BUFFER` (4 / 256): ports, and received bytes kept per port |
| `counter` | `HwCounterPort`, `HwCounter` | `HW_COUNTER_MAX` / `HW_COUNTER_POLL_MS` (4 / 10): counters, and how often the library reads watched counters whose hardware cannot watch |

The `*_MAX` limits are slots: each costs a pointer. A pin, display, input
device, bus, serial port or analog channel takes memory when the platform
registers it, an input device's event queue while a program owns it, and a
serial port's receive buffer from the first time a program opens it (it
stays, as interrupt handlers write into it). A board with a few devices
spends a few hundred bytes on them.

A driver of your own is a `HwDriver`, a part (`hw_driver`) of the board's list: see
[docs/porting.md](docs/porting.md#drivers-of-your-own), which also explains
each port.

## Files

| File | |
|---|---|
| `include/hw.h` | ports and registration, for a board |
| `include/hw_driver.h` | drivers: their calls, the registry, what every driver's calls share |
| `include/hw_host.h` | what the devices need from the operating system |
| `include/hw_host_single.h` | a simple host: one program at a time, no scheduler |
| `source/` | the devices: a file each, and the driver registry (`hw_driver.c`) |
| `source/hw_isr.h` | flags and counters interrupt handlers set |
| `source/hw_internal.h` | what one device file calls in another |
| `single/hw_host_single.c` | the simple host, built instead of an operating system |
| `test/single/` | the simple host's test |
| `program/wasm-rtos-hw.h` | for programs: the devices' imports |
| `docs/api-1.0.txt` | the public names at 1.0, checked by `tools/check-api.py` |

## License

Public domain, as the rest of wasm-rtos.
