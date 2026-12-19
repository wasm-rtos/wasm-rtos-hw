/*
 * One kind, two implementations (vm decision 68): a gpio port of native functions and one made of a
 * .wasm module's exports (wm_object_wasm), each an object of kind hw_gpio_port attached as the same
 * part and driven by the same client, the gpio driver (hw_gpio_open, _set, _get), which must see the
 * same results. A module without read is refused when attached, one with an export of another type
 * when made, and every byte of the store, module and instance made for it comes back (the default
 * engine's memory, counted). The same for a uart port, whose write takes bytes (vm decision 69): the
 * uart driver (hw_uart_open, _write, _close) sees the same results, and the bytes each port took are
 * the same. Then a display port without fill (the library writes rows) and a pulse port whose receive
 * writes the caller's buffer (B): the display and pulse drivers see the same results, and each port's
 * memory (the frame; what it was sent) is the same. Then an SPI port, whose transaction gets the ops in one
 * call: the native one the library's array, the .wasm one (listed as hw_bus_wasm_port) them laid out in one
 * buffer; the spi driver sees the same results, and each port's state is the same.
 *
 * Built with the devices (source/), single/hw_host_single.c and the interpreter's source/wm_*.c,
 * -I include and the interpreter's include/, -DHW_HAS_SYSTEM=0 (build.sh remakes ports.wasm.h).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hw_host_single.h"
#include "../../source/hw_internal.h" /* the client: the gpio driver's own calls */
#include "ports.wasm.h"

static int g_failures;

static void check(int ok, const char* what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    g_failures += !ok;
}

/* The default engine's memory, counted: what it holds now. */
static size_t g_live;

static void* counted(void* pointer, size_t size)
{
    size_t* header = pointer ? (size_t*)pointer - 2 : NULL;
    size_t* moved;
    if (header)
        g_live -= header[0];
    if (size == 0)
    {
        free(header);
        return NULL;
    }
    if (!(moved = (size_t*)realloc(header, size + 2 * sizeof(size_t))))
    {
        if (header)
            g_live += header[0];
        return NULL;
    }
    moved[0] = size;
    g_live += size;
    return moved + 2;
}

static const WmAllocatorPart g_allocator = {&wm_allocator, counted};

/* The native port (hw.h): levels and modes in arrays, one byte a pin. */
static uint8_t g_levels[256], g_modes[256];

static int64_t native_configure(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method;
    uint32_t pin = args[0], flags = args[1];
    if (pin > 255U)
        return -WM_EINVAL;
    /* An output that starts high is the port's to drive. */
    g_modes[pin] = (uint8_t)flags;
    if ((flags & (HW_GPIO_OUTPUT | HW_GPIO_INIT_HIGH)) == (HW_GPIO_OUTPUT | HW_GPIO_INIT_HIGH))
        g_levels[pin] = 1U;
    return 0;
}

static int64_t native_write(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method;
    uint32_t pin = args[0];
    return pin > 255U ? -WM_EINVAL : (g_levels[pin] = (uint8_t)args[1], 0);
}

static int64_t native_read(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method;
    uint32_t pin = args[0];
    return pin > 255U ? -WM_EINVAL : g_levels[pin];
}

static const WmMethodCall g_native_calls[] = {native_configure, native_write, native_read};
static const WmObject g_native = {&hw_gpio_port, g_native_calls};

/* The native uart port: a send buffer of 8 bytes, as uart.wat's; baud as a 1 MHz clock divides. */
static uint8_t g_sent[8];
static uint32_t g_used;

static int64_t uart_configure(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method;
    return args[1] > 1000000U ? -WM_EINVAL : (int64_t)(1000000U / (1000000U / args[1]));
}

static int64_t uart_write(const WmObject* self, uint32_t method, const uint32_t* args)
{
    uint32_t size = args[1 + WM_POINTER_CELLS], count = sizeof(g_sent) - g_used;
    (void)self, (void)method;
    count = size < count ? size : count;
    memcpy(g_sent + g_used, wm_args_pointer(args + 1), count);
    g_used += count;
    return count;
}

static int64_t uart_close(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method, (void)args;
    g_used = 0U;
    return 0;
}

static const WmMethodCall g_uart_calls[] = {uart_configure, uart_write, uart_close};
static const WmObject g_uart = {&hw_uart_port, g_uart_calls};

/*
 * The native display port: one display of 4 x 2 pixels in RGB565, its memory as display.wat's (the frame,
 * 16 bytes, then the flushes at 16 and the brightness at 20); no fill.
 */
static uint8_t g_screen[24];

static int64_t display_write(const WmObject* self, uint32_t method, const uint32_t* args)
{
    const uint8_t* pixels = (const uint8_t*)wm_args_pointer(args + 6);
    uint32_t row;
    (void)self, (void)method;
    for (row = 0U; row < args[4]; ++row)
        memcpy(g_screen + (args[2] + row) * 8U + args[1] * 2U, pixels + row * args[3] * 2U, args[3] * 2U);
    return 0;
}

static int64_t display_flush(const WmObject* self, uint32_t method, const uint32_t* args)
{
    uint32_t flushes;
    (void)self, (void)method, (void)args;
    memcpy(&flushes, g_screen + 16, 4U);
    ++flushes;
    memcpy(g_screen + 16, &flushes, 4U);
    return 0;
}

static int64_t display_brightness(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method;
    if (args[1] > 200U)
        return -WM_EINVAL;
    memcpy(g_screen + 20, &args[1], 4U);
    return 0;
}

static const WmMethodCall g_display_calls[] = {display_write, NULL, display_flush, display_brightness};
static const WmObject g_display = {&hw_display_port, g_display_calls};

/* The display client: the port attached, then the display driver alone. */
static uint32_t drive_display(const WmObject* port, int32_t trace[16])
{
    static const uint8_t square[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint32_t id = 0U, n = 0U;
    if (wm_part_attach(&port->part) != 0)
        return 0U;
    hw_single_enter(1U, NULL, NULL);
    trace[n++] = hw_display_open("screen", 6, &id);
    trace[n++] = hw_display_write(id, 1U, 0U, 2U, 2U, HW_DISPLAY_RGB565, square, sizeof(square));
    /* No fill: rows of write. */
    trace[n++] = hw_display_fill(id, 0U, 1U, 3U, 1U, HW_DISPLAY_RGB565, 0xABCDU);
    trace[n++] = hw_display_flush(id);
    trace[n++] = hw_display_set_brightness(id, 100U);
    trace[n++] = hw_display_set_brightness(id, 250U);
    hw_display_close(id);
    hw_single_leave(1U);
    trace[n++] = wm_part_detach(&port->part);
    return n;
}

/* The native pulse port: what it is sent logged as pulse.wat's (from 0, its length at 252); captures made up. */
static uint8_t g_pulses[256];

static void pulse_log(const void* data, uint32_t size)
{
    uint32_t used;
    memcpy(&used, g_pulses + 252, 4U);
    memcpy(g_pulses + used, data, size);
    used += size;
    memcpy(g_pulses + 252, &used, 4U);
}

static int64_t pulse_configure(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method;
    return args[0] > 255U ? -WM_EINVAL : 0;
}

static int64_t pulse_send(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method;
    pulse_log(wm_args_pointer(args + 1), args[1 + WM_POINTER_CELLS]);
    pulse_log(&args[2 + WM_POINTER_CELLS], 4U);
    return 0;
}

static int64_t pulse_send_bits(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method;
    pulse_log(wm_args_pointer(args + 1), args[1 + WM_POINTER_CELLS]);
    pulse_log(&args[2 + WM_POINTER_CELLS], 16U);
    return 0;
}

static int64_t pulse_receive(const WmObject* self, uint32_t method, const uint32_t* args)
{
    uint8_t* items = (uint8_t*)wm_args_pointer(args + 1);
    uint32_t count = args[1 + WM_POINTER_CELLS] / 4U, i;
    (void)self, (void)method;
    count = count < 3U ? count : 3U;
    for (i = 0U; i < count; ++i)
    {
        uint32_t item = args[2 + WM_POINTER_CELLS] + i;
        memcpy(items + 4U * i, &item, 4U);
    }
    return count;
}

static int64_t pulse_none(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method, (void)args;
    return 0;
}

static int64_t pulse_resolution(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method, (void)args;
    return 25;
}

static const WmMethodCall g_pulse_calls[] = {pulse_configure, pulse_send,  pulse_send_bits, pulse_receive,
                                             pulse_none,      pulse_none, pulse_resolution};
static const WmObject g_pulse = {&hw_pulse_port, g_pulse_calls};

/* The pulse client: the port attached, then the pulse driver alone; the items it captured after the trace. */
static uint32_t drive_pulse(const WmObject* port, int32_t trace[24])
{
    static const uint32_t items[3] = {HW_PULSE_HIGH | 500U, 250U, HW_PULSE_HIGH | 1000U};
    static const uint8_t bits[2] = {0xA5, 0x3C};
    static const uint32_t timing[4] = {400U, 850U, 800U, 450U};
    uint32_t out = 0U, in = 0U, value = 0U, count = 0U, captured[4] = {0U, 0U, 0U, 0U}, n = 0U;
    if (wm_part_attach(&port->part) != 0)
        return 0U;
    hw_single_enter(1U, NULL, NULL);
    trace[n++] = hw_pulse_open("tx", 2, 0U, &out);
    trace[n++] = hw_pulse_send(out, items, 3U, 38000U);
    trace[n++] = hw_pulse_send_bits(out, bits, 2U, timing);
    trace[n++] = hw_pulse_get(out, HW_PULSE_PROP_RESOLUTION, &value);
    trace[n++] = (int32_t)value;
    hw_pulse_close(out);
    trace[n++] = hw_pulse_open("tx", 2, HW_PULSE_RECEIVE, &in);
    trace[n++] = hw_pulse_receive(in, captured, 4U, 7000U, 10U, &count);
    trace[n++] = (int32_t)count;
    trace[n++] = hw_pulse_receive(in, captured, 2U, 9000U, 10U, &count);
    trace[n++] = (int32_t)count;
    hw_pulse_close(in);
    hw_single_leave(1U);
    trace[n++] = wm_part_detach(&port->part);
    memcpy(trace + n, captured, sizeof(captured));
    return n + 4U;
}

/*
 * The native SPI port, as spi.wat's: a flash that answers its JEDEC id to 9F, a device that answers each byte
 * inverted to a transfer, a write of EE refused with -100; the delays counted, the last mode and frequency kept.
 */
static uint32_t g_spi_state[4]; /* delays, mode, frequency, command */

static int64_t spi_transaction(const WmObject* self, uint32_t method, const uint32_t* args)
{
    static const uint8_t jedec[3] = {0xEF, 0x40, 0x18};
    const HwSpiOp* ops = (const HwSpiOp*)wm_args_pointer(args + 4);
    (void)self, (void)method;
    g_spi_state[1] = args[1], g_spi_state[2] = args[2];
    for (uint32_t i = 0U; i < args[3]; ++i)
    {
        if (ops[i].kind == HW_SPI_DELAY_US)
        {
            g_spi_state[0] += ops[i].length;
            continue;
        }
        for (uint32_t j = 0U; j < ops[i].length; ++j)
        {
            if (ops[i].kind == HW_SPI_WRITE && ops[i].write[j] == 0xEE)
                return -100;
            if (ops[i].kind == HW_SPI_WRITE)
                g_spi_state[3] = ops[i].write[j];
            if (ops[i].kind == HW_SPI_READ)
                ops[i].read[j] = g_spi_state[3] == 0x9FU && j < 3U ? jedec[j] : 0xFF;
            if (ops[i].kind == HW_SPI_TRANSFER)
                ops[i].read[j] = (uint8_t)~ops[i].write[j];
        }
    }
    return 0;
}

static const WmMethodCall g_spi_calls[] = {spi_transaction, NULL};
static const WmObject g_spi = {&hw_spi_port, g_spi_calls};

/*
 * The SPI client: the port listed (part), then the spi driver alone: the flash's id, a delay and a transfer into
 * another buffer, a transfer in place, a refused write. Its statuses and every byte read go into trace.
 */
static uint32_t drive_spi(const WmPart* part, int32_t trace[32])
{
    static const uint8_t command = 0x9F, bad = 0xEE, out[4] = {1, 2, 3, 4};
    uint8_t id[3] = {0, 0, 0}, in[4] = {0, 0, 0, 0}, both[2] = {0x10, 0x20};
    HwSpiOp read_id[2] = {{HW_SPI_WRITE, &command, NULL, 1U}, {HW_SPI_READ, NULL, id, 3U}};
    HwSpiOp transfer[2] = {{HW_SPI_DELAY_US, NULL, NULL, 5U}, {HW_SPI_TRANSFER, out, in, 4U}};
    HwSpiOp in_place[1] = {{HW_SPI_TRANSFER, both, both, 2U}};
    HwSpiOp refused[1] = {{HW_SPI_WRITE, &bad, NULL, 1U}};
    uint32_t device = 0U, n = 0U;
    if (wm_part_attach(part) != 0)
        return 0U;
    hw_single_enter(1U, NULL, NULL);
    trace[n++] = hw_spi_open("spi0", 4, "", 0U, HW_SPI_CPHA | HW_SPI_CPOL, 1000000U, &device);
    trace[n++] = hw_spi_transaction(device, read_id, 2U);
    trace[n++] = id[0], trace[n++] = id[1], trace[n++] = id[2];
    trace[n++] = hw_spi_transaction(device, transfer, 2U);
    trace[n++] = in[0], trace[n++] = in[1], trace[n++] = in[2], trace[n++] = in[3];
    trace[n++] = hw_spi_transaction(device, in_place, 1U);
    trace[n++] = both[0], trace[n++] = both[1];
    trace[n++] = hw_spi_transaction(device, refused, 1U);
    hw_spi_close(device);
    hw_single_leave(1U);
    trace[n++] = wm_part_detach(part);
    return n;
}

/* The uart client: the port attached, then the uart driver alone. */
static uint32_t drive_uart(const WmObject* port, int32_t trace[16])
{
    static const uint8_t hello[] = "hello, port";
    uint32_t id = 0U, value = 0U, written = 0U, n = 0U;
    if (wm_part_attach(&port->part) != 0)
        return 0U;
    /* A port has an owner: the one task of this host. */
    hw_single_enter(1U, NULL, NULL);
    trace[n++] = hw_uart_open("uart1", 5, 300000U, 0U, &id);
    trace[n++] = hw_uart_get(id, HW_UART_PROP_BAUD, &value);
    trace[n++] = (int32_t)value;
    trace[n++] = hw_uart_write(id, hello, 5U, &written);
    trace[n++] = (int32_t)written;
    /* Room for 3 more. */
    trace[n++] = hw_uart_write(id, hello + 5, 6U, &written);
    trace[n++] = (int32_t)written;
    hw_uart_close(id);
    trace[n++] = hw_uart_open("uart1", 5, 2000000U, 0U, &id);
    hw_single_leave(1U);
    trace[n++] = wm_part_detach(&port->part);
    return n;
}

/*
 * The client: the port attached as a part, then the gpio driver alone. Writes what it saw into trace
 * (statuses and levels); its count, or 0 when the port was not taken.
 */
static uint32_t drive(const WmObject* port, int32_t trace[16])
{
    uint32_t led = 0U, button = 0U, level = 9U, n = 0U;
    if (wm_part_attach(&port->part) != 0)
        return 0U;
    trace[n++] = hw_gpio_open("led", 3, HW_GPIO_OUTPUT | HW_GPIO_INIT_HIGH, &led);
    trace[n++] = hw_gpio_get(led, &level);
    trace[n++] = (int32_t)level;
    trace[n++] = hw_gpio_set(led, 0U);
    trace[n++] = hw_gpio_get(led, &level);
    trace[n++] = (int32_t)level;
    trace[n++] = hw_gpio_set(led, 1U);
    trace[n++] = hw_gpio_get(led, &level);
    trace[n++] = (int32_t)level;
    /* Active low, nothing written to it: the port reads 0, the program 1. */
    trace[n++] = hw_gpio_open("button", 6, 0U, &button);
    trace[n++] = hw_gpio_get(button, &level);
    trace[n++] = (int32_t)level;
    hw_gpio_close(led);
    hw_gpio_close(button);
    trace[n++] = wm_part_detach(&port->part);
    return n;
}

/* A module's process: its store, runtime, module and instance. */
typedef struct Process
{
    WmStore* store;
    WmRuntime* runtime;
    WmModule* module;
    WmInstance* instance;
} Process;

static int start(Process* p, const unsigned char* bytes, unsigned int length)
{
    memset(p, 0, sizeof(*p));
    return (p->store = wm_store_new(NULL)) && (p->runtime = wm_runtime_new(p->store, 1024, 16)) &&
           !wm_module_load(&p->module, p->store, bytes, length) &&
           !wm_instance_new(&p->instance, p->store, p->module, p->runtime, NULL, NULL);
}

static void stop(Process* p)
{
    if (p->instance)
        wm_instance_free(p->instance);
    if (p->module)
        wm_module_free(p->module);
    if (p->runtime)
        wm_runtime_free(p->runtime);
    if (p->store)
        wm_store_free(p->store);
}

static uint32_t now_ms(void) { return 0U; }

static void idle(void) {}

int main(void)
{
    static const int32_t expected[] = {0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0};
    int32_t native[16], wasm[16];
    uint32_t native_count, wasm_count;
    WmWasmObject port, refused;
    Process p, bad;
    size_t before;

    check(!wm_part_attach(&g_allocator.part), "the counted allocator, first");
    hw_single_init(now_ms, idle);
    check(!hw_gpio_add_pin("led", 5, HW_GPIO_CAN_INPUT | HW_GPIO_CAN_OUTPUT, 0) &&
              !hw_gpio_add_pin("button", 6, HW_GPIO_CAN_INPUT, HW_GPIO_ACTIVE_LOW),
          "two pins, one active low");

    native_count = drive(&g_native, native);
    check(native_count == WM_COUNT(expected) && !memcmp(native, expected, sizeof(expected)),
          "the client through the native port");
    check(g_modes[5] == (HW_GPIO_OUTPUT | HW_GPIO_INIT_HIGH), "the native port configured");

    check(start(&p, port_wasm, port_wasm_len) && !wm_object_wasm(&port, &hw_gpio_port, p.instance, p.runtime) &&
              port.object.part == &hw_gpio_port,
          "a .wasm module's exports made a port of the same kind");
    wasm_count = drive(&port.object, wasm);
    check(wasm_count == native_count && !memcmp(wasm, native, native_count * sizeof(int32_t)),
          "the same client through the .wasm port: the same results");
    {
        static const uint32_t read[1] = {5U}, write[2] = {300U, 1U};
        check(wm_object_call(&port.object, HW_GPIO_READ, read) == 1 &&
                  wm_object_call(&port.object, HW_GPIO_WRITE, write) == -WM_EINVAL,
              "its methods called alone: a level read, the module's own error its answer");
    }
    stop(&p);

    before = g_live;
    check(start(&bad, missing_wasm, missing_wasm_len) &&
              !wm_object_wasm(&refused, &hw_gpio_port, bad.instance, bad.runtime) &&
              !refused.calls[HW_GPIO_READ] && wm_part_attach(&refused.object.part) == -WM_EINVAL,
          "read not exported: the method NULL, and the port refused as a native one without it");
    stop(&bad);
    check(g_live == before, "its store, module and instance freed, every byte back");

    check(start(&bad, mismatch_wasm, mismatch_wasm_len) &&
              wm_object_wasm(&refused, &hw_gpio_port, bad.instance, bad.runtime) == -WM_EUNLINKABLE &&
              !refused.object.part && !refused.funcs[0] && !refused.funcs[1],
          "an export of another type: refused, nothing bound");
    stop(&bad);
    check(g_live == before, "freed again, every byte back");

    {
        static const int32_t expected_uart[] = {0, 0, 333333, 0, 5, 0, 3, -WM_EINVAL, 0};
        int32_t native_uart[16], wasm_uart[16];
        uint8_t native_sent[8], wasm_sent[8];
        WmWasmObject uart;
        check(!hw_uart_add("uart1", 1U, 2000000U), "a serial port");
        native_count = drive_uart(&g_uart, native_uart);
        memcpy(native_sent, g_sent, 8U);
        check(native_count == WM_COUNT(expected_uart) && !memcmp(native_uart, expected_uart, sizeof(expected_uart)) &&
                  !memcmp(native_sent, "hello, p", 8U),
              "the uart client through the native port: the baud it set, what its buffer took");
        before = g_live;
        check(start(&p, uart_wasm, uart_wasm_len) && !wm_object_wasm(&uart, &hw_uart_port, p.instance, p.runtime),
              "a .wasm module's exports with bytes made a uart port");
        wasm_count = drive_uart(&uart.object, wasm_uart);
        check(!wm_memory_read(wm_instance_memory(p.instance), 0U, wasm_sent, 8U), "its send buffer read");
        check(wasm_count == native_count && !memcmp(wasm_uart, native_uart, native_count * sizeof(int32_t)) &&
                  !memcmp(wasm_sent, native_sent, 8U),
              "the same client through the .wasm port: the same results, the same bytes taken");
        stop(&p);
        check(g_live == before, "the uart's store, module and instance freed, every byte back");
    }

    {
        static const int32_t expected_spi[] = {0, 0, 0xEF, 0x40, 0x18, 0, 0xFE, 0xFD, 0xFC, 0xFB, 0, 0xEF, 0xDF, -100, 0};
        int32_t native_spi[32], wasm_spi[32];
        uint32_t wasm_state[4];
        WmWasmObject spi;
        HwBusWasmPort listed = {&hw_bus_wasm_port, NULL};
        check(!hw_spi_add_bus("spi0", 0U, 20000000U), "an SPI bus");
        native_count = drive_spi(&g_spi.part, native_spi);
        check(native_count == WM_COUNT(expected_spi) && !memcmp(native_spi, expected_spi, sizeof(expected_spi)) &&
                  g_spi_state[0] == 5U && g_spi_state[1] == 3U && g_spi_state[2] == 1000000U,
              "the spi client through the native port: the id read, transfers, the refusal, one call a transaction");
        before = g_live;
        check(start(&p, spi_wasm, spi_wasm_len) && !wm_object_wasm(&spi, &hw_spi_port, p.instance, p.runtime) &&
                  !spi.calls[HW_SPI_PORT_FINISH],
              "a .wasm module's exports made an SPI port, without finish");
        listed.port = &spi.object;
        wasm_count = drive_spi(&listed.part, wasm_spi);
        check(!wm_memory_read(wm_instance_memory(p.instance), 0U, wasm_state, sizeof(wasm_state)), "its state read");
        check(wasm_count == native_count && !memcmp(wasm_spi, native_spi, native_count * sizeof(int32_t)) &&
                  !memcmp(wasm_state, g_spi_state, sizeof(wasm_state)),
              "the same client through the .wasm port listed as hw_bus_wasm_port: the same results and state");
        stop(&p);
        check(g_live == before, "the SPI port's store, module and instance freed, every byte back");
    }

    {
        static const HwDisplayInfo info = {4U, 2U, HW_DISPLAY_RECTANGLE, HW_DISPLAY_RGB565, 0U,
                                           HW_DISPLAY_FORMAT_BIT(HW_DISPLAY_RGB565), 1U, 50U, 0U};
        static const int32_t expected_display[] = {0, 0, 0, 0, 0, -WM_EINVAL, 0};
        int32_t native_display[16], wasm_display[16];
        uint8_t wasm_screen[24];
        WmWasmObject display;
        check(!hw_display_add("screen", 0U, &info), "a display");
        native_count = drive_display(&g_display, native_display);
        check(native_count == WM_COUNT(expected_display) &&
                  !memcmp(native_display, expected_display, sizeof(expected_display)) && g_screen[2] == 1 &&
                  g_screen[8] == 0xCD && g_screen[13] == 0xAB && g_screen[5] == 4 && g_screen[16] == 1 &&
                  g_screen[20] == 100,
              "the display client through the native port: rows for fill, its error its answer");
        before = g_live;
        check(start(&p, display_wasm, display_wasm_len) &&
                  !wm_object_wasm(&display, &hw_display_port, p.instance, p.runtime) &&
                  !display.calls[HW_DISPLAY_FILL],
              "a .wasm module's exports with bytes made a display port, without fill");
        wasm_count = drive_display(&display.object, wasm_display);
        check(!wm_memory_read(wm_instance_memory(p.instance), 0U, wasm_screen, sizeof(wasm_screen)), "its frame read");
        check(wasm_count == native_count && !memcmp(wasm_display, native_display, native_count * sizeof(int32_t)) &&
                  !memcmp(wasm_screen, g_screen, sizeof(g_screen)),
              "the same client through the .wasm port: the same results, the same frame");
        stop(&p);
        check(g_live == before, "the display's store, module and instance freed, every byte back");
    }

    {
        static const int32_t expected_pulse[] = {0, 0, 0, 0, 25, 0, 0, 3, 0, 2, 0, 9000, 9001, 7002, 0};
        int32_t native_pulse[24], wasm_pulse[24];
        uint8_t wasm_pulses[256];
        WmWasmObject pulse;
        check(!hw_gpio_add_pin("tx", 7, HW_GPIO_CAN_INPUT | HW_GPIO_CAN_OUTPUT | HW_GPIO_CAN_PULSE, 0) &&
                  !wm_part_attach(&g_native.part),
              "a pin that pulses, on the native gpio port");
        native_count = drive_pulse(&g_pulse, native_pulse);
        check(native_count == WM_COUNT(expected_pulse) && !memcmp(native_pulse, expected_pulse, sizeof(expected_pulse)) &&
                  g_pulses[252] == 3 * 4 + 4 + 2 + 16,
              "the pulse client through the native port: items as bytes, the times, captures written back");
        before = g_live;
        check(start(&p, pulse_wasm, pulse_wasm_len) && !wm_object_wasm(&pulse, &hw_pulse_port, p.instance, p.runtime),
              "a .wasm module's exports with bytes made a pulse port");
        wasm_count = drive_pulse(&pulse.object, wasm_pulse);
        check(!wm_memory_read(wm_instance_memory(p.instance), 0U, wasm_pulses, sizeof(wasm_pulses)), "its log read");
        check(wasm_count == native_count && !memcmp(wasm_pulse, native_pulse, native_count * sizeof(int32_t)) &&
                  !memcmp(wasm_pulses, g_pulses, sizeof(g_pulses)),
              "the same client through the .wasm port: the same results, the same bytes sent");
        stop(&p);
        check(g_live == before, "the pulse port's store, module and instance freed, every byte back");
        check(!wm_part_detach(&g_native.part), "the gpio port detached");
    }

    hw_single_shutdown();
    printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures != 0;
}
