/*
 * Counters: pulse counters and quadrature encoders the platform's hardware
 * runs. A program owns a counter, reads and sets its count, and may wait
 * for the count to leave a window: through the hardware's own watch
 * points, or by the library reading the count every HW_COUNTER_POLL_MS.
 */

#include "hw_internal.h"

#include <stdlib.h>
#include <string.h>

/* The hardware's watch point fired, recorded by interrupt handlers and taken by the library. */

/* Allocated when the platform registers the counter. */
typedef struct HwCounterState
{
    uint32_t unit;
    /* The part's own name: it stays while attached. */
    const char* name;
    uint8_t name_length;
    HwCounterInfo info;
    /* Owning task id, 0 when free. */
    uint32_t owner;
    /* What it counts, as the program opened it. */
    uint32_t mode;
    uint32_t filter_ns;
    /* The window of watch; watching is off when it covers every count. */
    int32_t low;
    int32_t high;
    uint8_t watching;
    /* The count was outside the window when last read. */
    uint8_t outside;
    uint32_t last_poll_ms;
    HwIsrFlag event;
} HwCounterState;


static struct
{
    HwCounterState* counters[HW_COUNTER_MAX];
} g_counter;
/* The port listed (it stays while attached), or NULL. */
static const WmObject* g_counter_port;

static HwCounterState* hw_counter_slot(uint32_t id)
{
    return id >= 1U && id <= HW_COUNTER_MAX ? g_counter.counters[id - 1U] : NULL;
}

/* An open counter: the slot when its owner holds it. */
static HwCounterState* hw_counter_open_slot(uint32_t id)
{
    HwCounterState* counter = hw_counter_slot(id);
    return counter != NULL && counter->owner != 0U ? counter : NULL;
}

int hw_counter_port_set(const WmObject* port)
{
    if (port == NULL)
    {
        g_counter_port = NULL;
        return 0;
    }
    if (port->calls[HW_COUNTER_START] == NULL || port->calls[HW_COUNTER_READ] == NULL ||
        port->calls[HW_COUNTER_WRITE] == NULL || port->calls[HW_COUNTER_STOP] == NULL)
    {
        return -WM_EINVAL;
    }
    g_counter_port = port;
    return 0;
}

extern const HwDriver hw_counter_driver;

/* The port's start of counter's unit: 0, the filter it applies noted, or a negative error. */
static int hw_counter_port_start(HwCounterState* counter, uint32_t mode, uint32_t filter_ns)
{
    uint32_t args[3] = {counter->unit, mode, filter_ns};
    int32_t applied = (int32_t)wm_object_call(g_counter_port, HW_COUNTER_START, args);

    if (applied < 0)
    {
        return applied;
    }
    counter->filter_ns = (uint32_t)applied;
    return 0;
}

/* The port's count of unit (read answers an i64: the count's 32 bits, or an error below 0). */
static int hw_counter_port_read(uint32_t unit, int32_t* out_count)
{
    uint32_t args[1] = {unit};
    int64_t answer = wm_object_call(g_counter_port, HW_COUNTER_READ, args);

    if (answer < 0)
    {
        return (int)answer;
    }
    *out_count = (int32_t)(uint32_t)answer;
    return 0;
}

/* The port's method on unit with two values (write, watch): 0 or a negative error. */
static int hw_counter_port_set_values(uint32_t method, uint32_t unit, int32_t a, int32_t b)
{
    uint32_t args[3] = {unit, (uint32_t)a, (uint32_t)b};
    int32_t answer = (int32_t)wm_object_call(g_counter_port, method, args);
    return answer < 0 ? answer : 0;
}

/* The port stops unit. */
static void hw_counter_port_stop(uint32_t unit)
{
    uint32_t args[1] = {unit};
    (void)wm_object_call(g_counter_port, HW_COUNTER_STOP, args);
}

int hw_counter_add(const char* name, uint32_t unit, const HwCounterInfo* info)
{
    size_t length = name != NULL ? strlen(name) : 0U;
    HwCounterState* slot = NULL;
    uint32_t free_index = HW_COUNTER_MAX;
    uint32_t index = 0U;

    if (length == 0U || length > HW_COUNTER_NAME_MAX || info == NULL ||
        (info->kind != HW_COUNTER_PULSE && info->kind != HW_COUNTER_QUADRATURE))
    {
        return -WM_EINVAL;
    }
    for (index = 0U; index < HW_COUNTER_MAX; ++index)
    {
        HwCounterState* entry = g_counter.counters[index];
        if (entry != NULL && (entry->unit == unit ||
                              (entry->name_length == length && memcmp(entry->name, name, length) == 0)))
        {
            return -WM_EINUSE;
        }
        if (entry == NULL && free_index == HW_COUNTER_MAX)
        {
            free_index = index;
        }
    }
    if (free_index == HW_COUNTER_MAX)
    {
        return -WM_ELIMIT;
    }
    slot = (HwCounterState*)calloc(1U, sizeof(HwCounterState));
    if (slot == NULL)
    {
        return -WM_ENOMEM;
    }
    slot->unit = unit;
    slot->name = name;
    slot->name_length = (uint8_t)length;
    slot->info = *info;
    g_counter.counters[free_index] = slot;
    /* A platform with these devices gives programs the counter interface. */
    if (hw_driver_add(&hw_counter_driver) != 0)
    {
        return -WM_ELIMIT;
    }
    return 0;
}

uint32_t hw_counter_get_owner(uint32_t unit)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_COUNTER_MAX; ++index)
    {
        if (g_counter.counters[index] != NULL && g_counter.counters[index]->unit == unit)
        {
            return g_counter.counters[index]->owner;
        }
    }
    return 0U;
}

void hw_counter_event(uint32_t unit)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_COUNTER_MAX; ++index)
    {
        HwCounterState* counter = g_counter.counters[index];
        if (counter != NULL && counter->unit == unit)
        {
            hw_isr_flag_set(&(counter->event));
            return;
        }
    }
}

static uint8_t hw_counter_mode_fits(uint8_t kind, uint32_t mode)
{
    return kind == HW_COUNTER_PULSE ? mode >= HW_COUNTER_RISING && mode <= HW_COUNTER_BOTH
                                    : mode >= HW_COUNTER_X1 && mode <= HW_COUNTER_X4;
}

int hw_counter_open(const char* name, uint32_t length, uint32_t mode, uint32_t filter_ns, uint32_t* out_id)
{
    HwCounterState* counter = NULL;
    uint8_t any = 0U;
    uint32_t id = 0U;
    uint32_t index = 0U;
    int status = 0;

    for (index = 0U; index < HW_COUNTER_MAX; ++index)
    {
        HwCounterState* entry = g_counter.counters[index];
        any |= entry != NULL;
        if (counter == NULL && entry != NULL && entry->name_length == length && memcmp(entry->name, name, length) == 0)
        {
            counter = entry;
            id = index + 1U;
        }
    }
    if (g_counter_port == NULL || (counter == NULL && !any))
    {
        return -WM_EUNSUPPORTED;
    }
    if (counter == NULL)
    {
        return -WM_ENOTFOUND;
    }
    if (!hw_counter_mode_fits(counter->info.kind, mode))
    {
        return -WM_EINVAL;
    }
    if (counter->owner != 0U)
    {
        return -WM_EINUSE;
    }
    status = hw_counter_port_start(counter, mode, filter_ns);
    if (status != 0)
    {
        return status;
    }
    counter->owner = hw_host_task_id();
    counter->mode = mode;
    counter->low = INT32_MIN;
    counter->high = INT32_MAX;
    counter->watching = 0U;
    counter->outside = 0U;
    (void)hw_isr_flag_take(&(counter->event));
    *out_id = id;
    return 0;
}

void hw_counter_close(uint32_t id)
{
    HwCounterState* counter = hw_counter_open_slot(id);

    if (counter == NULL)
    {
        return;
    }
    if (g_counter_port != NULL)
    {
        hw_counter_port_stop(counter->unit);
    }
    counter->owner = 0U;
    counter->watching = 0U;
    counter->outside = 0U;
}

int hw_counter_read(uint32_t id, int32_t* out_count)
{
    HwCounterState* counter = hw_counter_open_slot(id);

    if (counter == NULL)
    {
        return -WM_EINVAL;
    }
    return g_counter_port != NULL ? hw_counter_port_read(counter->unit, out_count) : -WM_EUNSUPPORTED;
}

/* Read the count and note whether it left the window; 1 when that changed to outside. */
static uint8_t hw_counter_check(HwCounterState* counter)
{
    int32_t count = 0;
    uint8_t was = counter->outside;

    if (!counter->watching || hw_counter_port_read(counter->unit, &count) != 0)
    {
        return 0U;
    }
    counter->outside = count < counter->low || count > counter->high;
    return counter->outside && !was;
}

int hw_counter_write(uint32_t id, int32_t count)
{
    HwCounterState* counter = hw_counter_open_slot(id);
    int status = 0;

    if (counter == NULL)
    {
        return -WM_EINVAL;
    }
    if (g_counter_port == NULL)
    {
        return -WM_EUNSUPPORTED;
    }
    status = hw_counter_port_set_values(HW_COUNTER_WRITE, counter->unit, count, 0);
    if (status == 0 && counter->watching)
    {
        counter->outside = count < counter->low || count > counter->high;
    }
    return status;
}

int hw_counter_watch(uint32_t id, int32_t low, int32_t high)
{
    HwCounterState* counter = hw_counter_open_slot(id);
    int status = 0;

    if (counter == NULL || low > high)
    {
        return -WM_EINVAL;
    }
    if (g_counter_port == NULL)
    {
        return -WM_EUNSUPPORTED;
    }
    counter->low = low;
    counter->high = high;
    counter->watching = low != INT32_MIN || high != INT32_MAX;
    counter->outside = 0U;
    counter->last_poll_ms = hw_host_tick_ms();
    if (g_counter_port->calls[HW_COUNTER_WATCH] != NULL)
    {
        status = hw_counter_port_set_values(HW_COUNTER_WATCH, counter->unit, low, high);
        if (status != 0)
        {
            counter->watching = 0U;
            return status;
        }
    }
    /* The count may be outside already. */
    (void)hw_counter_check(counter);
    return 0;
}

int hw_counter_get(uint32_t id, uint32_t property, uint32_t* out_value)
{
    HwCounterState* counter = hw_counter_open_slot(id);

    if (counter == NULL)
    {
        return -WM_EINVAL;
    }
    switch (property)
    {
        case HW_COUNTER_PROP_KIND:
            *out_value = counter->info.kind;
            return 0;
        case HW_COUNTER_PROP_MAX_HZ:
            *out_value = counter->info.max_hz;
            return 0;
        case HW_COUNTER_PROP_FILTER_NS:
            *out_value = counter->filter_ns;
            return 0;
        default:
            return -WM_EUNSUPPORTED;
    }
}

uint8_t hw_counter_ready(uint32_t id)
{
    HwCounterState* counter = hw_counter_open_slot(id);
    return counter != NULL && counter->watching && counter->outside;
}

void hw_counter_poll(void)
{
    uint32_t now = hw_host_tick_ms();
    uint8_t changed = 0U;
    uint32_t index = 0U;

    if (g_counter_port == NULL)
    {
        return;
    }
    for (index = 0U; index < HW_COUNTER_MAX; ++index)
    {
        HwCounterState* counter = g_counter.counters[index];
        uint8_t due = 0U;
        if (counter == NULL || counter->owner == 0U)
        {
            continue;
        }
        if (hw_isr_flag_take(&(counter->event)))
        {
            due = 1U;
        }
        if (counter->watching && g_counter_port->calls[HW_COUNTER_WATCH] == NULL &&
            now - counter->last_poll_ms >= HW_COUNTER_POLL_MS)
        {
            counter->last_poll_ms = now;
            due = 1U;
        }
        if (due && hw_counter_check(counter))
        {
            changed = 1U;
        }
    }
    if (changed)
    {
        hw_host_wait_any_recheck();
    }
}

uint32_t hw_counter_next_deadline_ms(void)
{
    uint32_t now = hw_host_tick_ms();
    uint32_t soonest = HW_WAIT_FOREVER;
    uint32_t index = 0U;

    if (g_counter_port == NULL || g_counter_port->calls[HW_COUNTER_WATCH] != NULL)
    {
        return HW_WAIT_FOREVER;
    }
    for (index = 0U; index < HW_COUNTER_MAX; ++index)
    {
        HwCounterState* counter = g_counter.counters[index];
        uint32_t elapsed = 0U;
        uint32_t remaining = 0U;
        if (counter == NULL || counter->owner == 0U || !counter->watching || counter->outside)
        {
            continue;
        }
        elapsed = now - counter->last_poll_ms;
        remaining = elapsed >= HW_COUNTER_POLL_MS ? 0U : HW_COUNTER_POLL_MS - elapsed;
        if (remaining < soonest)
        {
            soonest = remaining;
        }
    }
    return soonest;
}

void hw_counter_shutdown(void)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_COUNTER_MAX; ++index)
    {
        free(g_counter.counters[index]);
    }
    memset(&g_counter, 0, sizeof(g_counter));
    g_counter_port = NULL;
}

/* ---------------------------------------------------------------------------
 * Saving the whole system: each counter a task holds, by name, with what
 * it counts, its window and the count
 * ------------------------------------------------------------------------ */

#if HW_HAS_SYSTEM
static void hw_counter_save(HwSystemStream* stream)
{
    uint32_t count = 0U;
    uint32_t index = 0U;

    for (index = 0U; index < HW_COUNTER_MAX; ++index)
    {
        count += g_counter.counters[index] != NULL && g_counter.counters[index]->owner != 0U ? 1U : 0U;
    }
    hw_host_system_put32(stream, count);
    for (index = 0U; index < HW_COUNTER_MAX; ++index)
    {
        const HwCounterState* counter = g_counter.counters[index];
        int32_t value = 0;

        if (counter == NULL || counter->owner == 0U)
        {
            continue;
        }
        if (hw_counter_port_read(counter->unit, &value) != 0)
        {
            HW_REFUSE(stream, COUNTER_UNREADABLE);
            return;
        }
        hw_host_system_put32(stream, index + 1U);
        hw_host_system_put32(stream, counter->owner);
        hw_host_system_put_bytes(stream, counter->name, counter->name_length);
        hw_host_system_put32(stream, counter->mode);
        hw_host_system_put32(stream, counter->filter_ns);
        hw_host_system_put32(stream, (uint32_t)value);
        hw_host_system_put32(stream, (uint32_t)counter->low);
        hw_host_system_put32(stream, (uint32_t)counter->high);
        hw_host_system_put32(stream, counter->watching);
        hw_host_system_put32(stream, counter->outside);
        hw_host_system_put32(stream, counter->last_poll_ms);
    }
}

static void hw_counter_restore(HwSystemStream* stream)
{
    uint32_t count = hw_host_system_get_max(stream, HW_COUNTER_MAX);
    uint32_t read = 0U;

    for (read = 0U; read < count && hw_host_system_ok(stream); ++read)
    {
        char name[HW_COUNTER_NAME_MAX];
        uint32_t old_id = hw_host_system_get32(stream);
        uint32_t owner = hw_host_system_get32(stream);
        uint32_t length = hw_host_system_get_bytes(stream, name, sizeof(name));
        uint32_t mode = hw_host_system_get32(stream);
        uint32_t filter_ns = hw_host_system_get32(stream);
        int32_t value = (int32_t)hw_host_system_get32(stream);
        int32_t low = (int32_t)hw_host_system_get32(stream);
        int32_t high = (int32_t)hw_host_system_get32(stream);
        uint8_t watching = (uint8_t)hw_host_system_get_max(stream, 1U);
        uint8_t outside = (uint8_t)hw_host_system_get_max(stream, 1U);
        uint32_t last_poll_ms = hw_host_system_get32(stream);
        HwCounterState* counter = NULL;
        uint32_t id = 0U;
        uint32_t index = 0U;
        int status = 0;

        if (!hw_host_system_ok(stream))
        {
            return;
        }
        for (index = 0U; index < HW_COUNTER_MAX; ++index)
        {
            HwCounterState* entry = g_counter.counters[index];
            if (counter == NULL && entry != NULL && entry->name_length == length &&
                memcmp(entry->name, name, length) == 0)
            {
                counter = entry;
                id = index + 1U;
            }
        }
        if (counter == NULL || g_counter_port == NULL)
        {
            hw_host_system_device(stream, &hw_counter_driver, old_id, 0U, 0U);
            continue;
        }
        if (counter->owner != 0U || owner == 0U || low > high)
        {
            hw_host_system_fail(stream, -WM_EINVAL);
            return;
        }
        status = hw_counter_mode_fits(counter->info.kind, mode)
            ? hw_counter_port_start(counter, mode, filter_ns)
            : -WM_EUNSUPPORTED;
        if (status == 0)
        {
            status = hw_counter_port_set_values(HW_COUNTER_WRITE, counter->unit, value, 0);
            if (status != 0)
            {
                hw_counter_port_stop(counter->unit);
            }
        }
        /* The window as the program set it; a port that watches is told again. */
        if (status == 0 && watching && g_counter_port->calls[HW_COUNTER_WATCH] != NULL)
        {
            status = hw_counter_port_set_values(HW_COUNTER_WATCH, counter->unit, low, high);
            if (status != 0)
            {
                hw_counter_port_stop(counter->unit);
            }
        }
        if (status != 0)
        {
            hw_host_system_device(stream, &hw_counter_driver, old_id, 0U, HW_REASON_DEVICE_NOT_SET_UP);
            continue;
        }
        counter->owner = owner;
        counter->mode = mode;
        counter->low = low;
        counter->high = high;
        counter->watching = watching;
        counter->outside = outside;
        /* Polled at the same moments as before the sleep. */
        counter->last_poll_ms = last_poll_ms;
        (void)hw_isr_flag_take(&(counter->event));
        hw_host_system_device(stream, &hw_counter_driver, old_id, id, 0U);
    }
}
#endif

/* ---------------------------------------------------------------------------
 * The counter interface for programs
 * ------------------------------------------------------------------------ */

typedef struct HwAbiCounterOpen
{
    uint32_t mode;
    uint32_t filter_ns;
} HwAbiCounterOpen;

static int hw_counter_call_opener(const char* name, uint32_t length, void* context, uint32_t* out_id)
{
    const HwAbiCounterOpen* open = (const HwAbiCounterOpen*)context;
    return hw_counter_open(name, length, open->mode, open->filter_ns, out_id);
}

static HW_HOST_FUNCTION(hw_counter_call_open)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(uint32_t, name_address);
    HW_HOST_ARG(uint32_t, name_length);
    HW_HOST_ARG(uint32_t, mode);
    HW_HOST_ARG(uint32_t, filter_ns);
    HwAbiCounterOpen open = { mode, filter_ns };
    HW_ABI_UNUSED();

    HW_HOST_RETURN(hw_driver_open(&hw_counter_driver, name_address, name_length, hw_counter_call_opener, &open));
}

/* The count is signed, so it goes to memory: 4 bytes, little-endian. */
static HW_HOST_FUNCTION(hw_counter_call_read)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, out_address);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_counter_driver, handle, &id);
    int32_t count = 0;
    int status = 0;
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    if (hw_host_guest_check(out_address, sizeof(count)) != 0)
    {
        HW_HOST_RETURN(-WR_EFAULT);
    }
    status = hw_counter_read(id, &count);
    if (status == 0)
    {
        (void)hw_host_guest_write(out_address, &count, sizeof(count));
    }
    HW_HOST_RETURN(hw_abi_error(status));
}

static HW_HOST_FUNCTION(hw_counter_call_set)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(int32_t, count);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_counter_driver, handle, &id);
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    HW_HOST_RETURN(hw_abi_error(hw_counter_write(id, count)));
}

static HW_HOST_FUNCTION(hw_counter_call_watch)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(int32_t, low);
    HW_HOST_ARG(int32_t, high);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_counter_driver, handle, &id);
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    HW_HOST_RETURN(hw_abi_error(hw_counter_watch(id, low, high)));
}

static HW_HOST_FUNCTION(hw_counter_call_get)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, property);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_counter_driver, handle, &id);
    uint32_t value = 0U;
    int status = 0;
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    status = hw_counter_get(id, property, &value);
    HW_HOST_RETURN(hw_driver_property(status, value));
}

static const HwDriverCall hw_counter_calls[] =
{
    { "open", "i(iiii)", hw_counter_call_open, 7U },
    { "read", "i(ii)", hw_counter_call_read, 7U },
    { "set", "i(ii)", hw_counter_call_set, 7U },
    { "watch", "i(iii)", hw_counter_call_watch, 7U },
    { "get", "i(ii)", hw_counter_call_get, 7U },
};

const HwDriver hw_counter_driver =
{
    .interface = "counter",
    .calls = hw_counter_calls,
    .call_count = (uint32_t)(sizeof(hw_counter_calls) / sizeof(hw_counter_calls[0])),
    .close = hw_counter_close,
    .ready = hw_counter_ready,
    .poll = hw_counter_poll,
    .next_deadline_ms = hw_counter_next_deadline_ms,
    .shutdown = hw_counter_shutdown,
#if HW_HAS_SYSTEM
    .save = hw_counter_save,
    .restore = hw_counter_restore,
#endif
};

/* ---- As parts (wm.h, WmPart) ------------------------------------------------------------------------------- */

static int hw_counter_port_attach(WmEngine* engine, const WmPart* part)
{
    return hw_part_result(engine, hw_counter_port_set((const WmObject*)part));
}

/* Only the port this part set: one attached since stays. */
static int hw_counter_port_detach(WmEngine* engine, const WmPart* part)
{
    return g_counter_port == (const WmObject*)part ? hw_part_result(engine, hw_counter_port_set(NULL)) : 0;
}

static int hw_counter_part_attach(WmEngine* engine, const WmPart* part)
{
    const HwCounter* p = (const HwCounter*)part;
    return hw_part_result(engine, hw_counter_add(p->name, p->unit, p->info));
}

/* The port's methods, in the order of hw.h's HW_COUNTER_* indexes. */
static const WmMethod hw_counter_port_methods[] = {
    {"start", "i(iii)"},
    {"read", "I(i)"},
    {"write", "i(ii)"},
    {"watch", "i(iii)"},
    {"stop", "v(i)"},
};

const WmPartKind hw_counter_port = {.name = "counter port", .attach = hw_counter_port_attach,
                                    .detach = hw_counter_port_detach, .default_engine = 1,
                                    .methods = hw_counter_port_methods,
                                    .method_count = WM_COUNT(hw_counter_port_methods)};
const WmPartKind hw_counter = {.name = "counter", .attach = hw_counter_part_attach, .default_engine = 1};
