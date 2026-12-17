/*
 * The registry of drivers and what every driver's calls share: opening by
 * name, properties, ABI errors, names from a program's memory.
 */

#include "hw_internal.h"

#include <stdlib.h>


/*
 * A failure as a program's ABI says it (WR_E..., the same numbers as
 * WM_E... for 1 to 24): what only hosts see maps as it always did.
 */
int32_t hw_abi_error(int status)
{
    switch (-status)
    {
        case WM_EINUSE: return -WR_EBUSY;
        case WM_EROFS: return -WR_EUNSUPPORTED;
        case WM_EIO:
        case WM_EINPROGRESS:
        case WM_EUNLINKABLE: return -WR_EINVAL;
        default: return status;
    }
}

int32_t hw_driver_property(int status, uint32_t value)
{
    return status == 0 ? (int32_t)(value & 0x7FFFFFFFU) : hw_abi_error(status);
}

int32_t hw_driver_open(const HwDriver* driver, uint32_t name_address, uint32_t name_length,
                       int (*opener)(const char* name, uint32_t length, void* context, uint32_t* out_id),
                       void* context)
{
    const char* name = NULL;
    char name_storage[HW_ABI_NAME_MAX];
    uint32_t id = 0U;
    int32_t handle = hw_abi_read_name(name_address, name_length, name_storage, &name);
    int status = 0;

    if (handle < 0)
    {
        return handle;
    }
    if (name == NULL)
    {
        return -WR_EINVAL;
    }
    status = opener(name, name_length, context, &id);
    if (status != 0)
    {
        return status == -WM_EINUSE ? -WR_EINUSE : hw_abi_error(status);
    }
    handle = hw_driver_handle_new(driver, id);
    if (handle < 0 && driver->close != NULL)
    {
        driver->close(id);
    }
    return handle;
}

typedef struct HwBoundCall
{
    const HwDriverCall* call;
    WmFunc* func;
} HwBoundCall;

static struct
{
    const HwDriver* drivers[HW_MAX_DRIVERS];
    uint32_t count;
    /* Functions made by resolution, kept until this registry shuts down. */
    HwBoundCall* bound;
    uint32_t bound_count;
    uint32_t bound_room;
} g_registry;

int hw_driver_add(const HwDriver* driver)
{
    uint32_t index = 0U;

    if (driver == NULL || driver->interface == NULL)
    {
        return -WM_EINVAL;
    }
    for (index = 0U; index < g_registry.count; ++index)
    {
        if (g_registry.drivers[index] == driver)
        {
            return 0;
        }
    }
    if (g_registry.count == HW_MAX_DRIVERS)
    {
        return -WM_ELIMIT;
    }
    g_registry.drivers[g_registry.count++] = driver;
    return 0;
}

static int hw_driver_attach(WmEngine* engine, const WmPart* part)
{
    return hw_part_result(engine, hw_driver_add((const HwDriver*)part));
}

const WmPartKind hw_driver = {.name = "driver", .attach = hw_driver_attach, .default_engine = 1};

uint32_t hw_driver_count(void)
{
    return g_registry.count;
}

const HwDriver* hw_driver_at(uint32_t index)
{
    return index < g_registry.count ? g_registry.drivers[index] : NULL;
}

const HwDriver* hw_driver_find(const char* interface)
{
    uint32_t index = 0U;

    for (index = 0U; index < g_registry.count; ++index)
    {
        if (strcmp(g_registry.drivers[index]->interface, interface) == 0)
        {
            return g_registry.drivers[index];
        }
    }
    return NULL;
}

uint32_t hw_driver_signal_key(const HwDriver* driver, uint32_t id)
{
    uint32_t index = 0U;

    /* Kernel objects use the low type numbers; drivers take theirs from 0x80 up, by place. */
    while (index < g_registry.count && g_registry.drivers[index] != driver)
    {
        ++index;
    }
    return HW_SIGNAL_KEY(0x80U + index, id);
}

void hw_drivers_poll(void)
{
    uint32_t index = 0U;

    for (index = 0U; index < g_registry.count; ++index)
    {
        if (g_registry.drivers[index]->poll != NULL)
        {
            g_registry.drivers[index]->poll();
        }
    }
}

uint32_t hw_drivers_next_deadline_ms(void)
{
    uint32_t next = UINT32_MAX;
    uint32_t index = 0U;

    for (index = 0U; index < g_registry.count; ++index)
    {
        if (g_registry.drivers[index]->next_deadline_ms != NULL)
        {
            uint32_t due = g_registry.drivers[index]->next_deadline_ms();
            if (due < next)
            {
                next = due;
            }
        }
    }
    return next;
}

void hw_drivers_time(void)
{
    uint32_t index = 0U;

    for (index = 0U; index < g_registry.count; ++index)
    {
        if (g_registry.drivers[index]->time != NULL)
        {
            g_registry.drivers[index]->time();
        }
    }
}

void hw_drivers_finish_task(uint32_t task_id)
{
    uint32_t index = 0U;

    for (index = 0U; index < g_registry.count; ++index)
    {
        if (g_registry.drivers[index]->finish_task != NULL)
        {
            g_registry.drivers[index]->finish_task(task_id);
        }
    }
}

void hw_drivers_shutdown(void)
{
    for (uint32_t i = 0U; i < g_registry.bound_count; ++i)
    {
        wm_host_function_free(g_registry.bound[i].func);
    }
    free(g_registry.bound);
    g_registry.bound = NULL;
    g_registry.bound_count = g_registry.bound_room = 0U;
    while (g_registry.count > 0U)
    {
        const HwDriver* driver = g_registry.drivers[--g_registry.count];
        if (driver->shutdown != NULL)
        {
            driver->shutdown();
        }
    }
}

int hw_abi_utf8_valid(const uint8_t* text, uint32_t length)
{
    uint32_t index = 0U;

    while (index < length)
    {
        uint8_t byte = text[index];
        uint32_t extra = byte < 0x80U ? 0U : (byte & 0xE0U) == 0xC0U ? 1U
                       : (byte & 0xF0U) == 0xE0U ? 2U : (byte & 0xF8U) == 0xF0U ? 3U : 4U;
        uint32_t next = 0U;

        if (extra == 4U || (extra == 1U && byte < 0xC2U) || length - index <= extra)
        {
            return 0U;
        }
        for (next = 1U; next <= extra; ++next)
        {
            if ((text[index + next] & 0xC0U) != 0x80U)
            {
                return 0U;
            }
        }
        index += extra + 1U;
    }
    return 1U;
}

/* An optional object name: (0, 0) means none. */
int32_t hw_abi_read_name(uint32_t address, uint32_t length, char* storage, const char** out_name)
{
    *out_name = NULL;
    if (length == 0U)
    {
        return 0;
    }
    if (length > HW_ABI_NAME_MAX)
    {
        return -WR_ETOOLONG;
    }
    if (hw_host_guest_read(address, storage, length) != 0)
    {
        return -WR_EFAULT;
    }
    if (!hw_abi_utf8_valid((const uint8_t*)storage, length))
    {
        return -WR_EINVAL;
    }
    *out_name = storage;
    return 0;
}

int hw_abi_module(const char* module, uint32_t length, const char** out_interface, uint32_t* out_interface_length,
                  uint32_t* out_minor)
{
    const uint32_t prefix_length = (uint32_t)(sizeof(HW_KERNEL_PREFIX) - 1U);
    uint32_t at = prefix_length;
    uint32_t minor = 0U;

    if (length <= prefix_length || memcmp(module, HW_KERNEL_PREFIX, prefix_length) != 0)
    {
        return 0;
    }
    while (at < length && module[at] != '@')
    {
        ++at;
    }
    *out_interface = module + prefix_length;
    *out_interface_length = at - prefix_length;
    if (*out_interface_length == 0U || length < at + 6U || memcmp(module + at, "@1.", 3U) != 0)
    {
        return 0;
    }
    at += 3U;
    if (module[at] < '0' || module[at] > '9' || (module[at] == '0' && module[at + 1U] != '.'))
    {
        return 0;
    }
    while (at < length && module[at] >= '0' && module[at] <= '9' && minor < 1000U)
    {
        minor = minor * 10U + (uint32_t)(module[at++] - '0');
    }
    *out_minor = minor;
    return length - at == 2U && memcmp(module + at, ".0", 2U) == 0;
}

static int hw_name_is(const char* text, uint32_t length, const char* name)
{
    return strlen(name) == length && memcmp(text, name, length) == 0;
}

const HwDriverCall* hw_driver_find_call(const char* interface, uint32_t interface_length, const char* name,
                                        uint32_t name_length, uint32_t minor, int* out_offered)
{
    *out_offered = 0;
    for (uint32_t index = 0U; index < g_registry.count; ++index)
    {
        const HwDriver* driver = g_registry.drivers[index];
        if (!hw_name_is(interface, interface_length, driver->interface))
        {
            continue;
        }
        *out_offered = 1;
        for (uint32_t call = 0U; call < driver->call_count; ++call)
        {
            if (hw_name_is(name, name_length, driver->calls[call].name) && minor >= driver->calls[call].since)
            {
                return &driver->calls[call];
            }
        }
        return NULL;
    }
    return NULL;
}

/* The engine's reading of a signature: the drivers' calls are written as every host function's are. */
int hw_signature(const char* signature, uint8_t params[16], uint32_t* out_param_count, uint8_t* out_result,
                 uint32_t* out_result_count)
{
    return wm_signature(signature, params, out_param_count, out_result, out_result_count);
}

/* The driver's call a device import names, or NULL: any other import, or a call no driver has. */
static const HwDriverCall* hw_import_call(const char* module, uint32_t module_length, const char* name,
                                          uint32_t name_length)
{
    const char* interface = NULL;
    uint32_t interface_length = 0U, minor = 0U;
    int offered = 0;
    if (!hw_abi_module(module, module_length, &interface, &interface_length, &minor))
    {
        return NULL;
    }
    return hw_driver_find_call(interface, interface_length, name, name_length, minor, &offered);
}

/* As a table of imports: each call made once in the engine of the program's store, kept by that engine. */
static int hw_driver_imports_find(WmEngine* engine, const WmModule* program, const char* module,
                                  uint32_t module_length, const char* name, uint32_t name_length, int absent,
                                  WmFunc** out)
{
    const HwDriverCall* call;
    (void)program;
    *out = NULL;
    if (absent || !(call = hw_import_call(module, module_length, name, name_length)))
    {
        return 0;
    }
    return wm_host_function_shared_in(engine, call->signature, call->function, out);
}

const WmHostImports hw_driver_imports = {&wm_host_imports, NULL, NULL, 0, hw_driver_imports_find};

int hw_driver_resolve(void* context, const char* module, uint32_t module_length, const char* name,
                           uint32_t name_length, uint8_t kind, WmExtern* out)
{
    uint32_t param_count = 0U, result_count = 0U;
    uint8_t params[16];
    uint8_t result = 0U;
    const HwDriverCall* call;
    WmFunc* func;
    (void)context;
    out->kind = kind;
    if (kind != WM_EXTERN_FUNC || !(call = hw_import_call(module, module_length, name, name_length)))
    {
        return 0;
    }
    for (uint32_t i = 0U; i < g_registry.bound_count; ++i)
    {
        if (g_registry.bound[i].call == call)
        {
            out->as.func = g_registry.bound[i].func;
            return 0;
        }
    }
    if (wm_signature(call->signature, params, &param_count, &result, &result_count) != 0)
    {
        return wm_fail(WM_EINVAL, WM_REASON_HOST_FUNCTION_SIGNATURE);
    }
    if (g_registry.bound_count == g_registry.bound_room)
    {
        uint32_t room = g_registry.bound_room ? g_registry.bound_room * 2U : 8U;
        void* grown = realloc(g_registry.bound, room * sizeof(*g_registry.bound));
        if (!grown)
        {
            return wm_fail(WM_ENOMEM, WM_REASON_OUT_OF_MEMORY);
        }
        g_registry.bound = grown;
        g_registry.bound_room = room;
    }
    if (!(func = wm_host_function_new(params, param_count, &result, result_count, call->function, NULL)))
    {
        return wm_fail(WM_ENOMEM, WM_REASON_OUT_OF_MEMORY);
    }
    g_registry.bound[g_registry.bound_count].call = call;
    g_registry.bound[g_registry.bound_count++].func = func;
    out->as.func = func;
    return 0;
}

/* A setup call's failure as a part's, in the engine it attaches to: its reason one of the devices' (hw_reasons.def). */
int hw_part_result(WmEngine* engine, int status)
{
    if (!status)
        return 0;
    if (status == -WM_EUNSUPPORTED)
        return wm_fail_in(engine, HW_CODE_OF_NO_PORT, HW_REASON_NO_PORT);
    if (status == -WM_ELIMIT || status == -WM_ENOMEM)
        return wm_fail_in(engine, HW_CODE_OF_NO_ROOM, HW_REASON_NO_ROOM);
    return wm_fail_in(engine, HW_CODE_OF_TAKEN, HW_REASON_TAKEN);
}
