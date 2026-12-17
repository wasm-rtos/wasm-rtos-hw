/*
 * One kind, two implementations (vm decision 68): a gpio port of native functions and one made of a
 * .wasm module's exports (wm_object_wasm), each an object of kind hw_gpio_port attached as the same
 * part and driven by the same client, the gpio driver (hw_gpio_open, _set, _get), which must see the
 * same results. A module without read is refused when attached, one with an export of another type
 * when made, and every byte of the store, module and instance made for it comes back (the default
 * engine's memory, counted).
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

    hw_single_shutdown();
    printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures != 0;
}
