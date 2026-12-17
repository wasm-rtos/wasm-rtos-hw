/*
 * The devices' imports bound in a program's engine (hw_driver_imports), on
 * the public API alone: a driver of the test's own registered once; two
 * engines of wm_engine_new, each with its allocator counted and the part
 * hw_driver_imports, each make the driver's call in their own memory, made
 * once and found again; an engine is refused while its store or module
 * lives, and freed with every byte back, the functions it bound going with
 * its table, while the other goes on. The default engine binds the same
 * call through hw_driver_resolve, as before, and through the part. Without
 * WM_STORE_BYTES there is the default engine only.
 *
 * Built with the devices (source/), single/hw_host_single.c and the
 * interpreter's source/wm_*.c, -I include and the interpreter's include/,
 * -DHW_HAS_SYSTEM=0, with and without -DWM_STORE_BYTES=1 (CI; build.sh
 * remakes ping.wasm.h).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hw_driver.h"
#include "ping.wasm.h"

static int g_failures;

static void check(int ok, const char* what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    g_failures += !ok;
}

/* The driver's one call: its argument and one. */
static int ping(WmRuntime* runtime, void* user, uint32_t* slots, WmMemory* memory)
{
    (void)runtime, (void)user, (void)memory;
    slots[0] = slots[0] + 1U;
    return 0;
}

static const HwDriverCall g_calls[] = {{"ping", "i(i)", ping, 0}};
static const HwDriver g_demo = {.part = &hw_driver, .interface = "demo", .calls = g_calls, .call_count = 1};
static const char g_module[] = "wasm-rtos:kernel/demo@1.0.0";
/* A gpio port that answers 0 to everything: configure, write, and read's level. */
static int64_t port_zero(const WmObject* self, uint32_t method, const uint32_t* args) { return (void)self, (void)method, (void)args, 0; }
static const WmMethodCall g_port_calls[] = {port_zero, port_zero, port_zero};
static const WmObject g_port = {&hw_gpio_port, g_port_calls};

/* Each engine's memory, counted: what it holds now. */
static size_t g_live[2];

static void* counted(size_t* live, void* pointer, size_t size)
{
    size_t* header = pointer ? (size_t*)pointer - 2 : NULL;
    size_t* moved;
    if (header)
        *live -= header[0];
    if (size == 0)
    {
        free(header);
        return NULL;
    }
    if (!(moved = (size_t*)realloc(header, size + 2 * sizeof(size_t))))
    {
        if (header)
            *live += header[0];
        return NULL;
    }
    moved[0] = size;
    *live += size;
    return moved + 2;
}

static void* first_heap(void* pointer, size_t size) { return counted(&g_live[0], pointer, size); }
static void* second_heap(void* pointer, size_t size) { return counted(&g_live[1], pointer, size); }

static const WmAllocatorPart g_first_allocator = {&wm_allocator, first_heap};
static const WmAllocatorPart g_second_allocator = {&wm_allocator, second_heap};
static const WmPart* const g_first_parts[] = {&g_first_allocator.part, &hw_driver_imports.part};
static const WmPart* const g_second_parts[] = {&g_second_allocator.part, &hw_driver_imports.part};

/* A program of one engine: its store, runtime and instance, imports bound by resolve. */
typedef struct Process
{
    WmStore* store;
    WmRuntime* runtime;
    WmInstance* instance;
    WmFunc* run;
} Process;

static int start(Process* p, WmEngine* engine, WmModule* module, WmResolver resolve, void* context)
{
    WmExtern run;
    memset(p, 0, sizeof(*p));
    return (p->store = wm_store_new_in(engine, NULL)) && (p->runtime = wm_runtime_new(p->store, 4096, 64)) &&
           !wm_instance_new(&p->instance, p->store, module, p->runtime, resolve, context) &&
           !wm_instance_export(p->instance, "run", 3, &run) && (p->run = run.as.func) != NULL;
}

static uint32_t run(Process* p, uint32_t argument)
{
    uint32_t result = 0;
    return p->run && !wm_call(p->runtime, p->run, &argument, &result) ? result : 0xFFFFFFFFU;
}

/* The function a program's import of ping binds to, NULL when none. */
static WmFunc* bound(const WmModule* program)
{
    WmFunc* out = NULL;
    return wm_host_import_find(program, g_module, sizeof(g_module) - 1U, "ping", 4, &out) ? NULL : out;
}

/* As before: hw_driver_resolve, on the default engine, its functions kept until hw_drivers_shutdown. */
static void default_engine(void)
{
    WmModule* program = NULL;
    Process p;
    check(!wm_module_load(&program, NULL, ping_wasm, ping_wasm_len) &&
              start(&p, wm_store_engine(NULL), program, hw_driver_resolve, NULL) && run(&p, 41) == 42,
          "the default engine binds the call through hw_driver_resolve");
    wm_store_free(p.store);

    /* The part on the default engine: its functions go when it is detached. */
    check(!wm_part_attach(&hw_driver_imports.part) &&
              start(&p, wm_store_engine(NULL), program, wm_host_imports_resolve, program) && run(&p, 1) == 2,
          "and through hw_driver_imports listed as its part");
    wm_store_free(p.store);
    check(!wm_part_detach(&hw_driver_imports.part), "the part detached from the default engine");
    wm_module_free(program);
}

static void two_engines(void)
{
    WmEngine* first = wm_engine_new();
    WmEngine* second = wm_engine_new();
    WmModule *first_program = NULL, *second_program = NULL;
    WmFunc *first_ping, *second_ping;
    Process a, b;
    size_t before;
    if (!first || !second)
    {
        check(!first && !second && wm_last_reason() == WM_REASON_ENGINE_NEEDS_STORE_BYTES,
              "without WM_STORE_BYTES, the default engine only");
        return;
    }
    check(!wm_parts_attach_in(first, g_first_parts, 2) && !wm_parts_attach_in(second, g_second_parts, 2),
          "two engines, each with its allocator and hw_driver_imports");
    check(wm_part_attach_in(second, &g_demo.part) == -WM_EUNSUPPORTED &&
              wm_last_reason_in(second) == WM_REASON_PART_DEFAULT_ENGINE_ONLY && wm_part_failed_in(second) == &g_demo.part &&
              wm_part_attach_in(second, &g_port.part) == -WM_EUNSUPPORTED && wm_part_failed_in(second) == &g_port.part &&
              wm_last_reason() != WM_REASON_PART_DEFAULT_ENGINE_ONLY,
          "another engine refuses a driver and a port, the host's for every engine, the reason its own");
    check(!wm_module_load_in(first, &first_program, ping_wasm, ping_wasm_len) &&
              !wm_module_load_in(second, &second_program, ping_wasm, ping_wasm_len) &&
              wm_module_engine(first_program) == first && wm_module_engine(second_program) == second,
          "the program shared in each");

    first_ping = bound(first_program);
    before = g_live[0];
    second_ping = bound(second_program);
    check(first_ping && second_ping && first_ping != second_ping && g_live[0] == before,
          "each engine makes the driver's call of its own, the second's not in the first's memory");
    check(bound(first_program) == first_ping && bound(second_program) == second_ping,
          "found again: the same function, made once in each");
    check(start(&a, first, first_program, wm_host_imports_resolve, first_program) &&
              start(&b, second, second_program, wm_host_imports_resolve, second_program) && run(&a, 1) == 2 &&
              run(&b, 10) == 11,
          "a program of each engine calls the driver");

    check(wm_engine_free(second) == -WM_EBUSY && wm_last_reason_in(second) == WM_REASON_ENGINE_IN_USE &&
              run(&b, 20) == 21,
          "an engine with a store and a module refuses to be freed, and goes on");
    wm_store_free(b.store);
    wm_module_free(second_program);
    check(wm_engine_free(second) == 0 && g_live[1] == 0,
          "freed: the functions it bound went with its table, every byte back to its allocator");

    check(run(&a, 30) == 31 && bound(first_program) == first_ping, "the first engine goes on with its own");
    wm_store_free(a.store);
    wm_module_free(first_program);
    check(wm_engine_free(first) == 0 && g_live[0] == 0, "the first freed in turn, every byte back");
}

int main(void)
{
    check(!wm_part_attach(&g_demo.part), "a driver of the test's own, registered once for every engine");
    default_engine();
    two_engines();
    hw_drivers_shutdown();
    printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures != 0;
}
