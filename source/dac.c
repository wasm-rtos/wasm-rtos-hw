/*
 * Analog outputs: channels the platform registers by name, one owner each.
 * A channel named like a GPIO pin takes that pin while it is open.
 */

#include "hw_internal.h"

#include <stdlib.h>
#include <string.h>

/* Allocated when the platform registers the channel. */
typedef struct HwDacChannelState
{
    uint32_t channel;
    /* The part's own name: it stays while attached. */
    const char* name;
    uint8_t name_length;
    HwDacInfo info;
    /* Owning task id, 0 when free. */
    uint32_t owner;
    /* The GPIO pin it took, 0 when the output is no GPIO pin. */
    uint32_t gpio;
    uint32_t value;
} HwDacChannelState;


static struct
{
    HwDacChannelState* channels[HW_DAC_MAX];
} g_dac;
/* The port listed (it stays while attached), or NULL. */
static const WmObject* g_dac_port;

static HwDacChannelState* hw_dac_slot(uint32_t id)
{
    HwDacChannelState* channel = id >= 1U && id <= HW_DAC_MAX ? g_dac.channels[id - 1U] : NULL;
    return channel != NULL && channel->owner != 0U ? channel : NULL;
}

static uint32_t hw_dac_max_raw(const HwDacChannelState* channel)
{
    return (1U << channel->info.resolution_bits) - 1U;
}

/* The port turns channel's output on (start, when it has one) at raw: 0 or a negative error. */
static int hw_dac_port_start(uint32_t channel, uint32_t raw)
{
    uint32_t args[2] = {channel, raw};
    int32_t answer =
        g_dac_port->calls[HW_DAC_START] != NULL ? (int32_t)wm_object_call(g_dac_port, HW_DAC_START, args) : 0;

    if (answer >= 0)
    {
        answer = (int32_t)wm_object_call(g_dac_port, HW_DAC_WRITE, args);
    }
    return answer < 0 ? answer : 0;
}

int hw_dac_port_set(const WmObject* port)
{
    if (port == NULL)
    {
        g_dac_port = NULL;
        return 0;
    }
    if (port->calls[HW_DAC_WRITE] == NULL || port->calls[HW_DAC_STOP] == NULL)
    {
        return -WM_EINVAL;
    }
    g_dac_port = port;
    return 0;
}

extern const HwDriver hw_dac_driver;

int hw_dac_add_channel(const char* name, uint32_t channel, const HwDacInfo* info)
{
    size_t length = name != NULL ? strlen(name) : 0U;
    HwDacChannelState* slot = NULL;
    uint32_t free_index = HW_DAC_MAX;
    uint32_t index = 0U;

    if (length == 0U || length > HW_DAC_NAME_MAX || info == NULL || info->resolution_bits == 0U ||
        info->resolution_bits > 24U || info->full_scale_mv == 0U)
    {
        return -WM_EINVAL;
    }
    for (index = 0U; index < HW_DAC_MAX; ++index)
    {
        HwDacChannelState* entry = g_dac.channels[index];
        if (entry != NULL && (entry->channel == channel ||
                              (entry->name_length == length && memcmp(entry->name, name, length) == 0)))
        {
            return -WM_EINUSE;
        }
        if (entry == NULL && free_index == HW_DAC_MAX)
        {
            free_index = index;
        }
    }
    if (free_index == HW_DAC_MAX)
    {
        return -WM_ELIMIT;
    }
    slot = (HwDacChannelState*)calloc(1U, sizeof(HwDacChannelState));
    if (slot == NULL)
    {
        return -WM_ENOMEM;
    }
    slot->channel = channel;
    slot->name = name;
    slot->name_length = (uint8_t)length;
    slot->info = *info;
    g_dac.channels[free_index] = slot;
    /* A platform with these devices gives programs the dac interface. */
    if (hw_driver_add(&hw_dac_driver) != 0)
    {
        return -WM_ELIMIT;
    }
    return 0;
}

uint32_t hw_dac_get_owner(uint32_t channel)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_DAC_MAX; ++index)
    {
        if (g_dac.channels[index] != NULL && g_dac.channels[index]->channel == channel)
        {
            return g_dac.channels[index]->owner;
        }
    }
    return 0U;
}

int hw_dac_open(const char* name, uint32_t length, uint32_t* out_id)
{
    HwDacChannelState* channel = NULL;
    uint8_t any = 0U;
    uint32_t id = 0U;
    uint32_t index = 0U;
    int status = 0;

    for (index = 0U; index < HW_DAC_MAX; ++index)
    {
        HwDacChannelState* entry = g_dac.channels[index];
        any |= entry != NULL;
        if (channel == NULL && entry != NULL && entry->name_length == length && memcmp(entry->name, name, length) == 0)
        {
            channel = entry;
            id = index + 1U;
        }
    }
    if (g_dac_port == NULL || (channel == NULL && !any))
    {
        return -WM_EUNSUPPORTED;
    }
    if (channel == NULL)
    {
        return -WM_ENOTFOUND;
    }
    if (channel->owner != 0U)
    {
        return -WM_EINUSE;
    }
    channel->gpio = 0U;
    /* The output is a GPIO pin: take it, so no program drives it digitally meanwhile. */
    status = hw_gpio_open(name, length, 0U, &channel->gpio);
    if (status == -WM_ENOTFOUND || status == -WM_EUNSUPPORTED)
    {
        channel->gpio = 0U;
        status = 0;
    }
    if (status != 0)
    {
        channel->gpio = 0U;
        return status;
    }
    status = hw_dac_port_start(channel->channel, 0U);
    if (status != 0)
    {
        if (channel->gpio != 0U)
        {
            hw_gpio_close(channel->gpio);
            channel->gpio = 0U;
        }
        return status;
    }
    channel->value = 0U;
    channel->owner = hw_host_task_id();
    *out_id = id;
    return 0;
}

void hw_dac_close(uint32_t id)
{
    HwDacChannelState* channel = hw_dac_slot(id);

    if (channel == NULL)
    {
        return;
    }
    if (g_dac_port != NULL)
    {
        uint32_t args[1] = {channel->channel};
        (void)wm_object_call(g_dac_port, HW_DAC_STOP, args);
    }
    if (channel->gpio != 0U)
    {
        hw_gpio_close(channel->gpio);
    }
    channel->gpio = 0U;
    channel->owner = 0U;
    channel->value = 0U;
}

int hw_dac_write(uint32_t id, uint32_t raw)
{
    HwDacChannelState* channel = hw_dac_slot(id);
    uint32_t args[2];
    int status = 0;

    if (channel == NULL || raw > hw_dac_max_raw(channel))
    {
        return -WM_EINVAL;
    }
    if (g_dac_port == NULL)
    {
        return -WM_EUNSUPPORTED;
    }
    args[0] = channel->channel;
    args[1] = raw;
    status = (int32_t)wm_object_call(g_dac_port, HW_DAC_WRITE, args);
    if (status < 0)
    {
        return status;
    }
    channel->value = raw;
    return 0;
}

/* The nearest raw value on the channel's scale. */
int hw_dac_write_mv(uint32_t id, uint32_t mv)
{
    HwDacChannelState* channel = hw_dac_slot(id);
    uint64_t max = 0U;

    if (channel == NULL || mv > channel->info.full_scale_mv)
    {
        return -WM_EINVAL;
    }
    max = hw_dac_max_raw(channel);
    return hw_dac_write(id, (uint32_t)(((uint64_t)mv * max + channel->info.full_scale_mv / 2U) /
                                       channel->info.full_scale_mv));
}

int hw_dac_get(uint32_t id, uint32_t property, uint32_t* out_value)
{
    HwDacChannelState* channel = hw_dac_slot(id);

    if (channel == NULL)
    {
        return -WM_EINVAL;
    }
    switch (property)
    {
        case HW_DAC_PROP_RESOLUTION: *out_value = channel->info.resolution_bits; return 0;
        case HW_DAC_PROP_MAX: *out_value = hw_dac_max_raw(channel); return 0;
        case HW_DAC_PROP_FULL_SCALE: *out_value = channel->info.full_scale_mv; return 0;
        case HW_DAC_PROP_VALUE: *out_value = channel->value; return 0;
        default: return -WM_EUNSUPPORTED;
    }
}

void hw_dac_shutdown(void)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_DAC_MAX; ++index)
    {
        free(g_dac.channels[index]);
    }
    memset(&g_dac, 0, sizeof(g_dac));
    g_dac_port = NULL;
}

/* ---------------------------------------------------------------------------
 * Saving the whole system: each output a task holds, by name, with the
 * value written
 * ------------------------------------------------------------------------ */

#if HW_HAS_SYSTEM
static void hw_dac_save(HwSystemStream* stream)
{
    uint32_t count = 0U;
    uint32_t index = 0U;

    for (index = 0U; index < HW_DAC_MAX; ++index)
    {
        count += g_dac.channels[index] != NULL && g_dac.channels[index]->owner != 0U ? 1U : 0U;
    }
    hw_host_system_put32(stream, count);
    for (index = 0U; index < HW_DAC_MAX; ++index)
    {
        const HwDacChannelState* channel = g_dac.channels[index];
        if (channel != NULL && channel->owner != 0U)
        {
            hw_host_system_put32(stream, index + 1U);
            hw_host_system_put32(stream, channel->owner);
            hw_host_system_put_bytes(stream, channel->name, channel->name_length);
            hw_host_system_put32(stream, channel->gpio);
            hw_host_system_put32(stream, channel->value);
        }
    }
}

static void hw_dac_restore(HwSystemStream* stream)
{
    uint32_t count = hw_host_system_get_max(stream, HW_DAC_MAX);
    uint32_t read = 0U;

    for (read = 0U; read < count && hw_host_system_ok(stream); ++read)
    {
        char name[HW_DAC_NAME_MAX];
        uint32_t old_id = hw_host_system_get32(stream);
        uint32_t owner = hw_host_system_get32(stream);
        uint32_t length = hw_host_system_get_bytes(stream, name, sizeof(name));
        uint32_t old_gpio = hw_host_system_get32(stream);
        uint32_t value = hw_host_system_get32(stream);
        HwDacChannelState* channel = NULL;
        uint32_t gone = 0U;
        uint32_t gpio = 0U;
        uint32_t index = 0U;
        int status = 0;

        if (!hw_host_system_ok(stream))
        {
            return;
        }
        for (index = 0U; index < HW_DAC_MAX && channel == NULL; ++index)
        {
            HwDacChannelState* entry = g_dac.channels[index];
            if (entry != NULL && entry->name_length == length && memcmp(entry->name, name, length) == 0)
            {
                channel = entry;
            }
        }
        if (channel == NULL || g_dac_port == NULL)
        {
            hw_host_system_device(stream, &hw_dac_driver, old_id, 0U, 0U);
            continue;
        }
        if (channel->owner != 0U || owner == 0U)
        {
            hw_host_system_fail(stream, -WM_EINVAL);
            return;
        }
        /* The pin under the output, which gpio restored first. */
        if (old_gpio != 0U)
        {
            gpio = hw_host_system_device_id(stream, &hw_gpio_driver, old_gpio, &gone);
            if (gpio == 0U)
            {
                hw_host_system_device(stream, &hw_dac_driver, old_id, 0U, gone);
                continue;
            }
        }
        if (value > hw_dac_max_raw(channel))
        {
            status = -WM_EINVAL;
        }
        if (status == 0)
        {
            status = hw_dac_port_start(channel->channel, value);
        }
        if (status != 0)
        {
            if (gpio != 0U)
            {
                hw_gpio_close(gpio);
            }
            hw_host_system_device(stream, &hw_dac_driver, old_id, 0U, HW_REASON_DEVICE_NOT_SET_UP);
            continue;
        }
        channel->gpio = gpio;
        channel->value = value;
        channel->owner = owner;
        hw_host_system_device(stream, &hw_dac_driver, old_id, (uint32_t)(index), 0U);
    }
}
#endif

/* ---------------------------------------------------------------------------
 * The dac interface for programs
 * ------------------------------------------------------------------------ */

static int hw_dac_call_opener(const char* name, uint32_t length, void* context, uint32_t* out_id)
{
    (void)context;
    return hw_dac_open(name, length, out_id);
}

static HW_HOST_FUNCTION(hw_dac_call_open)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(uint32_t, name_address);
    HW_HOST_ARG(uint32_t, name_length);
    HW_HOST_ARG(uint32_t, flags);
    HW_ABI_UNUSED();

    if (flags != 0U)
    {
        HW_HOST_RETURN(-WR_EINVAL);
    }
    HW_HOST_RETURN(hw_driver_open(&hw_dac_driver, name_address, name_length, hw_dac_call_opener, NULL));
}

static HW_HOST_FUNCTION(hw_dac_call_write)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, raw);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_dac_driver, handle, &id);
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    HW_HOST_RETURN(hw_abi_error(hw_dac_write(id, raw)));
}

static HW_HOST_FUNCTION(hw_dac_call_write_mv)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, mv);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_dac_driver, handle, &id);
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    HW_HOST_RETURN(hw_abi_error(hw_dac_write_mv(id, mv)));
}

static HW_HOST_FUNCTION(hw_dac_call_get)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, property);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_dac_driver, handle, &id);
    uint32_t value = 0U;
    int status = 0;
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    status = hw_dac_get(id, property, &value);
    HW_HOST_RETURN(hw_driver_property(status, value));
}

static const HwDriverCall hw_dac_calls[] =
{
    { "open", "i(iii)", hw_dac_call_open, 8U },
    { "write", "i(ii)", hw_dac_call_write, 8U },
    { "write-mv", "i(ii)", hw_dac_call_write_mv, 8U },
    { "get", "i(ii)", hw_dac_call_get, 8U },
};

const HwDriver hw_dac_driver =
{
    .interface = "dac",
    .calls = hw_dac_calls,
    .call_count = (uint32_t)(sizeof(hw_dac_calls) / sizeof(hw_dac_calls[0])),
    .close = hw_dac_close,
    .shutdown = hw_dac_shutdown,
#if HW_HAS_SYSTEM
    .save = hw_dac_save,
    .restore = hw_dac_restore,
#endif
};

/* ---- As parts (wm.h, WmPart) ------------------------------------------------------------------------------- */

static int hw_dac_port_attach(WmEngine* engine, const WmPart* part)
{
    return hw_part_result(engine, hw_dac_port_set((const WmObject*)part));
}

/* Only the port this part set: one attached since stays. */
static int hw_dac_port_detach(WmEngine* engine, const WmPart* part)
{
    return g_dac_port == (const WmObject*)part ? hw_part_result(engine, hw_dac_port_set(NULL)) : 0;
}

static int hw_dac_channel_part_attach(WmEngine* engine, const WmPart* part)
{
    const HwDacChannel* p = (const HwDacChannel*)part;
    return hw_part_result(engine, hw_dac_add_channel(p->name, p->channel, p->info));
}

/* The port's methods, in the order of hw.h's HW_DAC_* indexes. */
static const WmMethod hw_dac_port_methods[] = {{"start", "i(i)"}, {"write", "i(ii)"}, {"stop", "v(i)"}};

const WmPartKind hw_dac_port = {.name = "dac port", .attach = hw_dac_port_attach, .detach = hw_dac_port_detach,
                                .default_engine = 1, .methods = hw_dac_port_methods,
                                .method_count = WM_COUNT(hw_dac_port_methods)};
const WmPartKind hw_dac_channel = {.name = "dac channel", .attach = hw_dac_channel_part_attach, .default_engine = 1};
