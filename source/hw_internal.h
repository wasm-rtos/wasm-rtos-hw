#ifndef WASM_RTOS_HW_INTERNAL_H
#define WASM_RTOS_HW_INTERNAL_H

/* Inside the device library: what one device file calls in another. */

#include "../include/hw_driver.h"
#include "hw_isr.h"

/* The code each of the devices' reasons fails with, from its line in hw_reasons.def. */
enum
{
#define WM_REASON(name, code, text) HW_CODE_OF_##name = WM_##code,
#include "../include/hw_reasons.def"
#undef WM_REASON
};
/* A driver cannot save now, for a reason of hw_reasons.def. */
#define HW_REFUSE(stream, name) hw_host_system_refuse((stream), HW_CODE_OF_##name, HW_REASON_##name)

/* ---- What the parts attach (hw.h: the gpio port, HwPin, ...; a board lists parts) -------------------------- */

/* NULL removes the port; programs then get -WR_EUNSUPPORTED. */
int hw_gpio_port_set(const WmObject* port);

/*
 * Make a pin available to programs under name. Registering another name for
 * the same pin needs the same capabilities and options. -WM_EINUSE when
 * the name is taken, -WM_ELIMIT past HW_GPIO_MAX_PINS or
 * HW_GPIO_MAX_NAMES.
 */
int hw_gpio_add_pin(const char* name, uint32_t pin, uint32_t capabilities, uint32_t options);

/* NULL removes the port; programs then get -WR_EUNSUPPORTED. */
int hw_display_port_set(const WmObject* port);

/*
 * Make display number display available to programs under name.
 * -WM_EINUSE when the name or number is taken, -WM_ELIMIT
 * past HW_DISPLAY_MAX.
 */
int hw_display_add(const char* name, uint32_t display, const HwDisplayInfo* info);

/* -WM_EINUSE when the name or number is taken, -WM_ELIMIT past HW_INPUT_MAX. */
int hw_input_add(const char* name, uint32_t device, const HwInputInfo* info);

/* NULL removes the port; programs then get -WR_EUNSUPPORTED. */
int hw_i2c_port_set(const WmObject* port);

/* -WM_EINUSE when the name or number is taken, -WM_ELIMIT past HW_I2C_MAX_BUSES. */
int hw_i2c_add_bus(const char* name, uint32_t bus, uint32_t frequency_hz);

int hw_spi_port_set(const WmObject* port);

/* max_hz caps what programs ask for. */
int hw_spi_add_bus(const char* name, uint32_t bus, uint32_t max_hz);

int hw_onewire_port_set(const WmObject* port);

/*
 * A bus on a pin is best registered under the pin's name ("gpio4"), which
 * is what Arduino's OneWire(4) opens.
 */
int hw_onewire_add_bus(const char* name, uint32_t bus);

int hw_adc_port_set(const WmObject* port);

/* -WM_EINUSE when the name or number is taken, -WM_ELIMIT past HW_ADC_MAX. */
int hw_adc_add_channel(const char* name, uint32_t channel, const HwAdcInfo* info);

int hw_dac_port_set(const WmObject* port);

/* -WM_EINUSE when the name or number is taken, -WM_ELIMIT past HW_DAC_MAX. */
int hw_dac_add_channel(const char* name, uint32_t channel, const HwDacInfo* info);

int hw_pwm_port_set(const WmObject* port);

int hw_uart_port_set(const WmObject* port);

/* max_baud caps what programs ask for (0: no cap). -WM_EINUSE or -WM_ELIMIT as above. */
int hw_uart_add(const char* name, uint32_t uart, uint32_t max_baud);

int hw_counter_port_set(const WmObject* port);

/* -WM_EINUSE when the name or number is taken, -WM_ELIMIT past HW_COUNTER_MAX. */
int hw_counter_add(const char* name, uint32_t unit, const HwCounterInfo* info);

int hw_pulse_port_set(const WmObject* port);

/* Add a driver; adding it again does nothing. -WM_ELIMIT past HW_MAX_DRIVERS. */
int hw_driver_add(const HwDriver* driver);

/* Every finished bus transaction to function; NULL stops tracing (bus.c, the kind hw_bus_tracer). */
void hw_bus_trace_set(HwBusTraceFunction function, void* context);

/* A setup call's status as a part's result, failing in engine (hw_driver.c). */
int hw_part_result(WmEngine* engine, int status);


/* ---- GPIO for programs (gpio.c) -------------------------------------------- */

/*
 * Pins are named by id (1-based). Flags are the guest's: HW_GPIO_OUTPUT,
 * PULL_UP, PULL_DOWN, OPEN_DRAIN, HW_GPIO_GUEST_ACTIVE_LOW and INIT_HIGH as
 * a logical level. Levels and edges are logical (after inversion).
 * hw_gpio_open: -WM_ENOTFOUND for an unknown name, -WM_EINUSE
 * when another program owns the pin.
 */
#define HW_GPIO_GUEST_ACTIVE_LOW 0x10U
#define HW_GPIO_GUEST_RISING     0x01U
#define HW_GPIO_GUEST_FALLING    0x02U

int hw_gpio_open(const char* name, uint32_t length, uint32_t flags, uint32_t* out_id);
void hw_gpio_close(uint32_t id);
int hw_gpio_set(uint32_t id, uint32_t level);
int hw_gpio_get(uint32_t id, uint32_t* out_level);
int hw_gpio_set_mode(uint32_t id, uint32_t flags);
int hw_gpio_watch(uint32_t id, uint32_t edges);
/* Edges since the last call; resets the count. */
uint32_t hw_gpio_take_events(uint32_t id);
uint8_t hw_gpio_ready(uint32_t id);
/*
 * A pin for a device that drives it itself (pulse trains): it must have
 * capability (else -WM_EUNSUPPORTED) and opens with the guest flags.
 */
int hw_gpio_open_capable(const char* name, uint32_t length, uint32_t capability, uint32_t flags,
                              uint32_t* out_id);
/* An output whose levels are the pin's own, whatever the board inverts; it starts high (chip selects). */
int hw_gpio_open_physical(const char* name, uint32_t length, uint32_t* out_id);
/* The platform's pin number behind a GPIO id. */
uint32_t hw_gpio_pin_number(uint32_t id);
/*
 * A pin for a PWM output: it must have HW_GPIO_CAN_PWM (else
 * -WM_EUNSUPPORTED); it is owned like any opened pin and starts as a
 * low output. *out_inverted says whether the program's levels are the
 * pin's inverted (board and program inversion together).
 */
int hw_gpio_open_pwm(const char* name, uint32_t length, uint8_t active_low, uint32_t* out_id,
                          uint8_t* out_inverted);
/* Deliver edges reported by hw_gpio_edge; wakes waiting programs. */
void hw_gpio_poll(void);
void hw_gpio_shutdown(void);

/* ---- Displays for programs (display.c) ------------------------------------ */

/* What display-get reports; unknown properties are -WM_EUNSUPPORTED. */
#define HW_DISPLAY_PROP_WIDTH      1U
#define HW_DISPLAY_PROP_HEIGHT     2U
#define HW_DISPLAY_PROP_SHAPE      3U
#define HW_DISPLAY_PROP_FORMAT     4U
#define HW_DISPLAY_PROP_FORMATS    5U
#define HW_DISPLAY_PROP_DPI        6U
#define HW_DISPLAY_PROP_BRIGHTNESS 7U

/*
 * Displays are named by id (1-based). hw_display_open: -WM_ENOTFOUND
 * for an unknown name, -WM_EINUSE when another program owns it.
 * Rectangles must lie inside the display and data must hold exactly the
 * rectangle (-WM_EINVAL); a format the display does not
 * accept is -WM_EUNSUPPORTED.
 */
int hw_display_open(const char* name, uint32_t length, uint32_t* out_id);
void hw_display_close(uint32_t id);
int hw_display_get(uint32_t id, uint32_t property, uint32_t* out_value);
int hw_display_write(uint32_t id, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                          uint32_t format, const void* pixels, uint32_t size);
int hw_display_fill(uint32_t id, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                         uint32_t format, uint32_t color);
int hw_display_flush(uint32_t id);
int hw_display_set_brightness(uint32_t id, uint32_t level);
void hw_display_shutdown(void);

/* ---- Input devices for programs (input.c) --------------------------------- */

#define HW_INPUT_PROP_KIND           1U
#define HW_INPUT_PROP_WIDTH          2U
#define HW_INPUT_PROP_HEIGHT         3U
#define HW_INPUT_PROP_STEPS_PER_TURN 4U

/* One event as programs read it: 16 bytes, little-endian. */
#define HW_INPUT_EVENT_SIZE 16U
#define HW_INPUT_EVENT_KEY     1U
#define HW_INPUT_EVENT_ROTATE  2U
#define HW_INPUT_EVENT_TOUCH   3U
#define HW_INPUT_EVENT_TEXT    4U
#define HW_INPUT_EVENT_DROPPED 5U
/* Key event values. */
#define HW_INPUT_KEY_RELEASED   0
#define HW_INPUT_KEY_PRESSED    1
#define HW_INPUT_KEY_REPEATED   2
#define HW_INPUT_KEY_LONG_PRESS 3

/* Devices are named by id (1-based), like displays. */
int hw_input_open(const char* name, uint32_t length, uint32_t* out_id);
void hw_input_close(uint32_t id);
int hw_input_get(uint32_t id, uint32_t property, uint32_t* out_value);
/* Move up to max_events events into out (HW_INPUT_EVENT_SIZE bytes each); returns how many. */
uint32_t hw_input_read(uint32_t id, uint8_t* out, uint32_t max_events);
uint8_t hw_input_ready(uint32_t id);
/* Long presses and repeats that are due; the next one, in ms from now (HW_WAIT_FOREVER: none). */
void hw_input_update_time(void);
uint32_t hw_input_next_deadline_ms(void);
void hw_input_shutdown(void);

/* ---- Buses: what I2C, SPI and 1-Wire share (bus.c) ------------------------ */

typedef struct HwBusKind HwBusKind;

/*
 * A bus the platform added. It starts its kind's own bus, which has room
 * for the library's copy of a transfer's ops (ops points there): a transfer
 * the port runs in the background works on that copy until it ends.
 */
typedef struct HwBus
{
    const HwBusKind* kind;
    uint32_t bus;
    /* The part's own name: it stays while attached. */
    const char* name;
    uint8_t name_length;
    uint32_t frequency_hz;

    /* The transfer on its way, or the last one. */
    uint8_t busy;
    uint32_t task_id;
    uint32_t device;
    uint32_t transfer_hz;
    uint32_t mode;
    uint32_t cs;
    uint32_t count;
    void* ops;
    /* Its end, recorded by the port (an interrupt handler too) and taken by the library. */
    HwIsrFlag done;
    volatile int result;
    /* Copies of the program's buffers the port works on, written back when the transfer ends. */
    HwGuestKept* kept;
} HwBus;

/* What every device on a bus starts with: its bus, and the task holding it (0: the slot is free). */
typedef struct HwBusDevice
{
    HwBus* bus;
    uint32_t owner;
} HwBusDevice;

/* The program's buffers of one transaction, open while it is set up and runs. */
typedef struct HwBusBuffers
{
    HwGuestBuffer items[2U * HW_BUS_MAX_OPS];
    uint32_t count;
} HwBusBuffers;

/*
 * A kind of bus (i2c.c, spi.c, onewire.c) as the shared code sees it, in
 * flash. A kind comes in with its first bus, so a firmware carries only
 * the kinds its platform adds.
 */
struct HwBusKind
{
    uint8_t kind;         /* HW_BUS_I2C, HW_BUS_SPI or HW_BUS_ONEWIRE */
    uint8_t max;          /* buses */
    uint8_t device_max;   /* devices, ids 1 to device_max */
    uint8_t op_record;    /* bytes of an op in program memory, and as a .wasm port gets it */
    uint16_t op_size;
    uint16_t bus_size;    /* its own bus, HwBus first */
    uint16_t ops_offset;  /* where the ops are in it */
    uint16_t device_size; /* its own device, HwBusDevice first */
    HwBus** buses;
    uint8_t* devices;
    const HwDriver* driver;
    /* The port: a transaction on bus->ops, and its end made now (a port without finish has none). */
    int (*run)(HwBus* bus);
    void (*finish)(HwBus* bus);
    /* A program's transaction: one op record into an op (< 0: the ABI error), the ops run. */
    int32_t (*read_op)(const uint8_t* record, HwBusBuffers* buffers, void* op);
    int (*transaction)(uint32_t id, const void* ops, uint32_t count);
#if HW_HAS_SYSTEM
    /* A device's own fields in a saved system; restore reads them and says whether the device is back. */
    void (*save_device)(HwSystemStream* stream, const HwBusDevice* device);
    uint8_t (*restore_device)(HwSystemStream* stream, HwBusDevice* device, const HwBus* bus, uint32_t* gone);
#endif
};

int hw_bus_add(const HwBusKind* kind, const char* name, uint32_t bus, uint32_t frequency_hz);
int hw_bus_find(const HwBusKind* kind, const char* name, uint32_t length, HwBus** out_bus);
HwBusDevice* hw_bus_device(const HwBusKind* kind, uint32_t id);
int hw_bus_start(HwBus* bus, uint32_t device, uint32_t frequency_hz, uint32_t mode, uint32_t cs,
                      const void* ops, uint32_t count, uint8_t wait);
void hw_bus_finish(HwBus* bus);
/*
 * The port's transaction (method 0) on bus's ops: args holds the cells before ops (ops_at of them) and room for
 * the ops buffer (WM_POINTER_CELLS + 1). A native port gets the ops array; a .wasm one (hw_bus_wasm_port) them
 * laid out in one buffer.
 */
int hw_bus_call_port(const HwBus* bus, const WmObject* port, uint32_t* args, uint32_t ops_at);
void hw_bus_poll(const HwBusKind* kind);
void hw_bus_finish_task(const HwBusKind* kind, uint32_t task_id);
void hw_bus_shutdown(const HwBusKind* kind);
int32_t hw_bus_guest_data(HwBusBuffers* buffers, uint32_t address, uint32_t length, uint8_t access,
                          uint8_t** out_data);
int32_t hw_bus_handle(const HwBusKind* kind, int status, uint32_t id);
int hw_bus_call_transaction(const HwBusKind* kind, int32_t handle, uint32_t ops_address, uint32_t count,
                                 int32_t* raw_return);
#if HW_HAS_SYSTEM
void hw_bus_save(HwSystemStream* stream, const HwBusKind* kind);
void hw_bus_restore(HwSystemStream* stream, const HwBusKind* kind);
#endif

/* ---- I2C for programs (i2c.c) ---------------------------------------------- */

/*
 * Devices are named by id (1-based). hw_i2c_open: -WM_ENOTFOUND
 * for an unknown bus, -WM_EINUSE when another program has the address
 * open, -WM_EUNSUPPORTED without a port or buses.
 */
int hw_i2c_open(const char* bus_name, uint32_t length, uint32_t address, uint32_t* out_id);
void hw_i2c_close(uint32_t id);
int hw_i2c_transaction(uint32_t id, const HwI2cOp* ops, uint32_t count);
void hw_i2c_shutdown(void);

/* ---- SPI for programs (spi.c) ---------------------------------------------- */

/*
 * A cs of length 0 takes the whole bus: the program drives chip select
 * itself. Otherwise the library claims the cs pin and drives it around every
 * transaction, and the bus is shared. -WM_EINUSE when that conflicts.
 */
int hw_spi_open(const char* bus_name, uint32_t bus_length, const char* cs, uint32_t cs_length,
                     uint32_t mode, uint32_t frequency_hz, uint32_t* out_id);
void hw_spi_close(uint32_t id);
int hw_spi_transaction(uint32_t id, const HwSpiOp* ops, uint32_t count);
void hw_spi_shutdown(void);

/* ---- 1-Wire for programs (onewire.c) --------------------------------------- */

/*
 * A device by its ROM code, or with rom 0 the whole bus: no other program
 * may then use it, and the program sends RESET and ROM commands itself.
 * -WM_EINUSE when that conflicts or the ROM is taken,
 * -WM_EINVAL for a ROM whose CRC is wrong.
 */
int hw_onewire_open(const char* bus_name, uint32_t length, uint64_t rom, uint32_t* out_id);
void hw_onewire_close(uint32_t id);
int hw_onewire_transaction(uint32_t id, const HwOneWireOp* ops, uint32_t count);

/* Where a ROM search stands, kept by the program between calls. */
typedef struct HwOneWireSearch
{
    uint64_t rom;          /* the last ROM found */
    uint32_t discrepancy;  /* bit (1-64) where the next pass takes the other branch; 0 at the start */
    uint32_t done;         /* the last ROM has been found */
} HwOneWireSearch;

/* The next ROM into state->rom (*out_found 1), or *out_found 0 when there are no more. */
#define HW_ONEWIRE_SEARCH_ALARM 0x01U
int hw_onewire_search(const char* bus_name, uint32_t length, HwOneWireSearch* state, uint32_t flags,
                           uint8_t* out_found);
void hw_onewire_shutdown(void);

/* ---- Counters for programs (counter.c) ------------------------------------- */
#define HW_COUNTER_PROP_KIND      1U
#define HW_COUNTER_PROP_MAX_HZ    2U
#define HW_COUNTER_PROP_FILTER_NS 3U
/* -WM_EINVAL for a mode of the other kind. */
int hw_counter_open(const char* name, uint32_t length, uint32_t mode, uint32_t filter_ns, uint32_t* out_id);
void hw_counter_close(uint32_t id);
int hw_counter_read(uint32_t id, int32_t* out_count);
int hw_counter_write(uint32_t id, int32_t count);
/* Ready for wait.any while the count is below low or above high; INT32_MIN, INT32_MAX stops watching. */
int hw_counter_watch(uint32_t id, int32_t low, int32_t high);
int hw_counter_get(uint32_t id, uint32_t property, uint32_t* out_value);
uint8_t hw_counter_ready(uint32_t id);
/* Events from interrupt handlers, and watched counters read by the library. */
void hw_counter_poll(void);
/* When the library next reads a watched counter, in ms from now (HW_WAIT_FOREVER: none). */
uint32_t hw_counter_next_deadline_ms(void);
void hw_counter_shutdown(void);

/* ---- Analog outputs for programs (dac.c) ----------------------------------- */
#define HW_DAC_PROP_RESOLUTION 1U
#define HW_DAC_PROP_MAX        2U
#define HW_DAC_PROP_FULL_SCALE 3U
#define HW_DAC_PROP_VALUE      4U
/* -WM_EINUSE when another program owns the channel or its pin. */
int hw_dac_open(const char* name, uint32_t length, uint32_t* out_id);
void hw_dac_close(uint32_t id);
/* -WM_EINVAL past the largest value. */
int hw_dac_write(uint32_t id, uint32_t raw);
int hw_dac_write_mv(uint32_t id, uint32_t mv);
int hw_dac_get(uint32_t id, uint32_t property, uint32_t* out_value);
void hw_dac_shutdown(void);

/* ---- Analog inputs for programs (adc.c) ------------------------------------ */
#define HW_ADC_PROP_RESOLUTION 1U
#define HW_ADC_PROP_MAX        2U
#define HW_ADC_PROP_FULL_SCALE 3U
int hw_adc_open(const char* name, uint32_t length, uint32_t* out_id);
int hw_adc_read(uint32_t id, uint32_t* out_raw);
int hw_adc_read_mv(uint32_t id, uint32_t* out_mv);
int hw_adc_get(uint32_t id, uint32_t property, uint32_t* out_value);
void hw_adc_shutdown(void);

/* ---- PWM outputs for programs (pwm.c) -------------------------------------- */
#define HW_PWM_PROP_FREQUENCY 1U
#define HW_PWM_PROP_DUTY      2U
#define HW_PWM_ACTIVE_LOW     0x01U
/* Duty as the program sees it: 0 off .. 65535 fully on. */
int hw_pwm_open(const char* name, uint32_t length, uint32_t frequency_hz, uint32_t flags, uint32_t* out_id);
int hw_pwm_set_duty(uint32_t id, uint32_t duty);
int hw_pwm_set_frequency(uint32_t id, uint32_t frequency_hz);
int hw_pwm_get(uint32_t id, uint32_t property, uint32_t* out_value);
void hw_pwm_close(uint32_t id);
void hw_pwm_shutdown(void);

/* ---- Serial ports for programs (uart.c) ------------------------------------ */
#define HW_UART_PROP_BAUD      1U
#define HW_UART_PROP_AVAILABLE 2U
#define HW_UART_PROP_ERRORS    3U
int hw_uart_open(const char* name, uint32_t length, uint32_t baud, uint32_t format, uint32_t* out_id);
void hw_uart_close(uint32_t id);
uint32_t hw_uart_read(uint32_t id, uint8_t* out, uint32_t max);
int hw_uart_write(uint32_t id, const uint8_t* data, uint32_t size, uint32_t* out_written);
/* 0 when the port can take bytes again; starts a wait otherwise (-WM_EINPROGRESS). */
int hw_uart_wait_writable(uint32_t id, uint32_t timeout_ms);
int hw_uart_get(uint32_t id, uint32_t property, uint32_t* out_value);
uint8_t hw_uart_ready(uint32_t id);
/* Deliver what ports reported from interrupt handlers. */
void hw_uart_poll(void);
void hw_uart_shutdown(void);

/* ---- Pulse trains for programs (pulse.c) ----------------------------------- */
#define HW_PULSE_PROP_RESOLUTION 1U
int hw_pulse_open(const char* name, uint32_t length, uint32_t flags, uint32_t* out_id);
void hw_pulse_close(uint32_t id);
int hw_pulse_send(uint32_t id, const uint32_t* items, uint32_t count, uint32_t carrier_hz);
int hw_pulse_send_bits(uint32_t id, const uint8_t* data, uint32_t length, const uint32_t timing[4]);
/* Items captured in *out_count when done at once; -WM_EINPROGRESS delivers the count on wakeup. */
int hw_pulse_receive(uint32_t id, uint32_t* items, uint32_t max, uint32_t idle_ns, uint32_t timeout_ms,
                          uint32_t* out_count);
int hw_pulse_get(uint32_t id, uint32_t property, uint32_t* out_value);
void hw_pulse_poll(void);
void hw_pulse_finish_task(uint32_t task_id);
void hw_pulse_shutdown(void);

#endif
