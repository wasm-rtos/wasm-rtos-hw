/*
 * SPI: devices by chip select on the buses the platform adds (or a whole
 * bus, the program driving chip select), transactions of writes, reads,
 * transfers and delays, and the spi interface programs import. What all
 * buses share is in bus.c.
 */

#include "hw_internal.h"

#include <stddef.h>
#include <string.h>

/* Longest delay op, in microseconds. */
#define HW_SPI_MAX_DELAY_US 65535U

typedef struct HwSpiDevice
{
    HwBusDevice on;
    uint32_t mode;
    uint32_t frequency_hz;
    /* The library's GPIO id of chip select, 0 when the program drives it. */
    uint32_t cs;
    uint32_t cs_pin;
} HwSpiDevice;

/* A bus with room for a transfer's ops. */
typedef struct HwSpiBusState
{
    HwBus bus;
    HwSpiOp ops[HW_BUS_MAX_OPS];
} HwSpiBusState;

/* No port: every function NULL, as a port cleared to zeros was. */
static const HwSpiPort hw_spi_no_port;

static struct
{
    HwBus* buses[HW_SPI_MAX_BUSES];
    HwSpiDevice devices[HW_SPI_MAX_DEVICES];
} g_spi;
/* The port listed (it stays while attached), or the empty one: never NULL. A variable of its own, so the
 * state above stays zeros (.bss) and only this pointer has an initial value. */
static const HwSpiPort* g_spi_port = &hw_spi_no_port;

extern const HwBusKind hw_spi_kind;

HwStatus hw_spi_port_set(const HwSpiPort* port)
{
    if (port == NULL)
    {
        g_spi_port = &hw_spi_no_port;
        return HW_STATUS_OK;
    }
    if (port->transaction == NULL)
    {
        return HW_STATUS_INVALID_ARGUMENT;
    }
    g_spi_port = port;
    return HW_STATUS_OK;
}

extern const HwDriver hw_spi_driver;

HwStatus hw_spi_add_bus(const char* name, uint32_t bus, uint32_t max_hz)
{
    HwStatus status = HW_STATUS_OK;

    if (max_hz == 0U)
    {
        return HW_STATUS_INVALID_ARGUMENT;
    }
    status = hw_bus_add(&hw_spi_kind, name, bus, max_hz);
    if (status != HW_STATUS_OK)
    {
        return status;
    }
    /* A platform with these devices gives programs the spi interface. */
    if (hw_driver_add(&hw_spi_driver) != HW_STATUS_OK)
    {
        return HW_STATUS_LIMIT_REACHED;
    }
    return HW_STATUS_OK;
}

uint32_t hw_spi_get_owner(uint32_t bus, uint32_t cs_pin)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_SPI_MAX_DEVICES; ++index)
    {
        const HwSpiDevice* device = &g_spi.devices[index];
        if (device->on.owner != 0U && device->on.bus->bus == bus && device->cs_pin == cs_pin)
        {
            return device->on.owner;
        }
    }
    return 0U;
}

HwStatus hw_spi_open(const char* bus_name, uint32_t bus_length, const char* cs, uint32_t cs_length,
                     uint32_t mode, uint32_t frequency_hz, uint32_t* out_id)
{
    HwBus* bus = NULL;
    HwSpiDevice* slot = NULL;
    HwStatus status = HW_STATUS_OK;
    uint32_t index = 0U;

    if (g_spi_port == &hw_spi_no_port)
    {
        return HW_STATUS_UNSUPPORTED;
    }
    status = hw_bus_find(&hw_spi_kind, bus_name, bus_length, &bus);
    if (status != HW_STATUS_OK)
    {
        return status;
    }
    if ((mode & ~(HW_SPI_CPHA | HW_SPI_CPOL | HW_SPI_LSB_FIRST)) != 0U)
    {
        return HW_STATUS_INVALID_ARGUMENT;
    }
    /* A program that drives chip select itself needs the bus to itself. */
    for (index = 0U; index < HW_SPI_MAX_DEVICES; ++index)
    {
        HwSpiDevice* device = &g_spi.devices[index];
        if (device->on.owner != 0U && device->on.bus == bus && (device->cs == 0U || cs_length == 0U))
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

    memset(slot, 0, sizeof(*slot));
    slot->cs_pin = HW_BUS_NO_CS;
    if (cs_length > 0U)
    {
        status = hw_gpio_open_physical(cs, cs_length, &slot->cs);
        if (status != HW_STATUS_OK)
        {
            slot->cs = 0U;
            return status;
        }
        slot->cs_pin = hw_gpio_pin_number(slot->cs);
    }
    slot->on.bus = bus;
    slot->mode = mode;
    slot->frequency_hz = frequency_hz == 0U || frequency_hz > bus->frequency_hz ? bus->frequency_hz : frequency_hz;
    slot->on.owner = hw_host_task_id();
    *out_id = (uint32_t)(slot - g_spi.devices + 1);
    return HW_STATUS_OK;
}

void hw_spi_close(uint32_t id)
{
    HwSpiDevice* device = (HwSpiDevice*)hw_bus_device(&hw_spi_kind, id);

    if (device == NULL)
    {
        return;
    }
    if (device->cs != 0U)
    {
        hw_gpio_close(device->cs);
    }
    memset(device, 0, sizeof(*device));
}

HwStatus hw_spi_transaction(uint32_t id, const HwSpiOp* ops, uint32_t count)
{
    HwSpiDevice* device = (HwSpiDevice*)hw_bus_device(&hw_spi_kind, id);
    uint32_t index = 0U;

    if (device == NULL || count == 0U || count > HW_BUS_MAX_OPS)
    {
        return HW_STATUS_INVALID_ARGUMENT;
    }
    if (g_spi_port == &hw_spi_no_port)
    {
        return HW_STATUS_UNSUPPORTED;
    }
    for (index = 0U; index < count; ++index)
    {
        const HwSpiOp* op = &ops[index];
        if (op->kind < HW_SPI_WRITE || op->kind > HW_SPI_DELAY_US ||
            (op->kind == HW_SPI_DELAY_US && op->length > HW_SPI_MAX_DELAY_US))
        {
            return HW_STATUS_INVALID_ARGUMENT;
        }
    }
    return hw_bus_start(device->on.bus, device->cs_pin, device->frequency_hz, device->mode, device->cs, ops, count, 1U);
}

void hw_spi_shutdown(void)
{
    hw_bus_shutdown(&hw_spi_kind);
    memset(&g_spi, 0, sizeof(g_spi));
    g_spi_port = &hw_spi_no_port;
}

/* ---- What bus.c asks of the kind ------------------------------------------- */

static HwStatus hw_spi_run(HwBus* bus)
{
    return g_spi_port->transaction(g_spi_port->context, bus->bus, bus->mode, bus->transfer_hz, ((HwSpiBusState*)bus)->ops,
                                  bus->count);
}

static void hw_spi_finish(HwBus* bus)
{
    if (g_spi_port->finish != NULL)
    {
        g_spi_port->finish(g_spi_port->context, bus->bus);
    }
}

/* An op of a program's transaction: 16 bytes, u32 kind, u32 write, u32 read, u32 length. */
static int32_t hw_spi_read_op(const uint8_t* record, HwBusBuffers* buffers, void* out)
{
    HwSpiOp* op = (HwSpiOp*)out;
    uint32_t kind = HW_HOST_READ32(record);
    uint32_t length = HW_HOST_READ32(record + 12U);
    uint8_t* write = NULL;
    int32_t result = 0;

    if (kind < HW_SPI_WRITE || kind > HW_SPI_DELAY_US)
    {
        return -WR_EINVAL;
    }
    op->kind = (uint8_t)kind;
    op->read = NULL;
    op->length = length;
    if (kind == HW_SPI_WRITE || kind == HW_SPI_TRANSFER)
    {
        result = hw_bus_guest_data(buffers, HW_HOST_READ32(record + 4U), length, HW_GUEST_IN, &write);
    }
    op->write = write;
    if (result == 0 && (kind == HW_SPI_READ || kind == HW_SPI_TRANSFER))
    {
        result = hw_bus_guest_data(buffers, HW_HOST_READ32(record + 8U), length, HW_GUEST_OUT, &op->read);
    }
    return result;
}

static HwStatus hw_spi_run_ops(uint32_t id, const void* ops, uint32_t count)
{
    return hw_spi_transaction(id, (const HwSpiOp*)ops, count);
}

#if HW_HAS_SYSTEM
static void hw_spi_save_device(HwSystemStream* stream, const HwBusDevice* on)
{
    const HwSpiDevice* device = (const HwSpiDevice*)on;

    hw_host_system_put32(stream, device->mode);
    hw_host_system_put32(stream, device->frequency_hz);
    hw_host_system_put32(stream, device->cs);
}

/* Its chip select is a pin gpio restored first. */
static uint8_t hw_spi_restore_device(HwSystemStream* stream, HwBusDevice* on, const HwBus* bus, const char** gone)
{
    HwSpiDevice* device = (HwSpiDevice*)on;
    uint32_t old_cs = 0U;

    device->mode = hw_host_system_get32(stream);
    device->frequency_hz = hw_host_system_get32(stream);
    old_cs = hw_host_system_get32(stream);
    if (!hw_host_system_ok(stream))
    {
        return 0U;
    }
    if (old_cs != 0U)
    {
        device->cs = hw_host_system_device_id(stream, &hw_gpio_driver, old_cs, gone);
    }
    if (bus == NULL || g_spi_port == &hw_spi_no_port || (old_cs != 0U && device->cs == 0U))
    {
        if (device->cs != 0U)
        {
            hw_gpio_close(device->cs);
        }
        return 0U;
    }
    device->cs_pin = device->cs != 0U ? hw_gpio_pin_number(device->cs) : HW_BUS_NO_CS;
    return 1U;
}
#endif

const HwBusKind hw_spi_kind = {
    .kind = HW_BUS_SPI,
    .max = HW_SPI_MAX_BUSES,
    .device_max = HW_SPI_MAX_DEVICES,
    .op_record = 16U,
    .op_size = sizeof(HwSpiOp),
    .bus_size = sizeof(HwSpiBusState),
    .ops_offset = offsetof(HwSpiBusState, ops),
    .device_size = sizeof(HwSpiDevice),
    .buses = g_spi.buses,
    .devices = (uint8_t*)g_spi.devices,
    .driver = &hw_spi_driver,
    .run = hw_spi_run,
    .finish = hw_spi_finish,
    .read_op = hw_spi_read_op,
    .transaction = hw_spi_run_ops,
#if HW_HAS_SYSTEM
    .save_device = hw_spi_save_device,
    .restore_device = hw_spi_restore_device,
#endif
};

/* ---- The spi interface for programs ---------------------------------------- */

static HW_HOST_FUNCTION(hw_spi_call_open)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(uint32_t, bus_address);
    HW_HOST_ARG(uint32_t, bus_length);
    HW_HOST_ARG(uint32_t, cs_address);
    HW_HOST_ARG(uint32_t, cs_length);
    HW_HOST_ARG(uint32_t, mode);
    HW_HOST_ARG(uint32_t, frequency_hz);
    const char* bus = NULL;
    char bus_storage[HW_ABI_NAME_MAX];
    const char* cs = NULL;
    char cs_storage[HW_ABI_NAME_MAX];
    uint32_t id = 0U;
    int32_t handle = 0;
    HwStatus status = HW_STATUS_OK;
    HW_ABI_UNUSED();

    handle = hw_abi_read_name(bus_address, bus_length, bus_storage, &bus);
    if (handle >= 0)
    {
        handle = hw_abi_read_name(cs_address, cs_length, cs_storage, &cs);
    }
    if (handle < 0)
    {
        HW_HOST_RETURN(handle);
    }
    if (bus == NULL)
    {
        HW_HOST_RETURN(-WR_EINVAL);
    }
    status = hw_spi_open(bus, bus_length, cs, cs_length, mode, frequency_hz, &id);
    HW_HOST_RETURN(hw_bus_handle(&hw_spi_kind, status, id));
}

static HW_HOST_FUNCTION(hw_spi_call_transaction)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, ops_address);
    HW_HOST_ARG(uint32_t, count);
    HW_ABI_UNUSED();

    return hw_bus_call_transaction(&hw_spi_kind, handle, ops_address, count, raw_return);
}

static void hw_spi_poll(void)
{
    hw_bus_poll(&hw_spi_kind);
}

static void hw_spi_finish_task(uint32_t task_id)
{
    hw_bus_finish_task(&hw_spi_kind, task_id);
}

#if HW_HAS_SYSTEM
static void hw_spi_save(HwSystemStream* stream)
{
    hw_bus_save(stream, &hw_spi_kind);
}

static void hw_spi_restore(HwSystemStream* stream)
{
    hw_bus_restore(stream, &hw_spi_kind);
}
#endif

static const HwDriverCall hw_spi_calls[] =
{
    { "open", "i(iiiiii)", hw_spi_call_open, 3U },
    { "transaction", "i(iii)", hw_spi_call_transaction, 3U },
};

const HwDriver hw_spi_driver =
{
    .interface = "spi",
    .calls = hw_spi_calls,
    .call_count = (uint32_t)(sizeof(hw_spi_calls) / sizeof(hw_spi_calls[0])),
    .close = hw_spi_close,
    .poll = hw_spi_poll,
    .finish_task = hw_spi_finish_task,
    .shutdown = hw_spi_shutdown,
#if HW_HAS_SYSTEM
    .save = hw_spi_save,
    .restore = hw_spi_restore,
#endif
};

/* ---- As parts (wm.h, WmPart) ------------------------------------------------------------------------------- */

static WmResult hw_spi_port_attach(const WmPart* part)
{
    return hw_part_result(hw_spi_port_set((const HwSpiPort*)part));
}

static WmResult hw_spi_port_detach(const WmPart* part)
{
    (void)part;
    return hw_part_result(hw_spi_port_set(NULL));
}

static WmResult hw_spi_bus_part_attach(const WmPart* part)
{
    const HwSpiBus* p = (const HwSpiBus*)part;
    return hw_part_result(hw_spi_add_bus(p->name, p->bus, p->max_hz));
}

const WmPartKind hw_spi_port = {"spi port", hw_spi_port_attach, hw_spi_port_detach};
const WmPartKind hw_spi_bus = {"spi bus", hw_spi_bus_part_attach, NULL};
