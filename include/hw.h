#ifndef WASM_RTOS_HW_H
#define WASM_RTOS_HW_H

/*
 * wasm-rtos-hw: the devices programs reach (pins, buses, displays, input
 * devices, analog inputs and outputs, PWM, serial ports, pulse trains, 1-Wire
 * and counters). A port registers what its board has; programs reach it
 * through the ABI of devices. What the devices need from the operating
 * system is hw_host.h.
 */

#include <stdint.h>

#include "wm.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Results (wasm-rtos-vm decision 37): every call here returns an int, 0 or
 * a negative code of wm.h (-WM_E...), the same codes the kernel and the
 * engine give; why in wm_last_reason(). The devices' own reasons are
 * 0x1000 on, listed in hw_reasons.def; their texts are the part
 * hw_error_texts.
 */
enum
{
    HW_REASON_BASE = 0x1000,
#define WM_REASON(name, code, text) HW_REASON_##name,
#include "hw_reasons.def"
#undef WM_REASON
    HW_REASON_END
};
extern const WmReasonTexts hw_error_texts;

/* A timeout that never ends. */
#define HW_WAIT_FOREVER UINT32_MAX

/*
 * GPIO. The platform drives the pins through a port; the library lends them
 * to programs by name. Register every pin a program may use, under the names
 * of the device profile ("led", "button-a", "gpio5"); a pin may have several
 * names. A program owns a pin from open until it closes it or ends; then the
 * library configures the pin as an input without pulls.
 *
 * Port flags describe the physical pin: HW_GPIO_INIT_HIGH is the level an
 * output starts at, the edge flags enable edge reports through hw_gpio_edge.
 */
#define HW_GPIO_OUTPUT       0x01U
#define HW_GPIO_PULL_UP      0x02U
#define HW_GPIO_PULL_DOWN    0x04U
#define HW_GPIO_OPEN_DRAIN   0x08U
#define HW_GPIO_INIT_HIGH    0x20U
#define HW_GPIO_EDGE_RISING  0x40U
#define HW_GPIO_EDGE_FALLING 0x80U

/* What a pin can do (HwPin capabilities). */
#define HW_GPIO_CAN_INPUT      0x01U
#define HW_GPIO_CAN_OUTPUT     0x02U
#define HW_GPIO_CAN_PULL_UP    0x04U
#define HW_GPIO_CAN_PULL_DOWN  0x08U
#define HW_GPIO_CAN_OPEN_DRAIN 0x10U
#define HW_GPIO_CAN_EDGES      0x20U
#define HW_GPIO_CAN_PWM        0x40U
#define HW_GPIO_CAN_PULSE      0x80U
#define HW_GPIO_CAN_ALL        0xFFU

/* HwPin options: the board inverts the pin, so programs see 1 for "on". */
#define HW_GPIO_ACTIVE_LOW 0x01U

#define HW_GPIO_NAME_MAX 32U
#ifndef HW_GPIO_MAX_PINS
#define HW_GPIO_MAX_PINS 32U
#endif
#ifndef HW_GPIO_MAX_NAMES
#define HW_GPIO_MAX_NAMES 64U
#endif

/*
 * The board's port of pins: an object (wm.h, WmObject) of kind
 * hw_gpio_port, native or a .wasm module's exports (wm_object_wasm). Its
 * methods, by these indexes:
 *   configure(pin, flags) i(ii)  set a pin up (HW_GPIO_* flags): 0, or a negative error; may be NULL
 *   write(pin, level)     i(ii)  drive it, level 0 or 1: 0, or a negative error
 *   read(pin)             i(i)   its level, 0 or 1, or a negative error
 */
enum
{
    HW_GPIO_CONFIGURE,
    HW_GPIO_WRITE,
    HW_GPIO_READ
};
/* A pin of the board, under the name programs open it by (kind hw_pin). */
typedef struct HwPin
{
    WmPart part;
    const char* name;
    uint32_t pin;
    uint32_t capabilities;
    uint32_t options;
} HwPin;
extern const WmPartKind hw_gpio_port, hw_pin;

/*
 * Report edges on a pin (HW_GPIO_EDGE_RISING and/or HW_GPIO_EDGE_FALLING).
 * Safe to call from an interrupt handler: it only counts them; the next
 * scheduling decision (hw_drivers_poll) delivers them to the program
 * watching the pin.
 */
void hw_gpio_edge(uint32_t pin, uint32_t edges);

/* The id of the task that owns a pin, 0 when it is free or unknown. */
uint32_t hw_gpio_get_owner(uint32_t pin);

/*
 * The pins programs wait on, for a board about to sleep: each pin (the
 * port's number) with the edges watched on it as the port sees them
 * (HW_GPIO_EDGE_RISING, HW_GPIO_EDGE_FALLING). Fills up to max and returns
 * how many there are. The port arms them as wake sources; after the
 * restore, it reports the edge that woke the board with hw_gpio_edge.
 */
typedef struct HwGpioWake
{
    uint32_t pin;
    uint32_t edges;
} HwGpioWake;
uint32_t hw_gpio_wake_pins(HwGpioWake* out, uint32_t max);

/*
 * Displays. The platform registers each display a program may draw on under
 * the device profile's name ("main" for the primary one) and draws through a
 * port; the library lends a display to one program at a time and checks every
 * write, so the port only ever sees whole rectangles inside the display in a
 * format it accepts.
 *
 * Pixel formats, as programs write them:
 *   HW_DISPLAY_MONO1     1 bit per pixel, 1 = lit; rows of whole bytes, the
 *                        leftmost pixel in the most significant bit
 *   HW_DISPLAY_RGB565    16-bit little-endian, red in the top 5 bits
 *   HW_DISPLAY_XRGB8888  32-bit little-endian 0x00RRGGBB
 * A port converts to the panel's own order (such as big-endian RGB565 over
 * SPI) itself.
 */
#define HW_DISPLAY_MONO1    1U
#define HW_DISPLAY_RGB565   2U
#define HW_DISPLAY_XRGB8888 3U
#define HW_DISPLAY_FORMAT_BIT(format) (1U << (format))

#define HW_DISPLAY_RECTANGLE 0U
/* A circle inscribed in width x height; pixels outside it are not shown. */
#define HW_DISPLAY_ROUND     1U

#ifndef HW_DISPLAY_MAX
#define HW_DISPLAY_MAX 2U
#endif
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

/*
 * The board's display port: an object (wm.h, WmObject) of kind
 * hw_display_port, native or a .wasm module's exports. Its methods, by
 * these indexes, each answering 0 or a negative error:
 *   write(display, x, y, width, height, format, pixels)  i(iiiiiib)
 *       puts a rectangle of pixels (a buffer, valid only during the call)
 *   fill(display, x, y, width, height, format, color)    i(iiiiiii)
 *       paints a rectangle one color (a pixel value in format); may be
 *       NULL, or answer -WM_EUNSUPPORTED for that display or format: the
 *       library then writes rows
 *   flush(display)                                       i(i)
 *       makes everything written visible: a port that buffers (e-paper, a
 *       frame it sends whole) shows it now; one that writes the panel
 *       directly may lack it (NULL)
 *   set_brightness(display, level)                       i(ii)
 *       level 0-255; may be NULL
 */
enum { HW_DISPLAY_WRITE, HW_DISPLAY_FILL, HW_DISPLAY_FLUSH, HW_DISPLAY_SET_BRIGHTNESS };
typedef struct HwDisplay
{
    WmPart part;   /* hw_display */
    const char* name;
    uint32_t display;
    const HwDisplayInfo* info;
} HwDisplay;
extern const WmPartKind hw_display_port, hw_display;

/* The id of the task that owns a display, 0 when it is free or unknown. */
uint32_t hw_display_get_owner(uint32_t display);

/*
 * Input devices: a group of buttons, a rotary control such as a bezel or a
 * knob, a touch surface, a keyboard. The platform registers each under the
 * device profile's name ("buttons", "bezel", "touch", "keyboard") and reports
 * what happens; the library queues events for the program that owns the
 * device and makes long presses and key repeat from the timings given here,
 * so they feel the same in every program.
 *
 * Keys and buttons use Linux input event codes (KEY_*, BTN_*); rotation is
 * reported for a REL_* code, such as REL_DIAL for a bezel or REL_WHEEL.
 * Report from the context that schedules (hw_drivers_poll), not from an interrupt
 * handler.
 */
#define HW_INPUT_BUTTONS  1U
#define HW_INPUT_ROTARY   2U
#define HW_INPUT_TOUCH    3U
#define HW_INPUT_KEYBOARD 4U

#ifndef HW_INPUT_MAX
#define HW_INPUT_MAX 8U
#endif
/* Events a device holds for its program before old ones are dropped. */
#ifndef HW_INPUT_QUEUE
#define HW_INPUT_QUEUE 32U
#endif
/* Keys a device tracks as held, for long presses and repeat. */
#ifndef HW_INPUT_MAX_HELD
#define HW_INPUT_MAX_HELD 4U
#endif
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
typedef struct HwInput
{
    WmPart part;   /* hw_input */
    const char* name;
    uint32_t device;
    const HwInputInfo* info;
} HwInput;
extern const WmPartKind hw_input;

/* A key or button went down (1) or up (0). */
int hw_input_key(uint32_t device, uint32_t code, uint8_t down);
/* steps detents on axis code (REL_*), positive clockwise. */
int hw_input_rotate(uint32_t device, uint32_t code, int32_t steps);
/* Contact contact touched (HW_INPUT_TOUCH_DOWN), moved, or lifted at x, y. */
#define HW_INPUT_TOUCH_UP   0U
#define HW_INPUT_TOUCH_DOWN 1U
#define HW_INPUT_TOUCH_MOVE 2U
int hw_input_touch(uint32_t device, uint32_t contact, uint32_t phase, uint32_t x, uint32_t y);
/* Text a keyboard produced, one Unicode code point, besides its key events. */
int hw_input_text(uint32_t device, uint32_t code_point);
/* The id of the task that owns a device, 0 when it is free or unknown. */
uint32_t hw_input_get_owner(uint32_t device);

/*
 * Buses. The platform registers each bus under the device profile's name
 * ("i2c0", "spi0", "ow0") and moves the bytes through a port: an object
 * (wm.h, WmObject) of the bus's kind, whose transaction method gets a whole
 * transaction in one call (an array of ops). The library lends devices on a
 * bus to programs and checks every transaction, so a port only ever sees
 * whole, valid transactions. A native port gets the library's array: its
 * data pointers point into the program's memory and are valid during the
 * call.
 *
 * A .wasm module's port (wm_object_wasm) is listed through a part of kind
 * hw_bus_wasm_port. Pointers mean nothing in its memory, so it gets the
 * transaction laid out in one buffer: the ops as records, as programs write
 * them (12 or 16 bytes each, see the buses below, little-endian), each
 * address an offset from the buffer's start, then the bytes they point at.
 * What it reads it writes into the buffer where its op points; the library
 * copies that back. It never works in the background.
 *
 * A transaction runs to the end before the next one starts: one program's
 * bytes never mix with another's.
 *
 * A native port may work in the background (DMA): transaction starts the
 * transfer and answers -WM_EINPROGRESS, and the port reports the end with
 * hw_bus_complete. Only the calling program waits meanwhile; the others
 * run. Until then the ops array and every buffer stay valid and untouched
 * by the library: the program is not swapped out, and before it is paused,
 * cancelled or ended the library calls finish, which returns only once the
 * transfer is over and reported. A port that never answers -WM_EINPROGRESS
 * may lack finish (NULL).
 */
#ifndef HW_BUS_MAX_OPS
#define HW_BUS_MAX_OPS 16U
#endif
#define HW_BUS_NAME_MAX 32U

/* The ops of a transaction; see I2C, SPI and 1-Wire below. */
#define HW_I2C_WRITE 1U
#define HW_I2C_READ  2U

typedef struct HwI2cOp
{
    uint8_t kind;      /* HW_I2C_WRITE or HW_I2C_READ */
    uint8_t* data;     /* written from, or read into */
    uint32_t length;
} HwI2cOp;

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

#define HW_ONEWIRE_WRITE      1U
#define HW_ONEWIRE_READ       2U
#define HW_ONEWIRE_WRITE_BITS 3U
#define HW_ONEWIRE_READ_BITS  4U
#define HW_ONEWIRE_POWER      5U
#define HW_ONEWIRE_RESET      6U

typedef struct HwOneWireOp
{
    uint8_t kind;      /* HW_ONEWIRE_* */
    uint8_t* data;     /* written from, or read into; bits least significant first */
    uint32_t length;   /* bytes, bits for the _BITS kinds, milliseconds for POWER */
} HwOneWireOp;

/*
 * I2C: ops in order, a repeated start where a read follows a write or a
 * write follows a read, a stop at the end. Adjacent ops of the same kind
 * continue without a start. No ops: just the address, to see whether a
 * device answers. Return -WM_ENACK when the address or a byte is not
 * acknowledged, -WM_EBUS for a lost arbitration or a stuck bus,
 * -WM_ETIMEOUT when a device stretches the clock too long.
 */
#ifndef HW_I2C_MAX_BUSES
#define HW_I2C_MAX_BUSES 2U
#endif
/* Devices programs may hold open at once, over all buses. */
#ifndef HW_I2C_MAX_DEVICES
#define HW_I2C_MAX_DEVICES 16U
#endif

/*
 * The board's I2C port: an object of kind hw_i2c_port. Its methods, by these
 * indexes:
 *   transaction(bus, address, frequency_hz, count, ops)  i(iiiiB)  ops: count
 *        HwI2cOp (a .wasm port: records of 12 bytes, u32 kind, data, length);
 *        0 or a negative error
 *   finish(bus)                                         v(i)      may be NULL
 */
enum { HW_I2C_PORT_TRANSACTION, HW_I2C_PORT_FINISH };
typedef struct HwI2cBus
{
    WmPart part;   /* hw_i2c_bus */
    const char* name;
    uint32_t bus;
    uint32_t frequency_hz;
} HwI2cBus;
extern const WmPartKind hw_i2c_port, hw_i2c_bus;

/* The id of the task that has address open on bus, 0 when none. */
uint32_t hw_i2c_get_owner(uint32_t bus, uint32_t address);

/*
 * SPI: chip select (when the library drives it) goes low before the first op
 * and high after the last, also after an error. A read sends zeros; a
 * transfer sends and receives at once, and may read into the bytes it
 * sends. A delay waits length microseconds with chip select held.
 * mode: HW_SPI_CPHA | HW_SPI_CPOL (SPI modes 0-3), HW_SPI_LSB_FIRST.
 */
#define HW_SPI_CPHA      0x01U
#define HW_SPI_CPOL      0x02U
#define HW_SPI_LSB_FIRST 0x04U

#ifndef HW_SPI_MAX_BUSES
#define HW_SPI_MAX_BUSES 2U
#endif
#ifndef HW_SPI_MAX_DEVICES
#define HW_SPI_MAX_DEVICES 8U
#endif

/*
 * The board's SPI port: an object of kind hw_spi_port. Its methods, by these
 * indexes:
 *   transaction(bus, mode, frequency_hz, count, ops)  i(iiiiB)  ops: count
 *        HwSpiOp (a .wasm port: records of 16 bytes, u32 kind, write, read,
 *        length); 0 or a negative error
 *   finish(bus)                                      v(i)      may be NULL
 */
enum { HW_SPI_PORT_TRANSACTION, HW_SPI_PORT_FINISH };
typedef struct HwSpiBus
{
    WmPart part;   /* hw_spi_bus */
    const char* name;
    uint32_t bus;
    uint32_t max_hz;
} HwSpiBus;
extern const WmPartKind hw_spi_port, hw_spi_bus;

/* The id of the task that holds bus exclusively or has a device on it with chip select pin cs_pin; 0 when none. */
uint32_t hw_spi_get_owner(uint32_t bus, uint32_t cs_pin);

/*
 * 1-Wire: one data line with a pull-up, devices told apart by a 64-bit ROM
 * code (family code in the low byte, CRC in the high one). Ops in order:
 *   RESET       a reset pulse; -WM_ENACK when no device answers with a
 *               presence pulse
 *   WRITE/READ  bytes, least significant bit first; a read sends 1 slots
 *   WRITE_BITS/READ_BITS  single time slots: length bits, packed least
 *               significant first
 *   POWER       right after a write, hold the line high through a strong
 *               pull-up (parasite-powered devices converting or copying)
 *               for length milliseconds; 0 keeps it high until the next
 *               transaction on the bus (POWER 0 comes last). Ports that
 *               cannot drive the line return -WM_EUNSUPPORTED.
 * A transaction without ops only ends a strong pull-up left on.
 *
 * For a program's device the library sends RESET and the ROM command (match
 * ROM with the code) itself before the program's ops. triplet, when the
 * port has it, runs one step of a ROM search: it reads a bit and its
 * complement, writes the bit chosen (that bit when they differ, direction
 * when both are 0) and answers bit 0 = the bit, bit 1 = the complement,
 * bit 2 = the direction written. Without it the library searches with bit
 * ops. A search runs at once: a port returning -WM_EINPROGRESS is
 * finished on the spot.
 */
#ifndef HW_ONEWIRE_MAX_BUSES
#define HW_ONEWIRE_MAX_BUSES 2U
#endif
/* Devices programs may hold open at once, over all buses. */
#ifndef HW_ONEWIRE_MAX_DEVICES
#define HW_ONEWIRE_MAX_DEVICES 8U
#endif
#define HW_ONEWIRE_MAX_POWER_MS 65535U
/* hw_onewire_get_owner: the program that holds the whole bus. */
#define HW_ONEWIRE_WHOLE_BUS 0U

/*
 * The board's 1-Wire port: an object of kind hw_onewire_port. Its methods, by
 * these indexes:
 *   transaction(bus, count, ops)  i(iiB)  ops: count HwOneWireOp (a .wasm
 *                                         port: records of 12 bytes, u32 kind,
 *                                         data, length); 0 or a negative error
 *   triplet(bus, direction)       i(ii)   its 3 bits (above), or a negative
 *                                         error; may be NULL
 *   finish(bus)                   v(i)    may be NULL
 */
enum { HW_ONEWIRE_PORT_TRANSACTION, HW_ONEWIRE_PORT_TRIPLET, HW_ONEWIRE_PORT_FINISH };
/* A 1-Wire bus on a pin, named after it: "gpio4". */
typedef struct HwOneWireBus
{
    WmPart part;   /* hw_onewire_bus */
    const char* name;
    uint32_t bus;
} HwOneWireBus;
extern const WmPartKind hw_onewire_port, hw_onewire_bus;

/* The id of the task that has rom open on bus (HW_ONEWIRE_WHOLE_BUS: holds the bus), 0 when none. */
uint32_t hw_onewire_get_owner(uint32_t bus, uint64_t rom);
/* The 1-Wire CRC-8 (polynomial x^8 + x^5 + x^4 + 1) of length bytes. */
uint8_t hw_onewire_crc8(const uint8_t* data, uint32_t length);

/*
 * Every finished transaction, for bus analyzers and logs: which program,
 * which bus and device, the ops with the bytes written and read (valid
 * during the call) and the result. device is the I2C address, or the chip
 * select pin (HW_BUS_NO_CS when the program drives it), or for 1-Wire 0:
 * the ROM goes out in the ops (the library's RESET and match ROM included).
 */
#define HW_BUS_I2C 1U
#define HW_BUS_SPI 2U
#define HW_BUS_ONEWIRE 3U
#define HW_BUS_NO_CS 0xFFFFFFFFU

typedef struct HwBusTrace
{
    uint8_t kind;           /* HW_BUS_I2C, HW_BUS_SPI or HW_BUS_ONEWIRE */
    uint32_t bus;
    uint32_t device;
    uint32_t task_id;
    uint32_t frequency_hz;
    const void* ops;        /* const HwI2cOp*, const HwSpiOp* or const HwOneWireOp* */
    uint32_t count;
    int status;
} HwBusTrace;

typedef void (*HwBusTraceFunction)(void* context, const HwBusTrace* trace);
/* Every finished transaction, to function (kind hw_bus_tracer); detached, tracing stops. */
typedef struct HwBusTracer
{
    WmPart part;
    HwBusTraceFunction function;
    void* context;
} HwBusTracer;
extern const WmPartKind hw_bus_tracer;

/* A .wasm module's port of any bus (see Buses above), listed as this part: attached, it is its bus's port. */
typedef struct HwBusWasmPort
{
    WmPart part;          /* hw_bus_wasm_port */
    const WmObject* port; /* of kind hw_i2c_port, hw_spi_port or hw_onewire_port */
} HwBusWasmPort;
extern const WmPartKind hw_bus_wasm_port;

/*
 * The end of a transfer a port started with -WM_EINPROGRESS, with its
 * result (kind is HW_BUS_I2C, HW_BUS_SPI or HW_BUS_ONEWIRE). Safe to call
 * from an interrupt handler: it only records the result; the next
 * The next scheduling decision (or finish) delivers it to the waiting program. With a tickless clock, wake the
 * scheduler afterwards as for hw_gpio_edge.
 */
void hw_bus_complete(uint32_t kind, uint32_t bus, int status);
/* Whether a background transfer is in progress on a bus. */
uint8_t hw_bus_is_busy(uint32_t kind, uint32_t bus);

/*
 * Analog inputs, registered under the device profile's names ("a0",
 * "battery"). Reading changes nothing, so programs share a channel. read
 * returns the converter's raw value; read_mv, when the port has one, a
 * calibrated voltage. Without it, or when it returns -WM_EUNSUPPORTED
 * for a channel, the library scales the raw value.
 */
#ifndef HW_ADC_MAX
#define HW_ADC_MAX 8U
#endif
#define HW_ADC_NAME_MAX 32U

typedef struct HwAdcInfo
{
    uint8_t resolution_bits;   /* raw values run 0 .. 2^bits - 1 */
    uint32_t full_scale_mv;    /* the voltage of the largest raw value */
} HwAdcInfo;

/*
 * The board's ADC port: an object (wm.h, WmObject) of kind hw_adc_port.
 * Its methods, by these indexes, each answering a negative error or:
 *   read(channel)     i(i)  the raw reading
 *   read_mv(channel)  i(i)  calibrated millivolts; may be NULL, or answer
 *                           -WM_EUNSUPPORTED: the raw reading on the scale
 */
enum { HW_ADC_READ, HW_ADC_READ_MV };
typedef struct HwAdcChannel
{
    WmPart part;   /* hw_adc_channel */
    const char* name;
    uint32_t channel;
    const HwAdcInfo* info;
} HwAdcChannel;
extern const WmPartKind hw_adc_port, hw_adc_channel;

/*
 * Analog outputs, registered under the device profile's names. One program
 * owns an output at a time. A channel named like a GPIO pin ("gpio25") is
 * that pin: opening it takes the pin as an opened GPIO would, so nothing
 * else drives it, and closing gives it back as an input. Other names are
 * outputs of their own (an external DAC chip).
 *
 * start (may be NULL) switches the channel on; write sets a raw value,
 * 0 .. 2^resolution_bits - 1, already checked; stop switches it off. The
 * output is 0 when a program opens it. Voltages are scaled by the library
 * from full_scale_mv, the voltage of the largest raw value.
 */
#ifndef HW_DAC_MAX
#define HW_DAC_MAX 4U
#endif
#define HW_DAC_NAME_MAX 32U

typedef struct HwDacInfo
{
    uint8_t resolution_bits;
    uint32_t full_scale_mv;
} HwDacInfo;

/*
 * The board's DAC port: an object (wm.h, WmObject) of kind hw_dac_port.
 * Its methods, by these indexes:
 *   start(channel)       i(i)   turn the output on: 0 or a negative error; may be NULL
 *   write(channel, raw)  i(ii)  0 or a negative error
 *   stop(channel)        v(i)
 */
enum { HW_DAC_START, HW_DAC_WRITE, HW_DAC_STOP };
/* Under its pin's GPIO name ("gpio25"), the library takes the pin while a program uses it. */
typedef struct HwDacChannel
{
    WmPart part;   /* hw_dac_channel */
    const char* name;
    uint32_t channel;
    const HwDacInfo* info;
} HwDacChannel;
extern const WmPartKind hw_dac_port, hw_dac_channel;

/* The id of the task that owns a channel, 0 when it is free. */
uint32_t hw_dac_get_owner(uint32_t channel);

/*
 * Pulse-width outputs on GPIO pins that have HW_GPIO_CAN_PWM. A program owns
 * the pin as it would through gpio; closing gives it back as an input.
 * Duty is 0 (always low) to 65535 (always high) on the pin; the library has
 * already applied the board's and the program's inversion. A port without a
 * free channel or timer for the pin returns -WM_ELIMIT; it may
 * round the frequency and reports the one it set.
 */
#define HW_PWM_DUTY_MAX 65535U

/*
 * The board's PWM port: an object (wm.h, WmObject) of kind hw_pwm_port.
 * Its methods, by these indexes, each answering a negative error or:
 *   start(pin, frequency_hz, duty)    i(iii)  the frequency it runs at (0: as asked)
 *   set_duty(pin, duty)               i(ii)   0
 *   set_frequency(pin, frequency_hz)  i(ii)   the frequency it runs at (0: as asked); may be NULL
 *   stop(pin)                         v(i)
 */
enum { HW_PWM_START, HW_PWM_SET_DUTY, HW_PWM_SET_FREQUENCY, HW_PWM_STOP };
extern const WmPartKind hw_pwm_port;

/*
 * Serial ports, registered under the device profile's names ("uart1",
 * "gps"), one owner each. Received bytes go into a buffer of the library the port
 * fills with hw_uart_receive; sending hands bytes to the port's write,
 * which takes what fits in its own buffer and returns how many. When it
 * has room again it calls hw_uart_writable. Both are safe in interrupt
 * handlers; the next scheduling decision (hw_drivers_poll) wakes the programs waiting for them.
 */
#ifndef HW_UART_MAX
#define HW_UART_MAX 4U
#endif
/* Bytes the library keeps for a program between reads; a power of two. */
#ifndef HW_UART_RX_BUFFER
#define HW_UART_RX_BUFFER 256U
#endif
#define HW_UART_NAME_MAX 32U

/* Frame format for configure; 8 data bits, no parity, 1 stop bit when 0. */
#define HW_UART_PARITY_EVEN 0x01U
#define HW_UART_PARITY_ODD  0x02U
#define HW_UART_STOP_2      0x04U
#define HW_UART_DATA_7      0x08U
#define HW_UART_FLOW_RTS_CTS 0x10U

/*
 * The board's serial port: an object (wm.h, WmObject) of kind
 * hw_uart_port, native or a .wasm module's exports. Its methods, by these
 * indexes, each answering a negative error or:
 *   configure(uart, baud, format)  i(iii)  the baud it set, 0 for as asked
 *   write(uart, data)              i(ib)   how many of data's bytes its own buffer took
 *   close(uart)                    v(i)    it stops receiving: the program closed it; may be NULL
 */
enum { HW_UART_CONFIGURE, HW_UART_WRITE, HW_UART_CLOSE };
typedef struct HwUart
{
    WmPart part;   /* hw_uart */
    const char* name;
    uint32_t number;
    uint32_t max_baud;
} HwUart;
extern const WmPartKind hw_uart_port, hw_uart;

/* Received bytes; those that do not fit are dropped and counted. */
void hw_uart_receive(uint32_t uart, const uint8_t* data, uint32_t size);
/* A frame error, parity error or overrun in the port: counted. */
void hw_uart_error(uint32_t uart);
/* The port's send buffer has room again. */
void hw_uart_writable(uint32_t uart);
/* The id of the task that owns a port, 0 when it is free. */
uint32_t hw_uart_get_owner(uint32_t uart);

/*
 * Counters, registered under the device profile's names ("enc0", "flow"):
 * a pulse counter on one pin, or a quadrature encoder on two. Hardware
 * counts (a pulse counter unit, a timer in encoder mode), so no edge is
 * lost to a busy program; one owner each.
 *
 * start begins counting from 0 in a mode (the edges counted, or the
 * encoder's resolution) with a glitch filter the port rounds to what it has
 * (0: none) and reports. read returns the count as 32 bits that wrap: a
 * port with a 16-bit counter extends it on its overflow interrupt. write
 * sets the count.
 *
 * watch, when the port has it, arms the hardware to call
 * hw_counter_event once the count goes below low or above high (extra
 * calls are harmless: the library reads the count again). Without it the
 * library reads watched counters every HW_COUNTER_POLL_MS.
 */
#ifndef HW_COUNTER_MAX
#define HW_COUNTER_MAX 4U
#endif
#ifndef HW_COUNTER_POLL_MS
#define HW_COUNTER_POLL_MS 10U
#endif
#define HW_COUNTER_NAME_MAX 32U

#define HW_COUNTER_PULSE      1U  /* one pin */
#define HW_COUNTER_QUADRATURE 2U  /* two pins, A and B */

/* Modes: the edges a pulse counter counts, or an encoder's steps per cycle. */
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

/*
 * The board's counter port: an object (wm.h, WmObject) of kind
 * hw_counter_port. Its methods, by these indexes, each answering a
 * negative error or:
 *   start(unit, mode, filter_ns)  i(iii)  the filter it applies, in ns
 *   read(unit)                    I(i)    the count's 32 bits (an i64: any count, and errors below 0)
 *   write(unit, count)            i(ii)   0
 *   watch(unit, low, high)        i(iii)  0; may be NULL: the library reads the count now and then
 *   stop(unit)                    v(i)
 */
enum { HW_COUNTER_START, HW_COUNTER_READ, HW_COUNTER_WRITE, HW_COUNTER_WATCH, HW_COUNTER_STOP };
typedef struct HwCounter
{
    WmPart part;   /* hw_counter */
    const char* name;
    uint32_t unit;
    const HwCounterInfo* info;
} HwCounter;
extern const WmPartKind hw_counter_port, hw_counter;

/* The count left the window given to watch. Safe in an interrupt handler. */
void hw_counter_event(uint32_t unit);
/* The id of the task that owns a counter, 0 when it is free. */
uint32_t hw_counter_get_owner(uint32_t unit);

/*
 * Timed pulse trains on GPIO pins that have HW_GPIO_CAN_PULSE, for what needs
 * timing finer than a program can keep: addressable LEDs, infrared remotes,
 * echo and one-wire-like sensors. Hardware made for it (a remote-control
 * peripheral, programmable I/O, a timer with DMA) does the work.
 *
 * An item is 32 bits: HW_PULSE_HIGH for the level, the low 31 bits the time
 * in nanoseconds. The port rounds to its resolution.
 *
 * send, send_bits and receive may return -WM_EINPROGRESS and report the
 * end with hw_pulse_complete; meanwhile the items and data stay valid and
 * belong to the port, exactly as for background bus transfers, and finish
 * must end the work at once. receive writes captured items into the
 * program's buffer: it starts at the first edge, ends after idle_ns without
 * one or when the buffer is full, and fails with -WM_ETIMEOUT when no
 * edge comes within timeout_ms (the port times it, so the buffer is never
 * left to it after the library has moved on).
 */
#define HW_PULSE_HIGH       0x80000000U
#define HW_PULSE_TIME_MASK  0x7FFFFFFFU
#define HW_PULSE_RECEIVE    0x01U  /* an input that captures; otherwise an output */
#define HW_PULSE_IDLE_HIGH  0x02U  /* outputs: the level between trains */
#ifndef HW_PULSE_MAX
#define HW_PULSE_MAX 4U
#endif

/*
 * The board's pulse port: an object (wm.h, WmObject) of kind
 * hw_pulse_port, native or a .wasm module's exports. Its methods, by these
 * indexes, each answering 0 or a negative error unless said:
 *   configure(pin, flags)         i(ii)     the pin's direction and idle level;
 *                                           -WM_ELIMIT when no channel is free
 *   send(pin, items, carrier_hz)  i(ibi)    items as bytes (4 each); carrier_hz 0:
 *                                           plain levels, otherwise high items are
 *                                           that carrier (infrared)
 *   send_bits(pin, data, zero_high_ns, zero_low_ns, one_high_ns, one_low_ns)
 *                                 i(ibiiii) bytes, most significant bit first: a 0 bit
 *                                           is zero_high_ns high then zero_low_ns low,
 *                                           a 1 bit the other two; may be NULL
 *                                           (programs then get -WR_EUNSUPPORTED)
 *   receive(pin, items, idle_ns, timeout_ms)
 *                                 i(iBii)   captures into items (4 bytes each): done at
 *                                           once, how many it wrote; may be NULL when
 *                                           no pin can capture
 *   finish(pin)                   v(i)
 *   release(pin)                  v(i)      the pin goes back to the library: stop and
 *                                           free its channel
 *   resolution()                  i()       nanoseconds of one tick of the hardware
 * A native port may keep its buffers past a -WM_EINPROGRESS until
 * hw_pulse_complete, as above; a .wasm port has them only during the call.
 */
enum { HW_PULSE_PORT_CONFIGURE, HW_PULSE_PORT_SEND, HW_PULSE_PORT_SEND_BITS, HW_PULSE_PORT_RECEIVE,
       HW_PULSE_PORT_FINISH, HW_PULSE_PORT_RELEASE, HW_PULSE_PORT_RESOLUTION };
extern const WmPartKind hw_pulse_port;

/*
 * The end of work a port started with -WM_EINPROGRESS: its result and,
 * for receive, how many items it wrote. Safe in an interrupt handler.
 */
void hw_pulse_complete(uint32_t pin, int status, uint32_t count);

/*
 * The devices as parts (wm.h, decision 35 of the engine): a board lists its
 * ports and what is on them, each port and each pin, bus, channel or device
 * a constant structure whose first field is its kind; a port before what
 * needs it. A port can be detached (its programs then get
 * -WR_EUNSUPPORTED); what is on it stays. A name already taken fails the
 * list (busy), as does one past the HW_*_MAX limits; a pin listed under a
 * second name needs the same capabilities and options. wm_part_failed
 * names the part.
 *
 *     static const WmMethodCall pins[] = { configure, write, read };
 *     static const WmObject gpio = { &hw_gpio_port, pins };
 *     static const HwPin led = { &hw_pin, "led", 2, HW_GPIO_CAN_OUTPUT, HW_GPIO_ACTIVE_LOW };
 *     static const HwSpiBus spi0 = { &hw_spi_bus, "spi0", 0, 20000000 };
 *     static const WmPart* const board[] = { &gpio.part, &led.part, &spi.part, &spi0.part };
 */

#ifdef __cplusplus
}
#endif

#endif
