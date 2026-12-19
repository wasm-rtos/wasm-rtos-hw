/*
 * Buses: what I2C (i2c.c), SPI (spi.c) and 1-Wire (onewire.c) share. A kind
 * of bus comes in with its first bus (hw_bus_add) and leaves at its
 * shutdown, so a firmware carries only the kinds its platform adds. Here:
 * buses by name, a transaction started and, when the port runs it in the
 * background, finished and handed to its program; the program's buffers of
 * a transaction; the trace of every one; a .wasm module's port, its
 * transaction laid out in one buffer; the buses in a saved system.
 */

#include "hw_internal.h"

#include <stdlib.h>
#include <string.h>

static struct
{
    /* A port uses its kind to find the bus it reports on. */
    const HwBusKind* kinds[HW_BUS_ONEWIRE + 1U];
    HwBusTraceFunction trace;
    void* trace_context;
    /* The .wasm ports listed (hw_bus_wasm_port), and how their transactions are laid out: NULL while none is. */
    const WmObject* wasm_ports[HW_BUS_ONEWIRE];
    int (*lay_out)(const HwBus* bus, const WmObject* port, uint32_t* args, uint32_t ops_at);
} g_bus_registry;

int hw_bus_add(const HwBusKind* kind, const char* name, uint32_t bus, uint32_t frequency_hz)
{
    size_t length = name != NULL ? strlen(name) : 0U;
    HwBus** buses = kind->buses;
    HwBus* slot = NULL;
    uint32_t free_index = kind->max;
    uint32_t index = 0U;

    if (length == 0U || length > HW_BUS_NAME_MAX)
    {
        return -WM_EINVAL;
    }
    for (index = 0U; index < kind->max; ++index)
    {
        if (buses[index] != NULL &&
            (buses[index]->bus == bus ||
             (buses[index]->name_length == length && memcmp(buses[index]->name, name, length) == 0)))
        {
            return -WM_EINUSE;
        }
        if (buses[index] == NULL && free_index == kind->max)
        {
            free_index = index;
        }
    }
    if (free_index == kind->max)
    {
        return -WM_ELIMIT;
    }
    slot = (HwBus*)calloc(1U, kind->bus_size);
    if (slot == NULL)
    {
        return -WM_ENOMEM;
    }
    slot->kind = kind;
    slot->ops = (uint8_t*)slot + kind->ops_offset;
    slot->bus = bus;
    slot->name = name;
    slot->name_length = (uint8_t)length;
    slot->frequency_hz = frequency_hz;
    buses[free_index] = slot;
    g_bus_registry.kinds[kind->kind] = kind;
    return 0;
}

/* The bus called name; -WM_EUNSUPPORTED when there are no buses at all. */
int hw_bus_find(const HwBusKind* kind, const char* name, uint32_t length, HwBus** out_bus)
{
    uint8_t any = 0U;
    uint32_t index = 0U;

    for (index = 0U; index < kind->max; ++index)
    {
        HwBus* bus = kind->buses[index];
        any |= bus != NULL;
        if (bus != NULL && bus->name_length == length && memcmp(bus->name, name, length) == 0)
        {
            *out_bus = bus;
            return 0;
        }
    }
    return any ? -WM_ENOTFOUND : -WM_EUNSUPPORTED;
}

static HwBusDevice* hw_bus_slot(const HwBusKind* kind, uint32_t index)
{
    return (HwBusDevice*)(void*)(kind->devices + index * kind->device_size);
}

/* Device id of a kind (1-based), NULL when no program holds it. */
HwBusDevice* hw_bus_device(const HwBusKind* kind, uint32_t id)
{
    HwBusDevice* device = id >= 1U && id <= kind->device_max ? hw_bus_slot(kind, id - 1U) : NULL;
    return device != NULL && device->owner != 0U ? device : NULL;
}

static HwBus* hw_bus_by_number(uint32_t kind, uint32_t number)
{
    const HwBusKind* known = kind < sizeof(g_bus_registry.kinds) / sizeof(g_bus_registry.kinds[0]) ? g_bus_registry.kinds[kind] : NULL;
    uint32_t index = 0U;

    for (index = 0U; known != NULL && index < known->max; ++index)
    {
        if (known->buses[index] != NULL && known->buses[index]->bus == number)
        {
            return known->buses[index];
        }
    }
    return NULL;
}

void hw_bus_trace_set(HwBusTraceFunction function, void* context)
{
    g_bus_registry.trace = function;
    g_bus_registry.trace_context = function != NULL ? context : NULL;
}

static int hw_bus_tracer_attach(WmEngine* engine, const WmPart* part)
{
    (void)engine;
    const HwBusTracer* tracer = (const HwBusTracer*)part;
    hw_bus_trace_set(tracer->function, tracer->context);
    return 0;
}

static int hw_bus_tracer_detach(WmEngine* engine, const WmPart* part)
{
    (void)engine;
    const HwBusTracer* tracer = (const HwBusTracer*)part;
    if (g_bus_registry.trace == tracer->function && g_bus_registry.trace_context == tracer->context)
    {
        hw_bus_trace_set(NULL, NULL);
    }
    return 0;
}

const WmPartKind hw_bus_tracer = {.name = "bus tracer", .attach = hw_bus_tracer_attach, .detach = hw_bus_tracer_detach,
                                  .default_engine = 1};

int hw_bus_call_port(const HwBus* bus, const WmObject* port, uint32_t* args, uint32_t ops_at)
{
    uint32_t index = 0U;

    for (index = 0U; g_bus_registry.lay_out != NULL && index < HW_BUS_ONEWIRE; ++index)
    {
        if (g_bus_registry.wasm_ports[index] == port)
        {
            return g_bus_registry.lay_out(bus, port, args, ops_at);
        }
    }
    wm_args_set_pointer(args + ops_at, bus->ops);
    args[ops_at + WM_POINTER_CELLS] = bus->count * bus->kind->op_size;
    return (int)wm_object_call(port, 0U, args);
}

/* Bytes an op points at, as a .wasm port gets them: where its record holds their offset, and whether it writes them. */
typedef struct HwBusData
{
    uint8_t* bytes;
    uint32_t length;
    uint8_t at;
    uint8_t out;
} HwBusData;

/*
 * An op of a bus of kind as a .wasm port's record says it: its length, and the bytes it points at (none, one or
 * two: SPI's write and read); how many. The records are the programs' (i2c.c, spi.c, onewire.c read them).
 */
static uint32_t hw_bus_op_data(uint8_t kind, const void* at, uint32_t* length, HwBusData data[2])
{
    if (kind == HW_BUS_SPI)
    {
        const HwSpiOp* op = (const HwSpiOp*)at;
        uint32_t count = 0U;
        *length = op->length;
        if (op->kind == HW_SPI_WRITE || op->kind == HW_SPI_TRANSFER)
        {
            data[count++] = (HwBusData){(uint8_t*)(uintptr_t)op->write, op->length, 4U, 0U};
        }
        if (op->kind == HW_SPI_READ || op->kind == HW_SPI_TRANSFER)
        {
            data[count++] = (HwBusData){op->read, op->length, 8U, 1U};
        }
        return count;
    }
    if (kind == HW_BUS_I2C)
    {
        const HwI2cOp* op = (const HwI2cOp*)at;
        *length = op->length;
        data[0] = (HwBusData){op->data, op->length, 4U, op->kind == HW_I2C_READ};
        return 1U;
    }
    {
        /* 1-Wire: whole bytes for the bit ops, none for a pull-up or a reset. */
        const HwOneWireOp* op = (const HwOneWireOp*)at;
        uint32_t bytes = op->kind == HW_ONEWIRE_WRITE || op->kind == HW_ONEWIRE_READ ? op->length
                         : op->kind == HW_ONEWIRE_WRITE_BITS || op->kind == HW_ONEWIRE_READ_BITS ? (op->length + 7U) / 8U
                                                                                                 : 0U;
        *length = op->length;
        data[0] = (HwBusData){op->data, bytes, 4U, op->kind == HW_ONEWIRE_READ || op->kind == HW_ONEWIRE_READ_BITS};
        return bytes > 0U ? 1U : 0U;
    }
}

static void hw_bus_put32(uint8_t* at, uint32_t value)
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
    at[2] = (uint8_t)(value >> 16);
    at[3] = (uint8_t)(value >> 24);
}

/*
 * A .wasm port's transaction: the ops as records, as programs write them, each address the offset of its bytes
 * in one buffer after the records (a read's bytes zeros); the call; what the port wrote copied back.
 */
static int hw_bus_lay_out(const HwBus* bus, const WmObject* port, uint32_t* args, uint32_t ops_at)
{
    const HwBusKind* kind = bus->kind;
    uint32_t size = bus->count * kind->op_record;
    uint32_t at = size;
    uint32_t index = 0U;
    uint32_t item = 0U;
    uint32_t items = 0U;
    uint32_t length = 0U;
    uint8_t* buffer = NULL;
    HwBusData data[2];
    int status = 0;

    /* Its size: the records, then every op's bytes. */
    for (index = 0U; index < bus->count; ++index)
    {
        items = hw_bus_op_data(kind->kind, (const uint8_t*)bus->ops + index * kind->op_size, &length, data);
        for (item = 0U; item < items; ++item)
        {
            if (size + data[item].length < size)
            {
                return -WM_EINVAL;
            }
            size += data[item].length;
        }
    }
    if (size > 0U && (buffer = (uint8_t*)calloc(1U, size)) == NULL)
    {
        return -WM_ENOMEM;
    }
    for (index = 0U; index < bus->count; ++index)
    {
        const uint8_t* op = (const uint8_t*)bus->ops + index * kind->op_size;
        uint8_t* record = buffer + index * kind->op_record;
        items = hw_bus_op_data(kind->kind, op, &length, data);
        hw_bus_put32(record, op[0]);
        hw_bus_put32(record + kind->op_record - 4U, length);
        for (item = 0U; item < items; ++item)
        {
            hw_bus_put32(record + data[item].at, at);
            if (!data[item].out && data[item].length > 0U)
            {
                memcpy(buffer + at, data[item].bytes, data[item].length);
            }
            at += data[item].length;
        }
    }

    wm_args_set_pointer(args + ops_at, buffer);
    args[ops_at + WM_POINTER_CELLS] = size;
    status = (int)wm_object_call(port, 0U, args);
    /* Its buffers live only during the call: it cannot go on in the background. */
    if (status == -WM_EINPROGRESS)
    {
        status = -WM_EBUS;
    }

    for (index = 0U, at = bus->count * kind->op_record; index < bus->count; ++index)
    {
        items = hw_bus_op_data(kind->kind, (const uint8_t*)bus->ops + index * kind->op_size, &length, data);
        for (item = 0U; item < items; ++item)
        {
            if (data[item].out && data[item].length > 0U)
            {
                memcpy(data[item].bytes, buffer + at, data[item].length);
            }
            at += data[item].length;
        }
    }
    free(buffer);
    return status;
}

/* The port's own kind attaches it (it becomes its bus's port); then its transactions are laid out. */
static int hw_bus_wasm_port_attach(WmEngine* engine, const WmPart* part)
{
    const WmObject* port = ((const HwBusWasmPort*)part)->port;
    uint32_t index = 0U;
    int status = 0;

    if (port == NULL || port->part->attach == NULL)
    {
        return hw_part_result(engine, -WM_EINVAL);
    }
    for (index = 0U; index < HW_BUS_ONEWIRE && g_bus_registry.wasm_ports[index] != NULL; ++index)
    {
    }
    if (index == HW_BUS_ONEWIRE)
    {
        return hw_part_result(engine, -WM_ELIMIT);
    }
    status = port->part->attach(engine, &port->part);
    if (status == 0)
    {
        g_bus_registry.wasm_ports[index] = port;
        g_bus_registry.lay_out = hw_bus_lay_out;
    }
    return status;
}

static int hw_bus_wasm_port_detach(WmEngine* engine, const WmPart* part)
{
    const WmObject* port = ((const HwBusWasmPort*)part)->port;
    uint32_t index = 0U;
    int status = port->part->detach != NULL ? port->part->detach(engine, &port->part) : 0;

    for (index = 0U; status == 0 && index < HW_BUS_ONEWIRE; ++index)
    {
        if (g_bus_registry.wasm_ports[index] == port)
        {
            g_bus_registry.wasm_ports[index] = NULL;
        }
    }
    return status;
}

const WmPartKind hw_bus_wasm_port = {.name = "bus port of a .wasm module", .attach = hw_bus_wasm_port_attach,
                                     .detach = hw_bus_wasm_port_detach, .default_engine = 1};

/* A finished transaction, to the trace. */
static void hw_bus_report(const HwBus* bus, int status)
{
    HwBusTrace trace;

    if (g_bus_registry.trace == NULL)
    {
        return;
    }
    trace.kind = bus->kind->kind;
    trace.bus = bus->bus;
    trace.device = bus->device;
    trace.task_id = bus->task_id;
    trace.frequency_hz = bus->transfer_hz;
    trace.ops = bus->ops;
    trace.count = bus->count;
    trace.status = status;
    g_bus_registry.trace(g_bus_registry.trace_context, &trace);
}

/* Hand a finished background transfer to its program: chip select up, trace, wake. */
static void hw_bus_deliver(HwBus* bus)
{
    int status = bus->result;

    bus->busy = 0U;
    if (bus->cs != 0U)
    {
        (void)hw_gpio_set(bus->cs, 1U);
    }
    (void)hw_host_kept_close(&bus->kept);
    hw_bus_report(bus, status);
    hw_host_transfer_wait_end(bus->task_id, status, 0U);
}

/*
 * Start a transaction on a bus: wait out another program's transfer, let
 * the port run it on the library's copy of the ops, and either finish here
 * or, when wait allows, leave the calling program waiting
 * (-WM_EINPROGRESS).
 */
int hw_bus_start(HwBus* bus, uint32_t device, uint32_t frequency_hz, uint32_t mode, uint32_t cs,
                      const void* ops, uint32_t count, uint8_t wait)
{
    int status = 0;

    if (bus->busy)
    {
        hw_bus_finish(bus);
    }
    /* A program's ops are read in place (hw_bus_call_transaction); a host's are copied. */
    if (count > 0U && ops != bus->ops)
    {
        memcpy(bus->ops, ops, count * bus->kind->op_size);
    }
    bus->task_id = hw_host_task_id();
    bus->device = device;
    bus->transfer_hz = frequency_hz;
    bus->mode = mode;
    bus->cs = cs;
    bus->count = count;
    (void)hw_isr_flag_take(&(bus->done));

    if (cs != 0U)
    {
        status = hw_gpio_set(cs, 0U);
    }
    if (status == 0)
    {
        status = bus->kind->run(bus);
    }
    if (status == -WM_EINPROGRESS)
    {
        bus->busy = 1U;
        if (wait && hw_host_transfer_wait_begin() == 0)
        {
            return -WM_EINPROGRESS;
        }
        /* Nobody to wait (a call from the host), or needed now: finish here. */
        hw_bus_finish(bus);
        return bus->result;
    }
    if (cs != 0U)
    {
        (void)hw_gpio_set(cs, 1U);
    }
    hw_bus_report(bus, status);
    return status;
}

/* Make the port end a background transfer now, then deliver it. */
void hw_bus_finish(HwBus* bus)
{
    if (!bus->busy)
    {
        return;
    }
    if (!hw_isr_flag_take(&(bus->done)))
    {
        bus->kind->finish(bus);
        /* A port that did not report even now has failed the transfer. */
        if (!hw_isr_flag_take(&(bus->done)))
        {
            bus->result = -WM_EBUS;
        }
    }
    hw_bus_deliver(bus);
}

void hw_bus_complete(uint32_t kind, uint32_t number, int status)
{
    HwBus* bus = hw_bus_by_number(kind, number);

    if (bus != NULL && bus->busy)
    {
        bus->result = status;
        hw_isr_flag_set(&(bus->done));
    }
}

uint8_t hw_bus_is_busy(uint32_t kind, uint32_t number)
{
    HwBus* bus = hw_bus_by_number(kind, number);
    return bus != NULL && bus->busy;
}

/* Transfers of a kind that ended in the background reach their programs. */
void hw_bus_poll(const HwBusKind* kind)
{
    uint32_t index = 0U;

    for (index = 0U; index < kind->max; ++index)
    {
        HwBus* bus = kind->buses[index];
        if (bus != NULL && bus->busy && hw_isr_flag_take(&(bus->done)))
        {
            hw_bus_deliver(bus);
        }
    }
}

/* End the transfers of a kind now: the task's, or with task_id 0 every one. */
static void hw_bus_finish_each(const HwBusKind* kind, uint32_t task_id)
{
    uint32_t index = 0U;

    for (index = 0U; index < kind->max; ++index)
    {
        HwBus* bus = kind->buses[index];
        if (bus != NULL && bus->busy && (task_id == 0U || bus->task_id == task_id))
        {
            hw_bus_finish(bus);
        }
    }
}

void hw_bus_finish_task(const HwBusKind* kind, uint32_t task_id)
{
    if (task_id != 0U)
    {
        hw_bus_finish_each(kind, task_id);
    }
}

/* Ports must be done with every buffer of a kind before the library lets go: then its buses go. */
void hw_bus_shutdown(const HwBusKind* kind)
{
    uint32_t index = 0U;

    hw_bus_finish_each(kind, 0U);
    hw_bus_trace_set(NULL, NULL);
    for (index = 0U; index < kind->max; ++index)
    {
        free(kind->buses[index]);
        kind->buses[index] = NULL;
    }
    g_bus_registry.kinds[kind->kind] = NULL;
}

/* ---------------------------------------------------------------------------
 * What programs call: a device opened as a handle, a transaction with the
 * program's buffers
 * ------------------------------------------------------------------------ */

/* A device a program opened (status, id) as its handle; the device closes again when no handle is left for it. */
int32_t hw_bus_handle(const HwBusKind* kind, int status, uint32_t id)
{
    int32_t handle = 0;

    if (status != 0)
    {
        return status == -WM_EINUSE ? -WR_EINUSE : hw_abi_error(status);
    }
    handle = hw_driver_handle_new(kind->driver, id);
    if (handle < 0)
    {
        kind->driver->close(id);
    }
    return handle;
}

/* Program memory for a data range of an op; length 0 needs no memory. */
int32_t hw_bus_guest_data(HwBusBuffers* buffers, uint32_t address, uint32_t length, uint8_t access,
                          uint8_t** out_data)
{
    HwGuestBuffer* buffer = &buffers->items[buffers->count];
    int status = 0;

    *out_data = NULL;
    if (length == 0U)
    {
        return 0;
    }
    status = hw_host_buffer_open(buffer, address, length, access);
    if (status != 0)
    {
        return HW_GUEST_BUFFER_ERROR(status);
    }
    ++buffers->count;
    *out_data = buffer->data;
    return 0;
}

static void hw_bus_buffers_drop(HwBusBuffers* buffers)
{
    while (buffers->count > 0U)
    {
        hw_host_buffer_drop(&buffers->items[--buffers->count]);
    }
}

/*
 * The transaction is over (status), or the port goes on in the background
 * (-WM_EINPROGRESS): then copies of the program's buffers wait in the
 * bus until the end writes them back.
 */
static void hw_bus_buffers_end(const HwBusKind* kind, HwBusBuffers* buffers, int status)
{
    uint32_t task_id = hw_host_task_id();
    uint32_t index = 0U;

    for (index = 0U; status == -WM_EINPROGRESS && index < kind->max; ++index)
    {
        HwBus* bus = kind->buses[index];
        if (bus != NULL && bus->busy && bus->task_id == task_id)
        {
            while (buffers->count > 0U)
            {
                hw_host_buffer_keep(&buffers->items[--buffers->count], &bus->kept);
            }
        }
    }
    while (buffers->count > 0U)
    {
        (void)hw_host_buffer_close(&buffers->items[--buffers->count]);
    }
}

/*
 * A program's transaction on its device: count op records read from its
 * memory straight into the bus's own copy of the ops (another program's
 * transfer on the bus ends first), then run. A port working in the
 * background leaves the program waiting; the end writes the result.
 */
int hw_bus_call_transaction(const HwBusKind* kind, int32_t handle, uint32_t ops_address, uint32_t count,
                                 int32_t* raw_return)
{
    HwBusBuffers buffers = { { { 0 } }, 0U };
    HwBusDevice* device = NULL;
    uint32_t id = 0U;
    uint32_t index = 0U;
    int status = 0;

    if (!hw_driver_handle_get(kind->driver, handle, &id) || (device = hw_bus_device(kind, id)) == NULL)
    {
        *raw_return = -WR_EBADH;
        return 0;
    }
    if (count > HW_BUS_MAX_OPS)
    {
        *raw_return = -WR_ELIMIT;
        return 0;
    }
    if (count > 0U && hw_host_guest_check(ops_address, count * kind->op_record) != 0)
    {
        *raw_return = -WR_EFAULT;
        return 0;
    }
    hw_bus_finish(device->bus);
    for (index = 0U; index < count; ++index)
    {
        uint8_t record[16];
        int32_t result = 0;

        (void)hw_host_guest_read(ops_address + index * kind->op_record, record, kind->op_record);
        result = kind->read_op(record, &buffers, (uint8_t*)device->bus->ops + index * kind->op_size);
        if (result < 0)
        {
            hw_bus_buffers_drop(&buffers);
            *raw_return = result;
            return 0;
        }
    }
    if (hw_host_guest_begin((uint32_t*)raw_return) != 0)
    {
        hw_bus_buffers_drop(&buffers);
        *raw_return = -WR_EFAULT;
        return 0;
    }
    status = kind->transaction(id, device->bus->ops, count);
    hw_bus_buffers_end(kind, &buffers, status);
    *raw_return = hw_abi_error(status);
    return hw_host_guest_end();
}

/* ---------------------------------------------------------------------------
 * Saving the whole system: the devices tasks hold on the buses, each in
 * its slot, on its bus by name. Buses keep nothing between transfers, so
 * nothing else is set up again; a transfer on its way waits for the next
 * slice.
 * ------------------------------------------------------------------------ */

#if HW_HAS_SYSTEM
/* Each device a task holds: its id, its task, its bus by name, then its kind's fields. Not while a transfer is on its way. */
void hw_bus_save(HwSystemStream* stream, const HwBusKind* kind)
{
    uint32_t count = 0U;
    uint32_t index = 0U;

    for (index = 0U; index < kind->max; ++index)
    {
        if (kind->buses[index] != NULL && kind->buses[index]->busy)
        {
            HW_REFUSE(stream, TRANSFER_ON_ITS_WAY);
            return;
        }
    }
    for (index = 0U; index < kind->device_max; ++index)
    {
        count += hw_bus_slot(kind, index)->owner != 0U ? 1U : 0U;
    }
    hw_host_system_put32(stream, count);
    for (index = 0U; index < kind->device_max; ++index)
    {
        const HwBusDevice* device = hw_bus_slot(kind, index);
        if (device->owner != 0U)
        {
            hw_host_system_put32(stream, index + 1U);
            hw_host_system_put32(stream, device->owner);
            hw_host_system_put_bytes(stream, device->bus->name, device->bus->name_length);
            kind->save_device(stream, device);
        }
    }
}

/* The devices back in their slots, each on its bus by name; one whose bus or port is gone is gone too. */
void hw_bus_restore(HwSystemStream* stream, const HwBusKind* kind)
{
    uint32_t count = hw_host_system_get_max(stream, kind->device_max);
    uint32_t read = 0U;

    for (read = 0U; read < count && hw_host_system_ok(stream); ++read)
    {
        uint32_t id = hw_host_system_get_max(stream, kind->device_max);
        uint32_t owner = hw_host_system_get32(stream);
        char name[HW_BUS_NAME_MAX];
        uint32_t length = hw_host_system_get_bytes(stream, name, sizeof(name));
        HwBus* bus = NULL;
        HwBusDevice* device = id != 0U ? hw_bus_slot(kind, id - 1U) : NULL;
        uint32_t gone = 0U;

        if (!hw_host_system_ok(stream))
        {
            return;
        }
        if (device == NULL || owner == 0U || device->owner != 0U)
        {
            hw_host_system_fail(stream, -WM_EINVAL);
            return;
        }
        if (hw_bus_find(kind, name, length, &bus) != 0)
        {
            bus = NULL;
        }
        if (!kind->restore_device(stream, device, bus, &gone) || !hw_host_system_ok(stream))
        {
            memset(device, 0, kind->device_size);
            if (!hw_host_system_ok(stream))
            {
                return;
            }
            hw_host_system_device(stream, kind->driver, id, 0U, gone);
            continue;
        }
        device->bus = bus;
        device->owner = owner;
        hw_host_system_device(stream, kind->driver, id, id, 0U);
    }
}
#endif
