/*
 * Analog inputs: channels the platform registers by name. Reading changes
 * nothing, so any number of programs may read a channel.
 */

#include "hw_internal.h"

#include <stdlib.h>
#include <string.h>

/* Allocated when the platform registers the channel. */
typedef struct HwAdcChannelState
{
    uint32_t channel;
    /* The part's own name: it stays while attached. */
    const char* name;
    uint8_t name_length;
    HwAdcInfo info;
} HwAdcChannelState;


static struct
{
    HwAdcChannelState* channels[HW_ADC_MAX];
} g_adc;
/* The port listed (it stays while attached), or NULL. */
static const WmObject* g_adc_port;

static HwAdcChannelState* hw_adc_slot(uint32_t id)
{
    return id >= 1U && id <= HW_ADC_MAX ? g_adc.channels[id - 1U] : NULL;
}

static uint32_t hw_adc_max_raw(const HwAdcChannelState* channel)
{
    return channel->info.resolution_bits >= 32U ? UINT32_MAX : (1U << channel->info.resolution_bits) - 1U;
}

int hw_adc_port_set(const WmObject* port)
{
    if (port == NULL)
    {
        g_adc_port = NULL;
        return 0;
    }
    if (port->calls[HW_ADC_READ] == NULL)
    {
        return -WM_EINVAL;
    }
    g_adc_port = port;
    return 0;
}

extern const HwDriver hw_adc_driver;

int hw_adc_add_channel(const char* name, uint32_t channel, const HwAdcInfo* info)
{
    size_t length = name != NULL ? strlen(name) : 0U;
    HwAdcChannelState* slot = NULL;
    uint32_t free_index = HW_ADC_MAX;
    uint32_t index = 0U;

    if (length == 0U || length > HW_ADC_NAME_MAX || info == NULL || info->resolution_bits == 0U ||
        info->resolution_bits > 24U)
    {
        return -WM_EINVAL;
    }
    for (index = 0U; index < HW_ADC_MAX; ++index)
    {
        HwAdcChannelState* entry = g_adc.channels[index];
        if (entry != NULL && (entry->channel == channel ||
                              (entry->name_length == length && memcmp(entry->name, name, length) == 0)))
        {
            return -WM_EINUSE;
        }
        if (entry == NULL && free_index == HW_ADC_MAX)
        {
            free_index = index;
        }
    }
    if (free_index == HW_ADC_MAX)
    {
        return -WM_ELIMIT;
    }
    slot = (HwAdcChannelState*)calloc(1U, sizeof(HwAdcChannelState));
    if (slot == NULL)
    {
        return -WM_ENOMEM;
    }
    g_adc.channels[free_index] = slot;
    slot->channel = channel;
    slot->name = name;
    slot->name_length = (uint8_t)length;
    slot->info = *info;
    /* A platform with these devices gives programs the adc interface. */
    if (hw_driver_add(&hw_adc_driver) != 0)
    {
        return -WM_ELIMIT;
    }
    return 0;
}

int hw_adc_open(const char* name, uint32_t length, uint32_t* out_id)
{
    uint8_t any = 0U;
    uint32_t index = 0U;

    if (g_adc_port == NULL)
    {
        return -WM_EUNSUPPORTED;
    }
    for (index = 0U; index < HW_ADC_MAX; ++index)
    {
        HwAdcChannelState* entry = g_adc.channels[index];
        any |= entry != NULL;
        if (entry != NULL && entry->name_length == length && memcmp(entry->name, name, length) == 0)
        {
            *out_id = index + 1U;
            return 0;
        }
    }
    return any ? -WM_ENOTFOUND : -WM_EUNSUPPORTED;
}

int hw_adc_read(uint32_t id, uint32_t* out_raw)
{
    HwAdcChannelState* channel = hw_adc_slot(id);
    uint32_t args[1];
    int32_t raw = 0;

    if (channel == NULL)
    {
        return -WM_EINVAL;
    }
    if (g_adc_port == NULL)
    {
        return -WM_EUNSUPPORTED;
    }
    args[0] = channel->channel;
    raw = (int32_t)wm_object_call(g_adc_port, HW_ADC_READ, args);
    if (raw < 0)
    {
        return raw;
    }
    *out_raw = (uint32_t)raw > hw_adc_max_raw(channel) ? hw_adc_max_raw(channel) : (uint32_t)raw;
    return 0;
}

/* The port's calibrated reading, or the raw value on the channel's scale, rounded. */
int hw_adc_read_mv(uint32_t id, uint32_t* out_mv)
{
    HwAdcChannelState* channel = hw_adc_slot(id);
    uint32_t raw = 0U;
    int status = 0;

    if (channel == NULL)
    {
        return -WM_EINVAL;
    }
    if (g_adc_port == NULL)
    {
        return -WM_EUNSUPPORTED;
    }
    if (g_adc_port->calls[HW_ADC_READ_MV] != NULL)
    {
        uint32_t args[1] = {channel->channel};
        int32_t mv = (int32_t)wm_object_call(g_adc_port, HW_ADC_READ_MV, args);
        if (mv != -WM_EUNSUPPORTED)
        {
            if (mv < 0)
            {
                return mv;
            }
            *out_mv = (uint32_t)mv;
            return 0;
        }
    }
    status = hw_adc_read(id, &raw);
    if (status == 0)
    {
        uint64_t max = hw_adc_max_raw(channel);
        *out_mv = (uint32_t)(((uint64_t)raw * channel->info.full_scale_mv + max / 2U) / max);
    }
    return status;
}

int hw_adc_get(uint32_t id, uint32_t property, uint32_t* out_value)
{
    HwAdcChannelState* channel = hw_adc_slot(id);

    if (channel == NULL)
    {
        return -WM_EINVAL;
    }
    switch (property)
    {
        case HW_ADC_PROP_RESOLUTION: *out_value = channel->info.resolution_bits; return 0;
        case HW_ADC_PROP_MAX: *out_value = hw_adc_max_raw(channel); return 0;
        case HW_ADC_PROP_FULL_SCALE: *out_value = channel->info.full_scale_mv; return 0;
        default: return -WM_EUNSUPPORTED;
    }
}

void hw_adc_shutdown(void)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_ADC_MAX; ++index)
    {
        free(g_adc.channels[index]);
    }
    memset(&g_adc, 0, sizeof(g_adc));
    g_adc_port = NULL;
}

/* ---------------------------------------------------------------------------
 * Saving the whole system: every channel by name, so handles find theirs
 * ------------------------------------------------------------------------ */

#if HW_HAS_SYSTEM
static void hw_adc_save(HwSystemStream* stream)
{
    uint32_t count = 0U;
    uint32_t index = 0U;

    for (index = 0U; index < HW_ADC_MAX; ++index)
    {
        count += g_adc.channels[index] != NULL ? 1U : 0U;
    }
    hw_host_system_put32(stream, count);
    for (index = 0U; index < HW_ADC_MAX; ++index)
    {
        if (g_adc.channels[index] != NULL)
        {
            hw_host_system_put32(stream, index + 1U);
            hw_host_system_put_bytes(stream, g_adc.channels[index]->name, g_adc.channels[index]->name_length);
        }
    }
}

static void hw_adc_restore(HwSystemStream* stream)
{
    uint32_t count = hw_host_system_get_max(stream, HW_ADC_MAX);
    uint32_t read = 0U;

    for (read = 0U; read < count && hw_host_system_ok(stream); ++read)
    {
        char name[HW_ADC_NAME_MAX];
        uint32_t old_id = hw_host_system_get32(stream);
        uint32_t length = hw_host_system_get_bytes(stream, name, sizeof(name));
        uint32_t id = 0U;
        uint32_t index = 0U;

        for (index = 0U; index < HW_ADC_MAX && hw_host_system_ok(stream); ++index)
        {
            const HwAdcChannelState* channel = g_adc.channels[index];
            if (channel != NULL && channel->name_length == length && memcmp(channel->name, name, length) == 0)
            {
                id = index + 1U;
            }
        }
        if (hw_host_system_ok(stream))
        {
            hw_host_system_device(stream, &hw_adc_driver, old_id, g_adc_port != NULL ? id : 0U, 0U);
        }
    }
}
#endif

/* ---------------------------------------------------------------------------
 * The adc interface for programs
 * ------------------------------------------------------------------------ */

static int hw_adc_call_opener(const char* name, uint32_t length, void* context, uint32_t* out_id)
{
    (void)context;
    return hw_adc_open(name, length, out_id);
}

static HW_HOST_FUNCTION(hw_adc_call_open)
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
    HW_HOST_RETURN(hw_driver_open(&hw_adc_driver, name_address, name_length, hw_adc_call_opener, NULL));
}

static HW_HOST_FUNCTION(hw_adc_call_read)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_adc_driver, handle, &id);
    uint32_t value = 0U;
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    {
        /* The call fills value: it must happen before value is read. */
        int status = hw_adc_read(id, &value);
        HW_HOST_RETURN(hw_driver_property(status, value));
    }
}

static HW_HOST_FUNCTION(hw_adc_call_read_mv)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_adc_driver, handle, &id);
    uint32_t value = 0U;
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    {
        /* The call fills value: it must happen before value is read. */
        int status = hw_adc_read_mv(id, &value);
        HW_HOST_RETURN(hw_driver_property(status, value));
    }
}

static HW_HOST_FUNCTION(hw_adc_call_get)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, property);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_adc_driver, handle, &id);
    uint32_t value = 0U;
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    {
        /* The call fills value: it must happen before value is read. */
        int status = hw_adc_get(id, property, &value);
        HW_HOST_RETURN(hw_driver_property(status, value));
    }
}

static const HwDriverCall hw_adc_calls[] =
{
    { "open", "i(iii)", hw_adc_call_open, 4U },
    { "read", "i(i)", hw_adc_call_read, 4U },
    { "read-mv", "i(i)", hw_adc_call_read_mv, 4U },
    { "get", "i(ii)", hw_adc_call_get, 4U },
};

const HwDriver hw_adc_driver =
{
    .interface = "adc",
    .calls = hw_adc_calls,
    .call_count = (uint32_t)(sizeof(hw_adc_calls) / sizeof(hw_adc_calls[0])),
    .shutdown = hw_adc_shutdown,
#if HW_HAS_SYSTEM
    .save = hw_adc_save,
    .restore = hw_adc_restore,
#endif
};

/* ---- As parts (wm.h, WmPart) ------------------------------------------------------------------------------- */

static int hw_adc_port_attach(WmEngine* engine, const WmPart* part)
{
    return hw_part_result(engine, hw_adc_port_set((const WmObject*)part));
}

/* Only the port this part set: one attached since stays. */
static int hw_adc_port_detach(WmEngine* engine, const WmPart* part)
{
    return g_adc_port == (const WmObject*)part ? hw_part_result(engine, hw_adc_port_set(NULL)) : 0;
}

static int hw_adc_channel_part_attach(WmEngine* engine, const WmPart* part)
{
    const HwAdcChannel* p = (const HwAdcChannel*)part;
    return hw_part_result(engine, hw_adc_add_channel(p->name, p->channel, p->info));
}

/* The port's methods, in the order of hw.h's HW_ADC_* indexes. */
static const WmMethod hw_adc_port_methods[] = {{"read", "i(i)"}, {"read_mv", "i(i)"}};

const WmPartKind hw_adc_port = {.name = "adc port", .attach = hw_adc_port_attach, .detach = hw_adc_port_detach,
                                .default_engine = 1, .methods = hw_adc_port_methods,
                                .method_count = WM_COUNT(hw_adc_port_methods)};
const WmPartKind hw_adc_channel = {.name = "adc channel", .attach = hw_adc_channel_part_attach, .default_engine = 1};
