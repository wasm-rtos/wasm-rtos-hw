/*
 * Pulse trains: timed levels on GPIO pins, sent or captured by hardware made
 * for it. The pin is owned as an opened GPIO; the work may run in the
 * background on the program's own buffers, which the library then protects
 * the same way as for background bus transfers.
 */

#include "hw_internal.h"

#include <stdlib.h>
#include <string.h>

/* The end of background work, recorded by interrupt handlers and taken by the library. */

/* Allocated when a program opens the pin. */
typedef struct HwPulseChannel
{
    uint32_t gpio;
    uint32_t pin;
    uint32_t flags;
    uint8_t busy;
    uint32_t task_id;
    HwIsrFlag done;
    volatile int result;
    volatile uint32_t count;
    /* The program's buffer for a capture, in items; 0 when sending. */
    uint32_t max;
    /* Copies of the program's buffers the port works on, written back when it is done. */
    HwGuestKept* kept;
} HwPulseChannel;

static struct
{
    HwPulseChannel* channels[HW_PULSE_MAX];
} g_pulse;
/* The port listed (it stays while attached), or NULL. */
static const WmObject* g_pulse_port;

static HwPulseChannel* hw_pulse_slot(uint32_t id)
{
    return id >= 1U && id <= HW_PULSE_MAX ? g_pulse.channels[id - 1U] : NULL;
}

extern const HwDriver hw_pulse_driver;

/* The port's method on a pin alone: configure (with flags), finish, release. */
static int hw_pulse_port_pin(uint32_t method, uint32_t pin, uint32_t flags)
{
    uint32_t args[2] = {pin, flags};
    return (int)wm_object_call(g_pulse_port, method, args);
}

int hw_pulse_port_set(const WmObject* port)
{
    if (port == NULL)
    {
        g_pulse_port = NULL;
        return 0;
    }
    if (port->calls[HW_PULSE_PORT_CONFIGURE] == NULL || port->calls[HW_PULSE_PORT_SEND] == NULL ||
        port->calls[HW_PULSE_PORT_FINISH] == NULL || port->calls[HW_PULSE_PORT_RELEASE] == NULL ||
        port->calls[HW_PULSE_PORT_RESOLUTION] == NULL)
    {
        return -WM_EINVAL;
    }
    g_pulse_port = port;
    /* A platform with a pulse port gives programs the pulse interface. */
    if (hw_driver_add(&hw_pulse_driver) != 0)
    {
        return -WM_ELIMIT;
    }
    return 0;
}

void hw_pulse_complete(uint32_t pin, int status, uint32_t count)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_PULSE_MAX; ++index)
    {
        HwPulseChannel* channel = g_pulse.channels[index];
        if (channel != NULL && channel->pin == pin && channel->busy)
        {
            channel->result = status;
            channel->count = count;
            hw_isr_flag_set(&(channel->done));
            return;
        }
    }
}

static void hw_pulse_deliver(HwPulseChannel* channel)
{
    channel->busy = 0U;
    /* A port never reports more than the program's buffer holds. */
    if (channel->count > channel->max)
    {
        channel->count = channel->max;
    }
    (void)hw_host_kept_close(&channel->kept);
    hw_host_transfer_wait_end(channel->task_id, channel->result, channel->count);
}

/* Make the port end the channel's work now, then deliver it. */
static void hw_pulse_finish(HwPulseChannel* channel)
{
    if (!channel->busy)
    {
        return;
    }
    if (!hw_isr_flag_take(&(channel->done)))
    {
        (void)hw_pulse_port_pin(HW_PULSE_PORT_FINISH, channel->pin, 0U);
        if (!hw_isr_flag_take(&(channel->done)))
        {
            channel->result = -WM_EBUS;
            channel->count = 0U;
        }
    }
    hw_pulse_deliver(channel);
}

void hw_pulse_poll(void)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_PULSE_MAX; ++index)
    {
        HwPulseChannel* channel = g_pulse.channels[index];
        if (channel != NULL && channel->busy && hw_isr_flag_take(&(channel->done)))
        {
            hw_pulse_deliver(channel);
        }
    }
}

void hw_pulse_finish_task(uint32_t task_id)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_PULSE_MAX; ++index)
    {
        HwPulseChannel* channel = g_pulse.channels[index];
        if (channel != NULL && channel->busy && channel->task_id == task_id)
        {
            hw_pulse_finish(channel);
        }
    }
}

/* What the port did with the work: done here, or the program waits for it (-WM_EINPROGRESS). */
static int hw_pulse_started(HwPulseChannel* channel, int status)
{
    if (status != -WM_EINPROGRESS)
    {
        return status;
    }
    channel->busy = 1U;
    channel->task_id = hw_host_task_id();
    if (hw_host_transfer_wait_begin() == 0)
    {
        return -WM_EINPROGRESS;
    }
    /* Nobody to wait (a call from the host): finish now. */
    hw_pulse_finish(channel);
    return channel->result;
}

int hw_pulse_open(const char* name, uint32_t length, uint32_t flags, uint32_t* out_id)
{
    HwPulseChannel* channel = NULL;
    uint32_t free_index = HW_PULSE_MAX;
    uint32_t index = 0U;
    int status = 0;
    uint8_t receive = (flags & HW_PULSE_RECEIVE) != 0U;

    if (g_pulse_port == NULL)
    {
        return -WM_EUNSUPPORTED;
    }
    if ((flags & ~(HW_PULSE_RECEIVE | HW_PULSE_IDLE_HIGH)) != 0U || (receive && (flags & HW_PULSE_IDLE_HIGH) != 0U))
    {
        return -WM_EINVAL;
    }
    if (receive && g_pulse_port->calls[HW_PULSE_PORT_RECEIVE] == NULL)
    {
        return -WM_EUNSUPPORTED;
    }
    for (index = 0U; index < HW_PULSE_MAX && free_index == HW_PULSE_MAX; ++index)
    {
        if (g_pulse.channels[index] == NULL)
        {
            free_index = index;
        }
    }
    if (free_index == HW_PULSE_MAX)
    {
        return -WM_ELIMIT;
    }
    channel = (HwPulseChannel*)calloc(1U, sizeof(HwPulseChannel));
    if (channel == NULL)
    {
        return -WM_ENOMEM;
    }
    /* Physical levels: the hardware sends the program's items as they are. */
    status = hw_gpio_open_capable(name, length, HW_GPIO_CAN_PULSE,
                                  receive ? 0U : HW_GPIO_OUTPUT | ((flags & HW_PULSE_IDLE_HIGH) != 0U ? HW_GPIO_INIT_HIGH : 0U),
                                  &channel->gpio);
    if (status == 0)
    {
        channel->pin = hw_gpio_pin_number(channel->gpio);
        channel->flags = flags;
        status = hw_pulse_port_pin(HW_PULSE_PORT_CONFIGURE, channel->pin, flags);
        if (status != 0)
        {
            hw_gpio_close(channel->gpio);
        }
    }
    if (status != 0)
    {
        free(channel);
        return status;
    }
    g_pulse.channels[free_index] = channel;
    *out_id = free_index + 1U;
    return 0;
}

void hw_pulse_close(uint32_t id)
{
    HwPulseChannel* channel = hw_pulse_slot(id);

    if (channel == NULL)
    {
        return;
    }
    hw_pulse_finish(channel);
    if (g_pulse_port != NULL)
    {
        (void)hw_pulse_port_pin(HW_PULSE_PORT_RELEASE, channel->pin, 0U);
    }
    hw_gpio_close(channel->gpio);
    g_pulse.channels[id - 1U] = NULL;
    free(channel);
}

static int hw_pulse_ready(HwPulseChannel* channel, uint8_t receive)
{
    if (channel == NULL || ((channel->flags & HW_PULSE_RECEIVE) != 0U) != receive)
    {
        return -WM_EINVAL;
    }
    return g_pulse_port != NULL ? 0 : -WM_EUNSUPPORTED;
}

int hw_pulse_send(uint32_t id, const uint32_t* items, uint32_t count, uint32_t carrier_hz)
{
    HwPulseChannel* channel = hw_pulse_slot(id);
    int status = hw_pulse_ready(channel, 0U);

    if (status != 0 || count == 0U)
    {
        return status;
    }
    channel->count = 0U;
    channel->max = 0U;
    {
        uint32_t args[WM_POINTER_CELLS + 3u];
        args[0] = channel->pin;
        wm_args_set_pointer(args + 1, items);
        args[WM_POINTER_CELLS + 1u] = count * 4U;
        args[WM_POINTER_CELLS + 2u] = carrier_hz;
        return hw_pulse_started(channel, (int)wm_object_call(g_pulse_port, HW_PULSE_PORT_SEND, args));
    }
}

int hw_pulse_send_bits(uint32_t id, const uint8_t* data, uint32_t length, const uint32_t timing[4])
{
    HwPulseChannel* channel = hw_pulse_slot(id);
    int status = hw_pulse_ready(channel, 0U);
    uint32_t index = 0U;

    if (status != 0)
    {
        return status;
    }
    for (index = 0U; index < 4U; ++index)
    {
        if (timing[index] == 0U || timing[index] > HW_PULSE_TIME_MASK)
        {
            return -WM_EINVAL;
        }
    }
    if (g_pulse_port->calls[HW_PULSE_PORT_SEND_BITS] == NULL)
    {
        return -WM_EUNSUPPORTED;
    }
    if (length == 0U)
    {
        return 0;
    }
    channel->count = 0U;
    channel->max = 0U;
    {
        uint32_t args[WM_POINTER_CELLS + 6u];
        args[0] = channel->pin;
        wm_args_set_pointer(args + 1, data);
        args[WM_POINTER_CELLS + 1u] = length;
        memcpy(args + WM_POINTER_CELLS + 2u, timing, 4U * sizeof(uint32_t));
        return hw_pulse_started(channel, (int)wm_object_call(g_pulse_port, HW_PULSE_PORT_SEND_BITS, args));
    }
}

int hw_pulse_receive(uint32_t id, uint32_t* items, uint32_t max, uint32_t idle_ns, uint32_t timeout_ms,
                          uint32_t* out_count)
{
    HwPulseChannel* channel = hw_pulse_slot(id);
    int status = hw_pulse_ready(channel, 1U);
    int32_t count = 0;

    *out_count = 0U;
    if (status != 0)
    {
        return status;
    }
    if (max == 0U || idle_ns == 0U || idle_ns > HW_PULSE_TIME_MASK)
    {
        return -WM_EINVAL;
    }
    channel->count = 0U;
    channel->max = max;
    {
        uint32_t args[WM_POINTER_CELLS + 4u];
        args[0] = channel->pin;
        wm_args_set_pointer(args + 1, items);
        args[WM_POINTER_CELLS + 1u] = max * 4U;
        args[WM_POINTER_CELLS + 2u] = idle_ns;
        args[WM_POINTER_CELLS + 3u] = timeout_ms;
        count = (int32_t)wm_object_call(g_pulse_port, HW_PULSE_PORT_RECEIVE, args);
    }
    status = hw_pulse_started(channel, count < 0 ? (int)count : 0);
    /* Done at once, here or by finish for a call without a task. */
    *out_count = status == 0 ? (channel->count != 0U ? channel->count : ((uint32_t)count < max ? (uint32_t)count : max))
                             : 0U;
    return status;
}

int hw_pulse_get(uint32_t id, uint32_t property, uint32_t* out_value)
{
    HwPulseChannel* channel = hw_pulse_slot(id);

    if (channel == NULL)
    {
        return -WM_EINVAL;
    }
    if (property == HW_PULSE_PROP_RESOLUTION)
    {
        *out_value = (uint32_t)wm_object_call(g_pulse_port, HW_PULSE_PORT_RESOLUTION, NULL);
        return 0;
    }
    return -WM_EUNSUPPORTED;
}

void hw_pulse_shutdown(void)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_PULSE_MAX; ++index)
    {
        free(g_pulse.channels[index]);
    }
    memset(&g_pulse, 0, sizeof(g_pulse));
    g_pulse_port = NULL;
}

/* ---------------------------------------------------------------------------
 * Saving the whole system: each channel in its slot, on its pin, with its
 * direction and idle level
 * ------------------------------------------------------------------------ */

#if HW_HAS_SYSTEM
static void hw_pulse_save(HwSystemStream* stream)
{
    uint32_t count = 0U;
    uint32_t index = 0U;

    for (index = 0U; index < HW_PULSE_MAX; ++index)
    {
        const HwPulseChannel* channel = g_pulse.channels[index];
        if (channel != NULL && channel->busy)
        {
            HW_REFUSE(stream, PULSE_ON_ITS_WAY);
            return;
        }
        count += channel != NULL ? 1U : 0U;
    }
    hw_host_system_put32(stream, count);
    for (index = 0U; index < HW_PULSE_MAX; ++index)
    {
        const HwPulseChannel* channel = g_pulse.channels[index];
        if (channel != NULL)
        {
            hw_host_system_put32(stream, index + 1U);
            hw_host_system_put32(stream, channel->gpio);
            hw_host_system_put32(stream, channel->flags);
        }
    }
}

static void hw_pulse_restore(HwSystemStream* stream)
{
    uint32_t count = hw_host_system_get_max(stream, HW_PULSE_MAX);
    uint32_t read = 0U;

    for (read = 0U; read < count && hw_host_system_ok(stream); ++read)
    {
        uint32_t id = hw_host_system_get_max(stream, HW_PULSE_MAX);
        uint32_t old_gpio = hw_host_system_get32(stream);
        uint32_t flags = hw_host_system_get32(stream);
        uint32_t gone = 0U;
        uint32_t gpio = 0U;
        HwPulseChannel* channel = NULL;

        if (!hw_host_system_ok(stream))
        {
            return;
        }
        if (id == 0U || g_pulse.channels[id - 1U] != NULL)
        {
            hw_host_system_fail(stream, -WM_EINVAL);
            return;
        }
        /* Its pin, which gpio restored first. */
        gpio = hw_host_system_device_id(stream, &hw_gpio_driver, old_gpio, &gone);
        if (gpio == 0U || g_pulse_port == NULL)
        {
            hw_host_system_device(stream, &hw_pulse_driver, id, 0U, gone);
            continue;
        }
        channel = (HwPulseChannel*)calloc(1U, sizeof(HwPulseChannel));
        if (channel == NULL)
        {
            hw_host_system_fail(stream, -WM_ENOMEM);
            return;
        }
        channel->gpio = gpio;
        channel->pin = hw_gpio_pin_number(gpio);
        channel->flags = flags;
        if (hw_pulse_port_pin(HW_PULSE_PORT_CONFIGURE, channel->pin, flags) != 0)
        {
            hw_gpio_close(gpio);
            free(channel);
            hw_host_system_device(stream, &hw_pulse_driver, id, 0U, HW_REASON_DEVICE_NOT_SET_UP);
            continue;
        }
        g_pulse.channels[id - 1U] = channel;
        hw_host_system_device(stream, &hw_pulse_driver, id, id, 0U);
    }
}
#endif

/* ---------------------------------------------------------------------------
 * The pulse interface for programs
 * ------------------------------------------------------------------------ */

static int hw_pulse_call_opener(const char* name, uint32_t length, void* context, uint32_t* out_id)
{
    return hw_pulse_open(name, length, *(const uint32_t*)context, out_id);
}

static HW_HOST_FUNCTION(hw_pulse_call_open)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(uint32_t, name_address);
    HW_HOST_ARG(uint32_t, name_length);
    HW_HOST_ARG(uint32_t, flags);
    HW_ABI_UNUSED();

    HW_HOST_RETURN(hw_driver_open(&hw_pulse_driver, name_address, name_length, hw_pulse_call_opener, &flags));
}

/* Items are 32-bit words the port works on in place: they must be aligned. */
static int32_t hw_pulse_guest_items(uint32_t address, uint32_t count, uint8_t access, HwGuestBuffer* out_items)
{
    int status = 0;

    if (count > 0x3FFFFFFFU || (address & 3U) != 0U)
    {
        return count > 0x3FFFFFFFU ? -WR_EFAULT : -WR_EINVAL;
    }
    status = hw_host_buffer_open(out_items, address, count * 4U, access);
    return status == 0 ? 0 : HW_GUEST_BUFFER_ERROR(status);
}

/*
 * The port is done with a program's buffer (status), or works on in the
 * background (-WM_EINPROGRESS): then a copy waits in the channel until
 * the end writes it back.
 */
static void hw_pulse_buffer_end(uint32_t id, HwGuestBuffer* buffer, int status)
{
    HwPulseChannel* channel = hw_pulse_slot(id);

    if (status == -WM_EINPROGRESS && channel != NULL)
    {
        hw_host_buffer_keep(buffer, &channel->kept);
    }
    else
    {
        (void)hw_host_buffer_close(buffer);
    }
}

static HW_HOST_FUNCTION(hw_pulse_call_send)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, items_address);
    HW_HOST_ARG(uint32_t, count);
    HW_HOST_ARG(uint32_t, carrier_hz);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_pulse_driver, handle, &id);
    HwGuestBuffer items;
    int32_t result = 0;
    int status = 0;
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    result = hw_pulse_guest_items(items_address, count, HW_GUEST_IN, &items);
    if (result < 0)
    {
        HW_HOST_RETURN(result);
    }
    if (hw_host_guest_begin((uint32_t*)raw_return) != 0)
    {
        hw_host_buffer_drop(&items);
        HW_HOST_RETURN(-WR_EFAULT);
    }
    status = hw_pulse_send(id, (const uint32_t*)(void*)items.data, count, carrier_hz);
    hw_pulse_buffer_end(id, &items, status);
    *raw_return = hw_abi_error(status);
    return hw_host_guest_end();
}

static HW_HOST_FUNCTION(hw_pulse_call_send_bits)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, data_address);
    HW_HOST_ARG(uint32_t, length);
    HW_HOST_ARG(uint32_t, zero_high_ns);
    HW_HOST_ARG(uint32_t, zero_low_ns);
    HW_HOST_ARG(uint32_t, one_high_ns);
    HW_HOST_ARG(uint32_t, one_low_ns);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_pulse_driver, handle, &id);
    uint32_t timing[4] = { zero_high_ns, zero_low_ns, one_high_ns, one_low_ns };
    HwGuestBuffer data;
    int status = 0;
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    if (length > 0x7FFFFFFFU)
    {
        HW_HOST_RETURN(-WR_EFAULT);
    }
    status = hw_host_buffer_open(&data, data_address, length, HW_GUEST_IN);
    if (status != 0)
    {
        HW_HOST_RETURN(HW_GUEST_BUFFER_ERROR(status));
    }
    if (hw_host_guest_begin((uint32_t*)raw_return) != 0)
    {
        hw_host_buffer_drop(&data);
        HW_HOST_RETURN(-WR_EFAULT);
    }
    status = hw_pulse_send_bits(id, data.data, length, timing);
    hw_pulse_buffer_end(id, &data, status);
    *raw_return = hw_abi_error(status);
    return hw_host_guest_end();
}

static HW_HOST_FUNCTION(hw_pulse_call_receive)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, items_address);
    HW_HOST_ARG(uint32_t, max);
    HW_HOST_ARG(uint32_t, idle_ns);
    HW_HOST_ARG(uint32_t, timeout_ms);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_pulse_driver, handle, &id);
    HwGuestBuffer items;
    uint32_t count = 0U;
    int32_t result = 0;
    int status = 0;
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    result = hw_pulse_guest_items(items_address, max, HW_GUEST_OUT, &items);
    if (result < 0)
    {
        HW_HOST_RETURN(result);
    }
    if (hw_host_guest_begin((uint32_t*)raw_return) != 0)
    {
        hw_host_buffer_drop(&items);
        HW_HOST_RETURN(-WR_EFAULT);
    }
    /* Done at once: the count now; in the background, the wakeup writes it. */
    status = hw_pulse_receive(id, (uint32_t*)(void*)items.data, max, idle_ns, timeout_ms, &count);
    hw_pulse_buffer_end(id, &items, status);
    *raw_return = status == 0 ? (int32_t)count : hw_abi_error(status);
    return hw_host_guest_end();
}

static HW_HOST_FUNCTION(hw_pulse_call_get)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, property);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_pulse_driver, handle, &id);
    uint32_t value = 0U;
    int status = 0;
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    status = hw_pulse_get(id, property, &value);
    HW_HOST_RETURN(hw_driver_property(status, value));
}

static const HwDriverCall hw_pulse_calls[] =
{
    { "open", "i(iii)", hw_pulse_call_open, 5U },
    { "send", "i(iiii)", hw_pulse_call_send, 5U },
    { "send-bits", "i(iiiiiii)", hw_pulse_call_send_bits, 5U },
    { "receive", "i(iiiii)", hw_pulse_call_receive, 5U },
    { "get", "i(ii)", hw_pulse_call_get, 5U },
};

const HwDriver hw_pulse_driver =
{
    .interface = "pulse",
    .calls = hw_pulse_calls,
    .call_count = (uint32_t)(sizeof(hw_pulse_calls) / sizeof(hw_pulse_calls[0])),
    .close = hw_pulse_close,
    .poll = hw_pulse_poll,
    .finish_task = hw_pulse_finish_task,
    .shutdown = hw_pulse_shutdown,
#if HW_HAS_SYSTEM
    .save = hw_pulse_save,
    .restore = hw_pulse_restore,
#endif
};

/* ---- As parts (wm.h, WmPart) ------------------------------------------------------------------------------- */

static int hw_pulse_port_attach(WmEngine* engine, const WmPart* part)
{
    return hw_part_result(engine, hw_pulse_port_set((const WmObject*)part));
}

/* Only the port this part set: one attached since stays. */
static int hw_pulse_port_detach(WmEngine* engine, const WmPart* part)
{
    return g_pulse_port == (const WmObject*)part ? hw_part_result(engine, hw_pulse_port_set(NULL)) : 0;
}

static const WmMethod hw_pulse_port_methods[] = {
    {"configure", "i(ii)"}, {"send", "i(ibi)"},  {"send_bits", "i(ibiiii)"}, {"receive", "i(iBii)"},
    {"finish", "v(i)"},     {"release", "v(i)"}, {"resolution", "i()"}};

const WmPartKind hw_pulse_port = {.name = "pulse port", .attach = hw_pulse_port_attach, .detach = hw_pulse_port_detach,
                                  .default_engine = 1, .methods = hw_pulse_port_methods,
                                  .method_count = WM_COUNT(hw_pulse_port_methods)};
