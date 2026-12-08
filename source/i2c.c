/*
 * I2C: devices by address on the buses the platform adds, whole
 * transactions of writes and reads, and the i2c interface programs import.
 * What all buses share is in bus.c.
 */

#include "hw_internal.h"

#include <stddef.h>
#include <string.h>

typedef struct HwI2cDevice
{
    HwBusDevice on;
    uint32_t address;
} HwI2cDevice;

/* A bus with room for a transfer's ops. */
typedef struct HwI2cBusState
{
    HwBus bus;
    HwI2cOp ops[HW_BUS_MAX_OPS];
} HwI2cBusState;

/* No port: every function NULL, as a port cleared to zeros was. */
static const HwI2cPort hw_i2c_no_port;

static struct
{
    HwBus* buses[HW_I2C_MAX_BUSES];
    HwI2cDevice devices[HW_I2C_MAX_DEVICES];
} g_i2c;
/* The port listed (it stays while attached), or the empty one: never NULL. A variable of its own, so the
 * state above stays zeros (.bss) and only this pointer has an initial value. */
static const HwI2cPort* g_i2c_port = &hw_i2c_no_port;

extern const HwBusKind hw_i2c_kind;

HwStatus hw_i2c_port_set(const HwI2cPort* port)
{
    if (port == NULL)
    {
        g_i2c_port = &hw_i2c_no_port;
        return HW_STATUS_OK;
    }
    if (port->transaction == NULL)
    {
        return HW_STATUS_INVALID_ARGUMENT;
    }
    g_i2c_port = port;
    return HW_STATUS_OK;
}

extern const HwDriver hw_i2c_driver;

HwStatus hw_i2c_add_bus(const char* name, uint32_t bus, uint32_t frequency_hz)
{
    HwStatus status = HW_STATUS_OK;

    if (frequency_hz == 0U)
    {
        return HW_STATUS_INVALID_ARGUMENT;
    }
    status = hw_bus_add(&hw_i2c_kind, name, bus, frequency_hz);
    if (status != HW_STATUS_OK)
    {
        return status;
    }
    /* A platform with these devices gives programs the i2c interface. */
    if (hw_driver_add(&hw_i2c_driver) != HW_STATUS_OK)
    {
        return HW_STATUS_LIMIT_REACHED;
    }
    return HW_STATUS_OK;
}

uint32_t hw_i2c_get_owner(uint32_t bus, uint32_t address)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_I2C_MAX_DEVICES; ++index)
    {
        const HwI2cDevice* device = &g_i2c.devices[index];
        if (device->on.owner != 0U && device->on.bus->bus == bus && device->address == address)
        {
            return device->on.owner;
        }
    }
    return 0U;
}

HwStatus hw_i2c_open(const char* bus_name, uint32_t length, uint32_t address, uint32_t* out_id)
{
    HwBus* bus = NULL;
    HwI2cDevice* slot = NULL;
    HwStatus status = HW_STATUS_OK;
    uint32_t index = 0U;

    if (!(g_i2c_port != &hw_i2c_no_port))
    {
        return HW_STATUS_UNSUPPORTED;
    }
    status = hw_bus_find(&hw_i2c_kind, bus_name, length, &bus);
    if (status != HW_STATUS_OK)
    {
        return status;
    }
    if (address > 0x7FU)
    {
        return HW_STATUS_INVALID_ARGUMENT;
    }
    for (index = 0U; index < HW_I2C_MAX_DEVICES; ++index)
    {
        HwI2cDevice* device = &g_i2c.devices[index];
        if (device->on.owner != 0U && device->on.bus == bus && device->address == address)
        {
            return HW_STATUS_BUSY;
        }
        if (device->on.owner == 0U && slot == NULL)
        {
            slot = device;
        }
    }
    if (slot == NULL)
    {
        return HW_STATUS_LIMIT_REACHED;
    }
    slot->on.bus = bus;
    slot->address = address;
    slot->on.owner = hw_host_task_id();
    *out_id = (uint32_t)(slot - g_i2c.devices + 1);
    return HW_STATUS_OK;
}

void hw_i2c_close(uint32_t id)
{
    HwBusDevice* device = hw_bus_device(&hw_i2c_kind, id);

    if (device != NULL)
    {
        memset(device, 0, sizeof(HwI2cDevice));
    }
}

HwStatus hw_i2c_transaction(uint32_t id, const HwI2cOp* ops, uint32_t count)
{
    HwI2cDevice* device = (HwI2cDevice*)hw_bus_device(&hw_i2c_kind, id);
    uint32_t index = 0U;

    if (device == NULL || count > HW_BUS_MAX_OPS)
    {
        return HW_STATUS_INVALID_ARGUMENT;
    }
    if (!(g_i2c_port != &hw_i2c_no_port))
    {
        return HW_STATUS_UNSUPPORTED;
    }
    for (index = 0U; index < count; ++index)
    {
        if (ops[index].kind != HW_I2C_WRITE && ops[index].kind != HW_I2C_READ)
        {
            return HW_STATUS_INVALID_ARGUMENT;
        }
    }
    return hw_bus_start(device->on.bus, device->address, device->on.bus->frequency_hz, 0U, 0U, ops, count, 1U);
}

void hw_i2c_shutdown(void)
{
    hw_bus_shutdown(&hw_i2c_kind);
    memset(&g_i2c, 0, sizeof(g_i2c));
    g_i2c_port = &hw_i2c_no_port;
}

/* ---- What bus.c asks of the kind ------------------------------------------- */

static HwStatus hw_i2c_run(HwBus* bus)
{
    return g_i2c_port->transaction(g_i2c_port->context, bus->bus, bus->device, bus->transfer_hz, ((HwI2cBusState*)bus)->ops,
                                  bus->count);
}

static void hw_i2c_finish(HwBus* bus)
{
    if (g_i2c_port->finish != NULL)
    {
        g_i2c_port->finish(g_i2c_port->context, bus->bus);
    }
}

/* An op of a program's transaction: 12 bytes, u32 kind, u32 data, u32 length. */
static int32_t hw_i2c_read_op(const uint8_t* record, HwBusBuffers* buffers, void* out)
{
    HwI2cOp* op = (HwI2cOp*)out;
    uint32_t kind = HW_HOST_READ32(record);

    if (kind != HW_I2C_WRITE && kind != HW_I2C_READ)
    {
        return -WR_EINVAL;
    }
    op->kind = (uint8_t)kind;
    op->length = HW_HOST_READ32(record + 8U);
    return hw_bus_guest_data(buffers, HW_HOST_READ32(record + 4U), op->length,
                             kind == HW_I2C_WRITE ? HW_GUEST_IN : HW_GUEST_OUT, &op->data);
}

static HwStatus hw_i2c_run_ops(uint32_t id, const void* ops, uint32_t count)
{
    return hw_i2c_transaction(id, (const HwI2cOp*)ops, count);
}

#if HW_HAS_SYSTEM
static void hw_i2c_save_device(HwSystemStream* stream, const HwBusDevice* device)
{
    hw_host_system_put32(stream, ((const HwI2cDevice*)device)->address);
}

static uint8_t hw_i2c_restore_device(HwSystemStream* stream, HwBusDevice* device, const HwBus* bus, const char** gone)
{
    (void)gone;
    ((HwI2cDevice*)device)->address = hw_host_system_get_max(stream, 0x7FU);
    return bus != NULL && (g_i2c_port != &hw_i2c_no_port);
}
#endif

const HwBusKind hw_i2c_kind = {
    .kind = HW_BUS_I2C,
    .max = HW_I2C_MAX_BUSES,
    .device_max = HW_I2C_MAX_DEVICES,
    .op_record = 12U,
    .op_size = sizeof(HwI2cOp),
    .bus_size = sizeof(HwI2cBusState),
    .ops_offset = offsetof(HwI2cBusState, ops),
    .device_size = sizeof(HwI2cDevice),
    .buses = g_i2c.buses,
    .devices = (uint8_t*)g_i2c.devices,
    .driver = &hw_i2c_driver,
    .run = hw_i2c_run,
    .finish = hw_i2c_finish,
    .read_op = hw_i2c_read_op,
    .transaction = hw_i2c_run_ops,
#if HW_HAS_SYSTEM
    .save_device = hw_i2c_save_device,
    .restore_device = hw_i2c_restore_device,
#endif
};

/* ---- The i2c interface for programs ---------------------------------------- */

static HW_HOST_FUNCTION(hw_i2c_call_open)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(uint32_t, bus_address);
    HW_HOST_ARG(uint32_t, bus_length);
    HW_HOST_ARG(uint32_t, address);
    HW_HOST_ARG(uint32_t, flags);
    const char* bus = NULL;
    char bus_storage[HW_ABI_NAME_MAX];
    uint32_t id = 0U;
    int32_t handle = 0;
    HwStatus status = HW_STATUS_OK;
    HW_ABI_UNUSED();

    handle = hw_abi_read_name(bus_address, bus_length, bus_storage, &bus);
    if (handle < 0)
    {
        HW_HOST_RETURN(handle);
    }
    if (bus == NULL || flags != 0U)
    {
        HW_HOST_RETURN(-WR_EINVAL);
    }
    status = hw_i2c_open(bus, bus_length, address, &id);
    HW_HOST_RETURN(hw_bus_handle(&hw_i2c_kind, status, id));
}

static HW_HOST_FUNCTION(hw_i2c_call_transaction)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, ops_address);
    HW_HOST_ARG(uint32_t, count);
    HW_ABI_UNUSED();

    return hw_bus_call_transaction(&hw_i2c_kind, handle, ops_address, count, raw_return);
}

static void hw_i2c_poll(void)
{
    hw_bus_poll(&hw_i2c_kind);
}

static void hw_i2c_finish_task(uint32_t task_id)
{
    hw_bus_finish_task(&hw_i2c_kind, task_id);
}

#if HW_HAS_SYSTEM
static void hw_i2c_save(HwSystemStream* stream)
{
    hw_bus_save(stream, &hw_i2c_kind);
}

static void hw_i2c_restore(HwSystemStream* stream)
{
    hw_bus_restore(stream, &hw_i2c_kind);
}
#endif

static const HwDriverCall hw_i2c_calls[] =
{
    { "open", "i(iiii)", hw_i2c_call_open, 3U },
    { "transaction", "i(iii)", hw_i2c_call_transaction, 3U },
};

const HwDriver hw_i2c_driver =
{
    .interface = "i2c",
    .calls = hw_i2c_calls,
    .call_count = (uint32_t)(sizeof(hw_i2c_calls) / sizeof(hw_i2c_calls[0])),
    .close = hw_i2c_close,
    .poll = hw_i2c_poll,
    .finish_task = hw_i2c_finish_task,
    .shutdown = hw_i2c_shutdown,
#if HW_HAS_SYSTEM
    .save = hw_i2c_save,
    .restore = hw_i2c_restore,
#endif
};

/* ---- As parts (wm.h, WmPart) ------------------------------------------------------------------------------- */

static WmResult hw_i2c_port_attach(const WmPart* part)
{
    return hw_part_result(hw_i2c_port_set((const HwI2cPort*)part));
}

static WmResult hw_i2c_port_detach(const WmPart* part)
{
    (void)part;
    return hw_part_result(hw_i2c_port_set(NULL));
}

static WmResult hw_i2c_bus_part_attach(const WmPart* part)
{
    const HwI2cBus* p = (const HwI2cBus*)part;
    return hw_part_result(hw_i2c_add_bus(p->name, p->bus, p->frequency_hz));
}

const WmPartKind hw_i2c_port = {"i2c port", hw_i2c_port_attach, hw_i2c_port_detach};
const WmPartKind hw_i2c_bus = {"i2c bus", hw_i2c_bus_part_attach, NULL};
