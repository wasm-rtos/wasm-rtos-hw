/*
 * 1-Wire: devices by ROM code (or a whole bus) on the buses the platform
 * adds, transactions behind the library's reset and match ROM, the search
 * for the ROM codes on a bus, and the onewire interface programs import.
 * What all buses share is in bus.c.
 */

#include "hw_internal.h"

#include <stddef.h>
#include <string.h>

#define HW_ONEWIRE_MATCH_ROM 0x55U
#define HW_ONEWIRE_SEARCH_ROM 0xF0U
#define HW_ONEWIRE_ALARM_SEARCH 0xECU

typedef struct HwOneWireDevice
{
    HwBusDevice on;
    /* HW_ONEWIRE_WHOLE_BUS: the program holds the bus. */
    uint64_t rom;
} HwOneWireDevice;

/* No port: every function NULL, as a port cleared to zeros was. */
static const HwOneWirePort hw_onewire_no_port;

static struct
{
    HwBus* buses[HW_ONEWIRE_MAX_BUSES];
    HwOneWireDevice devices[HW_ONEWIRE_MAX_DEVICES];
} g_onewire;
/* The port listed (it stays while attached), or the empty one: never NULL. A variable of its own, so the
 * state above stays zeros (.bss) and only this pointer has an initial value. */
static const HwOneWirePort* g_onewire_port = &hw_onewire_no_port;

/* A bus with room for a transfer's ops: the library's RESET and match ROM come first. */
typedef struct HwOneWireBusState
{
    HwBus bus;
    HwOneWireOp ops[HW_BUS_MAX_OPS + 2U];
    /* Match ROM and the code, which the port reads during the transfer. */
    uint8_t select[9];
    /* A strong pull-up was left on (POWER 0 last). */
    uint8_t powered;
} HwOneWireBusState;

extern const HwBusKind hw_onewire_kind;

uint8_t hw_onewire_crc8(const uint8_t* data, uint32_t length)
{
    uint8_t crc = 0U;
    uint32_t index = 0U;
    uint8_t bit = 0U;

    for (index = 0U; index < length; ++index)
    {
        crc ^= data[index];
        for (bit = 0U; bit < 8U; ++bit)
        {
            crc = (uint8_t)((crc & 1U) != 0U ? (crc >> 1) ^ 0x8CU : crc >> 1);
        }
    }
    return crc;
}

/* A ROM code as it goes over the wire: family code first. */
static void hw_onewire_rom_bytes(uint64_t rom, uint8_t bytes[8])
{
    uint32_t index = 0U;

    for (index = 0U; index < 8U; ++index)
    {
        bytes[index] = (uint8_t)(rom >> (index * 8U));
    }
}

HwStatus hw_onewire_port_set(const HwOneWirePort* port)
{
    if (port == NULL)
    {
        g_onewire_port = &hw_onewire_no_port;
        return HW_STATUS_OK;
    }
    if (port->transaction == NULL)
    {
        return HW_STATUS_INVALID_ARGUMENT;
    }
    g_onewire_port = port;
    return HW_STATUS_OK;
}

extern const HwDriver hw_onewire_driver;

HwStatus hw_onewire_add_bus(const char* name, uint32_t bus)
{
    /* The speed is the standard one; the field only matters to the other kinds. */
    HwStatus status = hw_bus_add(&hw_onewire_kind, name, bus, 0U);

    if (status != HW_STATUS_OK)
    {
        return status;
    }
    /* A platform with these devices gives programs the onewire interface. */
    if (hw_driver_add(&hw_onewire_driver) != HW_STATUS_OK)
    {
        return HW_STATUS_LIMIT_REACHED;
    }
    return HW_STATUS_OK;
}

uint32_t hw_onewire_get_owner(uint32_t bus, uint64_t rom)
{
    uint32_t index = 0U;

    for (index = 0U; index < HW_ONEWIRE_MAX_DEVICES; ++index)
    {
        const HwOneWireDevice* device = &g_onewire.devices[index];
        if (device->on.owner != 0U && device->on.bus->bus == bus && device->rom == rom)
        {
            return device->on.owner;
        }
    }
    return 0U;
}

/* The program holding the whole bus, 0 when none does. */
static uint32_t hw_onewire_holder(const HwBus* bus)
{
    return hw_onewire_get_owner(bus->bus, HW_ONEWIRE_WHOLE_BUS);
}

HwStatus hw_onewire_open(const char* bus_name, uint32_t length, uint64_t rom, uint32_t* out_id)
{
    HwBus* bus = NULL;
    HwOneWireDevice* slot = NULL;
    HwStatus status = HW_STATUS_OK;
    uint8_t bytes[8];
    uint32_t index = 0U;

    if (g_onewire_port == &hw_onewire_no_port)
    {
        return HW_STATUS_UNSUPPORTED;
    }
    status = hw_bus_find(&hw_onewire_kind, bus_name, length, &bus);
    if (status != HW_STATUS_OK)
    {
        return status;
    }
    hw_onewire_rom_bytes(rom, bytes);
    if (rom != HW_ONEWIRE_WHOLE_BUS && hw_onewire_crc8(bytes, 7U) != bytes[7])
    {
        return HW_STATUS_INVALID_ARGUMENT;
    }
    /* The whole bus excludes every device on it, and the other way round. */
    for (index = 0U; index < HW_ONEWIRE_MAX_DEVICES; ++index)
    {
        HwOneWireDevice* device = &g_onewire.devices[index];
        if (device->on.owner != 0U && device->on.bus == bus &&
            (device->rom == rom || device->rom == HW_ONEWIRE_WHOLE_BUS || rom == HW_ONEWIRE_WHOLE_BUS))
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
    slot->rom = rom;
    slot->on.owner = hw_host_task_id();
    *out_id = (uint32_t)(slot - g_onewire.devices + 1);
    return HW_STATUS_OK;
}

/* Ops on a bus, done when this returns (a search, a pull-up to end). */
static HwStatus hw_onewire_now(HwBus* bus, const HwOneWireOp* ops, uint32_t count)
{
    ((HwOneWireBusState*)bus)->powered = 0U;
    return hw_bus_start(bus, 0U, 0U, 0U, 0U, ops, count, 0U);
}

void hw_onewire_close(uint32_t id)
{
    HwOneWireDevice* device = (HwOneWireDevice*)hw_bus_device(&hw_onewire_kind, id);
    HwBus* bus = NULL;

    if (device == NULL)
    {
        return;
    }
    bus = device->on.bus;
    memset(device, 0, sizeof(*device));
    /* A pull-up the program left on ends with it. */
    if (((HwOneWireBusState*)bus)->powered && (g_onewire_port != &hw_onewire_no_port))
    {
        (void)hw_onewire_now(bus, NULL, 0U);
    }
}

HwStatus hw_onewire_transaction(uint32_t id, const HwOneWireOp* ops, uint32_t count)
{
    HwOneWireDevice* device = (HwOneWireDevice*)hw_bus_device(&hw_onewire_kind, id);
    HwOneWireOp all[HW_BUS_MAX_OPS + 2U];
    uint32_t first = 0U;
    uint32_t index = 0U;
    HwStatus status = HW_STATUS_OK;
    HwOneWireBusState* bus = NULL;

    if (device == NULL || count > HW_BUS_MAX_OPS)
    {
        return HW_STATUS_INVALID_ARGUMENT;
    }
    if (g_onewire_port == &hw_onewire_no_port)
    {
        return HW_STATUS_UNSUPPORTED;
    }
    for (index = 0U; index < count; ++index)
    {
        const HwOneWireOp* op = &ops[index];
        uint8_t after_write = index > 0U && (ops[index - 1U].kind == HW_ONEWIRE_WRITE ||
                                             ops[index - 1U].kind == HW_ONEWIRE_WRITE_BITS);
        if (op->kind < HW_ONEWIRE_WRITE || op->kind > HW_ONEWIRE_RESET ||
            /* A device's transaction starts with the library's reset and ROM command. */
            (op->kind == HW_ONEWIRE_RESET && device->rom != HW_ONEWIRE_WHOLE_BUS) ||
            (op->kind == HW_ONEWIRE_POWER &&
             (!after_write || op->length > HW_ONEWIRE_MAX_POWER_MS || (op->length == 0U && index + 1U != count))))
        {
            return HW_STATUS_INVALID_ARGUMENT;
        }
    }

    bus = (HwOneWireBusState*)device->on.bus;
    /* select is the port's until a background transfer ends. */
    if (bus->bus.busy)
    {
        hw_bus_finish(&bus->bus);
    }
    if (device->rom != HW_ONEWIRE_WHOLE_BUS)
    {
        bus->select[0] = HW_ONEWIRE_MATCH_ROM;
        hw_onewire_rom_bytes(device->rom, bus->select + 1U);
        all[0].kind = HW_ONEWIRE_RESET;
        all[0].data = NULL;
        all[0].length = 0U;
        all[1].kind = HW_ONEWIRE_WRITE;
        all[1].data = bus->select;
        all[1].length = sizeof(bus->select);
        first = 2U;
    }
    if (count > 0U)
    {
        memcpy(all + first, ops, count * sizeof(HwOneWireOp));
    }
    bus->powered = count > 0U && ops[count - 1U].kind == HW_ONEWIRE_POWER && ops[count - 1U].length == 0U;
    status = hw_bus_start(&bus->bus, 0U, 0U, 0U, 0U, all, first + count, 1U);
    if (status != HW_STATUS_OK && status != HW_STATUS_PENDING)
    {
        bus->powered = 0U;
    }
    return status;
}

/* One step of a search: the bit, its complement and the direction taken. */
static HwStatus hw_onewire_triplet(HwBus* bus, uint8_t direction, uint8_t* out_bits)
{
    HwOneWireOp op;
    uint8_t bits = 0U;
    HwStatus status = HW_STATUS_OK;

    if (g_onewire_port->triplet != NULL)
    {
        return g_onewire_port->triplet(g_onewire_port->context, bus->bus, direction, out_bits);
    }
    op.kind = HW_ONEWIRE_READ_BITS;
    op.data = &bits;
    op.length = 2U;
    status = hw_onewire_now(bus, &op, 1U);
    if (status != HW_STATUS_OK)
    {
        return status;
    }
    bits &= 3U;
    /* Devices agree on the bit: follow it. Both bits 1: nobody answered, nothing to write. */
    if (bits == 1U || bits == 2U)
    {
        direction = bits & 1U;
    }
    if (bits != 3U)
    {
        op.kind = HW_ONEWIRE_WRITE_BITS;
        op.data = &direction;
        op.length = 1U;
        status = hw_onewire_now(bus, &op, 1U);
    }
    *out_bits = (uint8_t)(bits | (direction << 2));
    return status;
}

HwStatus hw_onewire_search(const char* bus_name, uint32_t length, HwOneWireSearch* state, uint32_t flags,
                           uint8_t* out_found)
{
    static const uint8_t commands[2] = { HW_ONEWIRE_SEARCH_ROM, HW_ONEWIRE_ALARM_SEARCH };
    HwBus* bus = NULL;
    HwOneWireOp ops[2];
    uint8_t rom[8];
    uint32_t holder = 0U;
    uint32_t bit = 0U;
    uint32_t last_zero = 0U;
    HwStatus status = HW_STATUS_OK;

    *out_found = 0U;
    if (g_onewire_port == &hw_onewire_no_port)
    {
        return HW_STATUS_UNSUPPORTED;
    }
    status = hw_bus_find(&hw_onewire_kind, bus_name, length, &bus);
    if (status != HW_STATUS_OK)
    {
        return status;
    }
    if ((flags & ~HW_ONEWIRE_SEARCH_ALARM) != 0U || state->discrepancy > 64U)
    {
        return HW_STATUS_INVALID_ARGUMENT;
    }
    /* A program holding the bus is in the middle of its own commands. */
    holder = hw_onewire_holder(bus);
    if (holder != 0U && holder != hw_host_task_id())
    {
        return HW_STATUS_BUSY;
    }
    if (state->done)
    {
        memset(state, 0, sizeof(*state));
        return HW_STATUS_OK;
    }

    ops[0].kind = HW_ONEWIRE_RESET;
    ops[0].data = NULL;
    ops[0].length = 0U;
    ops[1].kind = HW_ONEWIRE_WRITE;
    ops[1].data = (uint8_t*)&commands[(flags & HW_ONEWIRE_SEARCH_ALARM) != 0U ? 1 : 0];
    ops[1].length = 1U;
    status = hw_onewire_now(bus, ops, 2U);
    if (status == HW_STATUS_NACK)
    {
        /* No device on the bus. */
        memset(state, 0, sizeof(*state));
        return HW_STATUS_OK;
    }
    if (status != HW_STATUS_OK)
    {
        return status;
    }

    hw_onewire_rom_bytes(state->rom, rom);
    for (bit = 1U; bit <= 64U; ++bit)
    {
        uint8_t mask = (uint8_t)(1U << ((bit - 1U) % 8U));
        uint8_t* byte = &rom[(bit - 1U) / 8U];
        /* Up to the last branch, the way the last ROM went; at it, the other way; past it, 0 first. */
        uint8_t direction = bit < state->discrepancy ? (uint8_t)((*byte & mask) != 0U) : (uint8_t)(bit == state->discrepancy);
        uint8_t bits = 0U;

        status = hw_onewire_triplet(bus, direction, &bits);
        if (status != HW_STATUS_OK)
        {
            return status;
        }
        if ((bits & 3U) == 3U)
        {
            /* Every device fell silent: they left the bus. */
            memset(state, 0, sizeof(*state));
            return HW_STATUS_OK;
        }
        if ((bits & 3U) == 0U && (bits & 4U) == 0U)
        {
            last_zero = bit;
        }
        *byte = (uint8_t)((bits & 4U) != 0U ? *byte | mask : *byte & ~mask);
    }
    /* Noise on the line shows as a code that fails its CRC (or the family 0 no device has). */
    if (hw_onewire_crc8(rom, 7U) != rom[7] || rom[0] == 0U)
    {
        return HW_STATUS_BUS_ERROR;
    }
    state->rom = 0U;
    for (bit = 0U; bit < 8U; ++bit)
    {
        state->rom |= (uint64_t)rom[bit] << (bit * 8U);
    }
    state->discrepancy = last_zero;
    state->done = last_zero == 0U;
    *out_found = 1U;
    return HW_STATUS_OK;
}

void hw_onewire_shutdown(void)
{
    hw_bus_shutdown(&hw_onewire_kind);
    memset(&g_onewire, 0, sizeof(g_onewire));
    g_onewire_port = &hw_onewire_no_port;
}

/* ---- What bus.c asks of the kind ------------------------------------------- */

static HwStatus hw_onewire_run(HwBus* bus)
{
    return g_onewire_port->transaction(g_onewire_port->context, bus->bus, ((HwOneWireBusState*)bus)->ops, bus->count);
}

static void hw_onewire_finish(HwBus* bus)
{
    if (g_onewire_port->finish != NULL)
    {
        g_onewire_port->finish(g_onewire_port->context, bus->bus);
    }
}

/* An op of a program's transaction: 12 bytes, u32 kind, u32 data, u32 length (bits for the _BITS kinds, ms for POWER). */
static int32_t hw_onewire_read_op(const uint8_t* record, HwBusBuffers* buffers, void* out)
{
    HwOneWireOp* op = (HwOneWireOp*)out;
    uint32_t kind = HW_HOST_READ32(record);
    uint32_t length = HW_HOST_READ32(record + 8U);
    /* Bit ops use whole bytes, a pull-up and a reset none. */
    uint32_t bytes = kind == HW_ONEWIRE_WRITE || kind == HW_ONEWIRE_READ ? length
                     : kind == HW_ONEWIRE_WRITE_BITS || kind == HW_ONEWIRE_READ_BITS ? (length + 7U) / 8U
                                                                                     : 0U;

    if (kind < HW_ONEWIRE_WRITE || kind > HW_ONEWIRE_RESET ||
        ((kind == HW_ONEWIRE_WRITE_BITS || kind == HW_ONEWIRE_READ_BITS) && length > 0xFFFFFFF8U))
    {
        return -WR_EINVAL;
    }
    op->kind = (uint8_t)kind;
    op->length = length;
    return hw_bus_guest_data(buffers, HW_HOST_READ32(record + 4U), bytes,
                             kind == HW_ONEWIRE_WRITE || kind == HW_ONEWIRE_WRITE_BITS ? HW_GUEST_IN : HW_GUEST_OUT,
                             &op->data);
}

static HwStatus hw_onewire_run_ops(uint32_t id, const void* ops, uint32_t count)
{
    return hw_onewire_transaction(id, (const HwOneWireOp*)ops, count);
}

#if HW_HAS_SYSTEM
static void hw_onewire_save_device(HwSystemStream* stream, const HwBusDevice* device)
{
    hw_host_system_put64(stream, ((const HwOneWireDevice*)device)->rom);
}

/* A strong pull-up left on is off after the sleep: what it powered lost its power too. */
static uint8_t hw_onewire_restore_device(HwSystemStream* stream, HwBusDevice* device, const HwBus* bus,
                                         const char** gone)
{
    (void)gone;
    ((HwOneWireDevice*)device)->rom = hw_host_system_get64(stream);
    return bus != NULL && (g_onewire_port != &hw_onewire_no_port);
}
#endif

const HwBusKind hw_onewire_kind = {
    .kind = HW_BUS_ONEWIRE,
    .max = HW_ONEWIRE_MAX_BUSES,
    .device_max = HW_ONEWIRE_MAX_DEVICES,
    .op_record = 12U,
    .op_size = sizeof(HwOneWireOp),
    .bus_size = sizeof(HwOneWireBusState),
    .ops_offset = offsetof(HwOneWireBusState, ops),
    .device_size = sizeof(HwOneWireDevice),
    .buses = g_onewire.buses,
    .devices = (uint8_t*)g_onewire.devices,
    .driver = &hw_onewire_driver,
    .run = hw_onewire_run,
    .finish = hw_onewire_finish,
    .read_op = hw_onewire_read_op,
    .transaction = hw_onewire_run_ops,
#if HW_HAS_SYSTEM
    .save_device = hw_onewire_save_device,
    .restore_device = hw_onewire_restore_device,
#endif
};

/* ---- The onewire interface for programs ------------------------------------ */

static HW_HOST_FUNCTION(hw_onewire_call_open)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(uint32_t, bus_address);
    HW_HOST_ARG(uint32_t, bus_length);
    HW_HOST_ARG(uint64_t, rom);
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
    status = hw_onewire_open(bus, bus_length, rom, &id);
    HW_HOST_RETURN(hw_bus_handle(&hw_onewire_kind, status, id));
}

static HW_HOST_FUNCTION(hw_onewire_call_transaction)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(int32_t, handle);
    HW_HOST_ARG(uint32_t, ops_address);
    HW_HOST_ARG(uint32_t, count);
    HW_ABI_UNUSED();

    return hw_bus_call_transaction(&hw_onewire_kind, handle, ops_address, count, raw_return);
}

/* state: 16 bytes, u64 rom, u32 discrepancy, u32 done. 1 and the next ROM, or 0 when there are no more. */
static HW_HOST_FUNCTION(hw_onewire_call_search)
{
    HW_HOST_RETURNS(int32_t);
    HW_HOST_ARG(uint32_t, bus_address);
    HW_HOST_ARG(uint32_t, bus_length);
    HW_HOST_ARG(uint32_t, state_address);
    HW_HOST_ARG(uint32_t, flags);
    const char* bus = NULL;
    char bus_storage[HW_ABI_NAME_MAX];
    uint8_t memory[16];
    HwOneWireSearch state;
    uint8_t found = 0U;
    int32_t result = 0;
    HwStatus status = HW_STATUS_OK;
    HW_ABI_UNUSED();

    result = hw_abi_read_name(bus_address, bus_length, bus_storage, &bus);
    if (result < 0)
    {
        HW_HOST_RETURN(result);
    }
    if (bus == NULL)
    {
        HW_HOST_RETURN(-WR_EINVAL);
    }
    if (hw_host_guest_read(state_address, memory, sizeof(memory)) != HW_STATUS_OK)
    {
        HW_HOST_RETURN(-WR_EFAULT);
    }
    state.rom = HW_HOST_READ64(memory);
    state.discrepancy = HW_HOST_READ32(memory + 8U);
    state.done = HW_HOST_READ32(memory + 12U);
    status = hw_onewire_search(bus, bus_length, &state, flags, &found);
    if (status != HW_STATUS_OK)
    {
        HW_HOST_RETURN(status == HW_STATUS_BUSY ? -WR_EINUSE : hw_abi_error(status));
    }
    HW_HOST_WRITE64(memory, state.rom);
    HW_HOST_WRITE32(memory + 8U, state.discrepancy);
    HW_HOST_WRITE32(memory + 12U, state.done);
    (void)hw_host_guest_write(state_address, memory, sizeof(memory));
    HW_HOST_RETURN((int32_t)found);
}

static void hw_onewire_poll(void)
{
    hw_bus_poll(&hw_onewire_kind);
}

static void hw_onewire_finish_task(uint32_t task_id)
{
    hw_bus_finish_task(&hw_onewire_kind, task_id);
}

#if HW_HAS_SYSTEM
static void hw_onewire_save(HwSystemStream* stream)
{
    hw_bus_save(stream, &hw_onewire_kind);
}

static void hw_onewire_restore(HwSystemStream* stream)
{
    hw_bus_restore(stream, &hw_onewire_kind);
}
#endif

static const HwDriverCall hw_onewire_calls[] =
{
    { "open", "i(iiIi)", hw_onewire_call_open, 6U },
    { "transaction", "i(iii)", hw_onewire_call_transaction, 6U },
    { "search", "i(iiii)", hw_onewire_call_search, 6U },
};

const HwDriver hw_onewire_driver =
{
    .interface = "onewire",
    .calls = hw_onewire_calls,
    .call_count = (uint32_t)(sizeof(hw_onewire_calls) / sizeof(hw_onewire_calls[0])),
    .close = hw_onewire_close,
    .poll = hw_onewire_poll,
    .finish_task = hw_onewire_finish_task,
    .shutdown = hw_onewire_shutdown,
#if HW_HAS_SYSTEM
    .save = hw_onewire_save,
    .restore = hw_onewire_restore,
#endif
};

/* ---- As parts (wm.h, WmPart) ------------------------------------------------------------------------------- */

static WmResult hw_onewire_port_attach(const WmPart* part)
{
    return hw_part_result(hw_onewire_port_set((const HwOneWirePort*)part));
}

static WmResult hw_onewire_port_detach(const WmPart* part)
{
    (void)part;
    return hw_part_result(hw_onewire_port_set(NULL));
}

static WmResult hw_onewire_bus_part_attach(const WmPart* part)
{
    const HwOneWireBus* p = (const HwOneWireBus*)part;
    return hw_part_result(hw_onewire_add_bus(p->name, p->bus));
}

const WmPartKind hw_onewire_port = {"1-wire port", hw_onewire_port_attach, hw_onewire_port_detach};
const WmPartKind hw_onewire_bus = {"1-wire bus", hw_onewire_bus_part_attach, NULL};
