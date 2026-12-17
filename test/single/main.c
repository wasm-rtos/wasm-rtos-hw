/*
 * The simple host's test: the interpreter (wasm-rtos-vm), the devices and
 * single/hw_host_single.c, no kernel, run blink.c in slices of fuel. Its
 * pins are pretend, and the button is pressed once while the program waits
 * for it. A port attached alone and detached after the board's leaves the
 * board's in place. The same system, explained, is the mini OS of
 * wasm-rtos-examples.
 *
 * Built with the devices (source/), single/hw_host_single.c and the
 * interpreter's source/wm_*.c, -I include and the interpreter's include/,
 * with -DHW_HAS_SYSTEM=0 (CI; build.sh remakes blink.wasm.h).
 */
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "hw_host_single.h"
#include "wm_wasi.h"
#define BLINK_SECTION
#include "blink.wasm.h"

enum
{
    LED = 13,
    BUTTON = 2
};

static uint8_t g_levels[32];
static unsigned g_led_on, g_idles;

/* The board's gpio port (hw.h): configure(pin, flags), write(pin, level), read(pin). */
static int64_t pin_configure(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method;
    if (args[0] == BUTTON)
        g_levels[BUTTON] = 1; /* pulled up */
    return 0;
}

static int64_t pin_write(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method;
    uint32_t pin = args[0];
    uint8_t level = (uint8_t)args[1];
    if (pin == LED && level && !g_levels[pin])
        ++g_led_on;
    g_levels[pin] = level;
    return 0;
}

/* A port attached alone before the board's, then detached: it must not take the board's port with it. */
static unsigned g_stale_writes;

static int64_t stale_write(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method, (void)args;
    ++g_stale_writes;
    return 0;
}

static int64_t pin_read(const WmObject* self, uint32_t method, const uint32_t* args)
{
    (void)self, (void)method;
    return g_levels[args[0]];
}

static uint32_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

/* While a call waits: on the third idle, the button goes down (an interrupt handler would call hw_gpio_edge). */
static void idle(void)
{
    struct timespec t = {0, 100000};
    if (++g_idles == 3)
    {
        g_levels[BUTTON] = 0;
        hw_gpio_edge(BUTTON, HW_GPIO_EDGE_FALLING);
    }
    nanosleep(&t, NULL);
}

static uint32_t write_out(void* context, WmRuntime* runtime, uint32_t fd, const void* data, uint32_t length)
{
    (void)context, (void)runtime;
    if (!data)
        return 8; /* EBADF: no files */
    fwrite(data, 1, length, fd == 2 ? stderr : stdout);
    return 0;
}

static const WmWasiHost g_wasi = {.write = write_out};

/* WASI calls from the interpreter's module, the rest from the devices. */
static int resolve(void* context, const char* module, uint32_t module_length, const char* name,
                        uint32_t name_length, uint8_t kind, WmExtern* out)
{
    int r = wm_wasi_resolve(&g_wasi, module, module_length, name, name_length, &out->as.func);
    if (r || out->as.func)
    {
        out->kind = WM_EXTERN_FUNC;
        return r;
    }
    return hw_single_resolve(context, module, module_length, name, name_length, kind, out);
}

int main(void)
{
    static const WmMethodCall pins[] = {pin_configure, pin_write, pin_read};
    static const WmMethodCall stale_pins[] = {pin_configure, stale_write, pin_read};
    static const WmObject gpio = {&hw_gpio_port, pins};
    static const WmObject stale = {&hw_gpio_port, stale_pins};
    static const HwPin led = {&hw_pin, "led", LED, HW_GPIO_CAN_OUTPUT, 0};
    static const HwPin button = {&hw_pin, "button", BUTTON, HW_GPIO_CAN_INPUT | HW_GPIO_CAN_PULL_UP | HW_GPIO_CAN_EDGES, 0};
    /* The board as parts: the port before its pins. */
    static const WmPart* const board[] = {&gpio.part, &led.part, &button.part, &wm_error_texts.part, &hw_error_texts.part};
    WmModule* module = NULL;
    WmInstance* instance = NULL;
    WmRuntime* runtime;
    /* The program's store (vm decision 25): its runtime, module, instance and memory go with it. */
    WmStore* store = wm_store_new(NULL);
    WmExtern entry;
    int r;
    uint32_t result = 0;
    unsigned long slices = 0;

    hw_single_init(now_ms, idle);
    if ((r = wm_part_attach(&stale.part)) || (r = wm_parts_attach(board, WM_COUNT(board))) ||
        (r = wm_part_detach(&stale.part)))
    {
        printf("part %s: %s (%d)\n", (*wm_part_failed())->name, wm_reason_text(wm_last_reason()), r);
        return 1;
    }

    runtime = wm_runtime_new(store, 1024, 16);
    if ((r = wm_module_load(&module, store, blink_wasm, blink_wasm_len)) ||
        (r = wm_instance_new(&instance, store, module, runtime, resolve, NULL)) ||
        (r = wm_instance_export(instance, "app_main", 8, &entry)))
    {
        printf("load: %s (%d)\n", wm_reason_text(wm_last_reason()), r);
        return 1;
    }
    hw_single_enter(1, runtime, wm_instance_memory(instance));
    wm_set_fuel(runtime, 20);
    r = wm_call(runtime, entry.as.func, NULL, &result);
    while (r == WM_STOP_FUEL) /* the whole scheduler: one program, slices of fuel */
    {
        ++slices;
        hw_drivers_poll();
        wm_set_fuel(runtime, 20);
        r = wm_resume(runtime, &result);
    }
    hw_single_leave(1);
    printf("blink: %s, result %d (presses), led on %u times, %lu slices\n", r ? wm_reason_text(wm_last_reason()) : "ended", (int)result, g_led_on,
           slices);
    wm_store_free(store);
    wm_parts_detach_all();
    hw_single_shutdown();
    wm_wasi_free();
    return r != 0 || (int)result != 1 || g_led_on != 5 || g_stale_writes != 0;
}
