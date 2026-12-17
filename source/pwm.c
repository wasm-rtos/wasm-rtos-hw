/*
 * PWM outputs on GPIO pins: the pin is owned as an opened GPIO, and the
 * platform's PWM port drives it. Duty is normalized, 0 (off) to 65535
 * (fully on), so a program means the same on every chip.
 */

#include "hw_internal.h"

#include <string.h>

#ifndef HW_PWM_MAX
#define HW_PWM_MAX 8U
#endif

typedef struct HwPwmOutput
{
    uint8_t used;
    uint32_t gpio;
    uint32_t pin;
    uint8_t inverted;
    uint32_t frequency_hz;
    uint32_t duty;
} HwPwmOutput;


static struct
{
    HwPwmOutput outputs[HW_PWM_MAX];
} g_pwm;
/* The port listed (it stays while attached), or NULL. */
static const WmObject* g_pwm_port;

static HwPwmOutput* hw_pwm_slot(uint32_t id)
{
    return id >= 1U && id <= HW_PWM_MAX && g_pwm.outputs[id - 1U].used ? &g_pwm.outputs[id - 1U] : NULL;
}

/* The duty on the pin for the program's duty. */
static uint32_t hw_pwm_physical(const HwPwmOutput* output, uint32_t duty)
{
    return output->inverted ? HW_PWM_DUTY_MAX - duty : duty;
}

extern const HwDriver hw_pwm_driver;

/* The port starts output's pin at frequency_hz and duty: 0, its frequency noted, or a negative error. */
static int hw_pwm_port_start(HwPwmOutput* output, uint32_t frequency_hz, uint32_t duty)
{
    uint32_t args[3] = {output->pin, frequency_hz, hw_pwm_physical(output, duty)};
    int32_t actual = (int32_t)wm_object_call(g_pwm_port, HW_PWM_START, args);

    if (actual < 0)
    {
        return actual;
    }
    output->frequency_hz = actual != 0 ? (uint32_t)actual : frequency_hz;
    return 0;
}

int hw_pwm_port_set(const WmObject* port)
{
    if (port == NULL)
    {
        g_pwm_port = NULL;
        return 0;
    }
    if (port->calls[HW_PWM_START] == NULL || port->calls[HW_PWM_SET_DUTY] == NULL || port->calls[HW_PWM_STOP] == NULL)
    {
        return -WM_EINVAL;
    }
    g_pwm_port = port;
    /* A platform with a PWM port gives programs the pwm interface. */
    if (hw_driver_add(&hw_pwm_driver) != 0)
    {
        return -WM_ELIMIT;
    }
    return 0;
}

int hw_pwm_open(const char* name, uint32_t length, uint32_t frequency_hz, uint32_t flags, uint32_t* out_id)
{
    HwPwmOutput* slot = NULL;
    int status = 0;
    uint32_t index = 0U;

    if (g_pwm_port == NULL)
    {
        return -WM_EUNSUPPORTED;
    }
    if (frequency_hz == 0U || (flags & ~HW_PWM_ACTIVE_LOW) != 0U)
    {
        return -WM_EINVAL;
    }
    for (index = 0U; index < HW_PWM_MAX && slot == NULL; ++index)
    {
        if (!g_pwm.outputs[index].used)
        {
            slot = &g_pwm.outputs[index];
        }
    }
    if (slot == NULL)
    {
        return -WM_ELIMIT;
    }
    memset(slot, 0, sizeof(*slot));
    status = hw_gpio_open_pwm(name, length, (flags & HW_PWM_ACTIVE_LOW) != 0U, &slot->gpio, &slot->inverted);
    if (status != 0)
    {
        return status;
    }
    slot->pin = hw_gpio_pin_number(slot->gpio);
    status = hw_pwm_port_start(slot, frequency_hz, 0U);
    if (status != 0)
    {
        hw_gpio_close(slot->gpio);
        return status;
    }
    slot->used = 1U;
    *out_id = (uint32_t)(slot - g_pwm.outputs + 1);
    return 0;
}

int hw_pwm_set_duty(uint32_t id, uint32_t duty)
{
    HwPwmOutput* output = hw_pwm_slot(id);
    uint32_t args[2];
    int32_t status = 0;

    if (output == NULL || duty > HW_PWM_DUTY_MAX)
    {
        return -WM_EINVAL;
    }
    args[0] = output->pin;
    args[1] = hw_pwm_physical(output, duty);
    status = (int32_t)wm_object_call(g_pwm_port, HW_PWM_SET_DUTY, args);
    if (status < 0)
    {
        return status;
    }
    output->duty = duty;
    return 0;
}

int hw_pwm_set_frequency(uint32_t id, uint32_t frequency_hz)
{
    HwPwmOutput* output = hw_pwm_slot(id);
    uint32_t args[2];
    int32_t actual = 0;

    if (output == NULL || frequency_hz == 0U)
    {
        return -WM_EINVAL;
    }
    if (g_pwm_port->calls[HW_PWM_SET_FREQUENCY] == NULL)
    {
        return -WM_EUNSUPPORTED;
    }
    args[0] = output->pin;
    args[1] = frequency_hz;
    actual = (int32_t)wm_object_call(g_pwm_port, HW_PWM_SET_FREQUENCY, args);
    if (actual < 0)
    {
        return actual;
    }
    output->frequency_hz = actual != 0 ? (uint32_t)actual : frequency_hz;
    return 0;
}

int hw_pwm_get(uint32_t id, uint32_t property, uint32_t* out_value)
{
    HwPwmOutput* output = hw_pwm_slot(id);

    if (output == NULL)
    {
        return -WM_EINVAL;
    }
    switch (property)
    {
        case HW_PWM_PROP_FREQUENCY: *out_value = output->frequency_hz; return 0;
        case HW_PWM_PROP_DUTY: *out_value = output->duty; return 0;
        default: return -WM_EUNSUPPORTED;
    }
}

/* The output stops and the pin goes back to an input, as for a closed GPIO. */
void hw_pwm_close(uint32_t id)
{
    HwPwmOutput* output = hw_pwm_slot(id);

    if (output == NULL)
    {
        return;
    }
    if (g_pwm_port != NULL)
    {
        uint32_t args[1] = {output->pin};
        (void)wm_object_call(g_pwm_port, HW_PWM_STOP, args);
    }
    hw_gpio_close(output->gpio);
    memset(output, 0, sizeof(*output));
}

void hw_pwm_shutdown(void)
{
    memset(&g_pwm, 0, sizeof(g_pwm));
    g_pwm_port = NULL;
}

/* ---------------------------------------------------------------------------
 * Saving the whole system: each output in its slot, on its pin, with its
 * frequency and duty
 * ------------------------------------------------------------------------ */

#if HW_HAS_SYSTEM
static void hw_pwm_save(HwSystemStream* stream)
{
    uint32_t count = 0U;
    uint32_t index = 0U;

    for (index = 0U; index < HW_PWM_MAX; ++index)
    {
        count += g_pwm.outputs[index].used ? 1U : 0U;
    }
    hw_host_system_put32(stream, count);
    for (index = 0U; index < HW_PWM_MAX; ++index)
    {
        const HwPwmOutput* output = &g_pwm.outputs[index];
        if (output->used)
        {
            hw_host_system_put32(stream, index + 1U);
            hw_host_system_put32(stream, output->gpio);
            hw_host_system_put32(stream, output->inverted);
            hw_host_system_put32(stream, output->frequency_hz);
            hw_host_system_put32(stream, output->duty);
        }
    }
}

static void hw_pwm_restore(HwSystemStream* stream)
{
    uint32_t count = hw_host_system_get_max(stream, HW_PWM_MAX);
    uint32_t read = 0U;

    for (read = 0U; read < count && hw_host_system_ok(stream); ++read)
    {
        uint32_t id = hw_host_system_get_max(stream, HW_PWM_MAX);
        uint32_t old_gpio = hw_host_system_get32(stream);
        uint8_t inverted = (uint8_t)hw_host_system_get_max(stream, 1U);
        uint32_t frequency_hz = hw_host_system_get32(stream);
        uint32_t duty = hw_host_system_get_max(stream, HW_PWM_DUTY_MAX);
        uint32_t gone = 0U;
        uint32_t gpio = 0U;
        HwPwmOutput* output = NULL;

        if (!hw_host_system_ok(stream))
        {
            return;
        }
        if (id == 0U || g_pwm.outputs[id - 1U].used || frequency_hz == 0U)
        {
            hw_host_system_fail(stream, -WM_EINVAL);
            return;
        }
        /* Its pin, which gpio restored first. */
        gpio = hw_host_system_device_id(stream, &hw_gpio_driver, old_gpio, &gone);
        if (gpio == 0U || g_pwm_port == NULL)
        {
            hw_host_system_device(stream, &hw_pwm_driver, id, 0U, gone);
            continue;
        }
        output = &g_pwm.outputs[id - 1U];
        memset(output, 0, sizeof(*output));
        output->gpio = gpio;
        output->pin = hw_gpio_pin_number(gpio);
        output->inverted = inverted;
        output->duty = duty;
        if (hw_pwm_port_start(output, frequency_hz, duty) != 0)
        {
            hw_gpio_close(gpio);
            memset(output, 0, sizeof(*output));
            hw_host_system_device(stream, &hw_pwm_driver, id, 0U, HW_REASON_DEVICE_NOT_SET_UP);
            continue;
        }
        output->used = 1U;
        hw_host_system_device(stream, &hw_pwm_driver, id, id, 0U);
    }
}
#endif

/* ---------------------------------------------------------------------------
 * The pwm interface for programs
 * ------------------------------------------------------------------------ */

typedef struct HwAbiPwmOpen
{
    uint32_t frequency_hz;
    uint32_t flags;
} HwAbiPwmOpen;

static int hw_pwm_call_opener(const char* name, uint32_t length, void* context, uint32_t* out_id)
{
    const HwAbiPwmOpen* open = (const HwAbiPwmOpen*)context;
    return hw_pwm_open(name, length, open->frequency_hz, open->flags, out_id);
}

static HW_HOST_FUNCTION(hw_pwm_call_open)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(uint32_t, name_address);
    HW_HOST_ARG(uint32_t, name_length);
    HW_HOST_ARG(uint32_t, frequency_hz);
    HW_HOST_ARG(uint32_t, flags);
    HwAbiPwmOpen open = { frequency_hz, flags };
    HW_ABI_UNUSED();

    HW_HOST_RETURN(hw_driver_open(&hw_pwm_driver, name_address, name_length, hw_pwm_call_opener, &open));
}

static HW_HOST_FUNCTION(hw_pwm_call_set_duty)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, duty);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_pwm_driver, handle, &id);
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    HW_HOST_RETURN(hw_abi_error(hw_pwm_set_duty(id, duty)));
}

static HW_HOST_FUNCTION(hw_pwm_call_set_frequency)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, frequency_hz);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_pwm_driver, handle, &id);
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    HW_HOST_RETURN(hw_abi_error(hw_pwm_set_frequency(id, frequency_hz)));
}

static HW_HOST_FUNCTION(hw_pwm_call_get)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, property);
    uint32_t id = 0U;
    int found = hw_driver_handle_get(&hw_pwm_driver, handle, &id);
    uint32_t value = 0U;
    HW_ABI_UNUSED();

    if (!found)
    {
        HW_HOST_RETURN(-WR_EBADH);
    }
    {
        /* The call fills value: it must happen before value is read. */
        int status = hw_pwm_get(id, property, &value);
        HW_HOST_RETURN(hw_driver_property(status, value));
    }
}

static const HwDriverCall hw_pwm_calls[] =
{
    { "open", "i(iiii)", hw_pwm_call_open, 4U },
    { "set-duty", "i(ii)", hw_pwm_call_set_duty, 4U },
    { "set-frequency", "i(ii)", hw_pwm_call_set_frequency, 4U },
    { "get", "i(ii)", hw_pwm_call_get, 4U },
};

const HwDriver hw_pwm_driver =
{
    .interface = "pwm",
    .calls = hw_pwm_calls,
    .call_count = (uint32_t)(sizeof(hw_pwm_calls) / sizeof(hw_pwm_calls[0])),
    .close = hw_pwm_close,
    .shutdown = hw_pwm_shutdown,
#if HW_HAS_SYSTEM
    .save = hw_pwm_save,
    .restore = hw_pwm_restore,
#endif
};

/* ---- As parts (wm.h, WmPart) ------------------------------------------------------------------------------- */

static int hw_pwm_port_attach(WmEngine* engine, const WmPart* part)
{
    return hw_part_result(engine, hw_pwm_port_set((const WmObject*)part));
}

/* Only the port this part set: one attached since stays. */
static int hw_pwm_port_detach(WmEngine* engine, const WmPart* part)
{
    return g_pwm_port == (const WmObject*)part ? hw_part_result(engine, hw_pwm_port_set(NULL)) : 0;
}

/* The port's methods, in the order of hw.h's HW_PWM_* indexes. */
static const WmMethod hw_pwm_port_methods[] = {
    {"start", "i(iii)"},
    {"set_duty", "i(ii)"},
    {"set_frequency", "i(ii)"},
    {"stop", "v(i)"},
};

const WmPartKind hw_pwm_port = {.name = "pwm port", .attach = hw_pwm_port_attach, .detach = hw_pwm_port_detach,
                                .default_engine = 1, .methods = hw_pwm_port_methods,
                                .method_count = WM_COUNT(hw_pwm_port_methods)};
