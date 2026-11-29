// CPLD-HDD-0001. Exercise the real IOMEM FSM, SPI scheduler, Verilated IOU
// mailbox and disposable file-backed media; never use the production image.
#include "harddrive_controller.h"
#include "iomem_controller.h"
#include "keyboard_controller.h"
#include "memory_controller.h"
#include "onboard_transport.h"
#include "rtl_model.h"
#include "spi_controller.h"
#include "filesys_drv.h"

extern "C" {
#include "disc_drive.h"
#include "timer.h"
bool_t input_drv_keyboard_has_data(void);
uint8_t input_drv_keyboard_read(void);
uint32_t nibblize_track(uint8_t *input, uint8_t *output,
                        uint8_t sector_order, uint32_t track);
}

#include <cstdio>
#include <cstring>
#include <algorithm>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
static std::vector<uint8_t> keyboard_fixture;
static size_t keyboard_fixture_read_index;
static unsigned keyboard_fixture_read_count;

bool_t input_drv_keyboard_has_data(void)
{
    return keyboard_fixture_read_index < keyboard_fixture.size() ? TRUE : FALSE;
}

uint8_t input_drv_keyboard_read(void)
{
    if (keyboard_fixture_read_index >= keyboard_fixture.size()) return 0;
    ++keyboard_fixture_read_count;
    return keyboard_fixture[keyboard_fixture_read_index++];
}

void timer_Start(timer_data_t *timer, uint32_t period)
{
    (void)timer;
    (void)period;
}

void timer_Stop(timer_data_t *timer)
{
    (void)timer;
}

bool_t timer_Check(timer_data_t *timer)
{
    (void)timer;
    return FALSE;
}
}

static unsigned checks;
static unsigned failures;
static bool keyboard_controller_scheduled;
static unsigned scheduler_bus_cycles;
static bool reap_fixture_spi_completions;
static uint8_t fixture_spi_ids[7];
static bool fixture_spi_id_pending[7];

static void check(bool condition, const char *message)
{
    ++checks;
    if (!condition) {
        ++failures;
        std::printf("FAIL: %s\n", message);
    }
}

static void reap_saturated_spi_fixture(void)
{
    spi_data_t response;
    for (unsigned i = 0; i < 7; ++i) {
        if (fixture_spi_id_pending[i] &&
            spi_controller_check_complete(fixture_spi_ids[i], &response)) {
            fixture_spi_id_pending[i] = false;
        }
    }
}

static uint8_t service_access(cpld_data_t &cpld, uint16_t address,
                              bool read = true, uint8_t byte = 0,
                              bool process_iomem = true)
{
    spi_controller_process(&cpld);
    if (process_iomem) iomem_controller_process();
    rtl_model_iterate(address, read, byte, &cpld.MMU, &cpld.IOU);
    const uint8_t result = memory_controller_access(&cpld, address, read, byte);

    // app_emulator services the keyboard once after each board_execute(),
    // which advances five CPU bus cycles. Preserve that cooperative cadence.
    if (keyboard_controller_scheduled && ++scheduler_bus_cycles == 5) {
        scheduler_bus_cycles = 0;
        keyboard_controller_process();
        if (reap_fixture_spi_completions) reap_saturated_spi_fixture();
    }
    return result;
}

static bool mailbox_send(cpld_data_t &cpld, uint8_t byte)
{
    for (unsigned cycle = 0; cycle < 100000; ++cycle) {
        if ((service_access(cpld, 0xC0F1) & 0x80u) == 0) break;
        if (cycle == 99999) return false;
    }

    service_access(cpld, 0xC0F1, false, byte);
    for (unsigned cycle = 0; cycle < 100000; ++cycle) {
        if ((service_access(cpld, 0xC0F1) & 0x80u) == 0) return true;
    }
    return false;
}

static bool mailbox_receive(cpld_data_t &cpld, uint8_t *byte)
{
    if (byte == nullptr) return false;
    for (unsigned cycle = 0; cycle < 100000; ++cycle) {
        if ((service_access(cpld, 0xC0F3) & 0x80u) != 0) {
            *byte = service_access(cpld, 0xC0F2);
            return true;
        }
    }
    return false;
}

static bool begin_command(cpld_data_t &cpld, uint8_t opcode, uint8_t expected_ack = 0x60)
{
    uint8_t ack = 0;
    return mailbox_send(cpld, opcode) && mailbox_receive(cpld, &ack) && ack == expected_ack;
}

struct Reply {
    uint8_t status = 0xFF;
    std::vector<uint8_t> payload;
    bool received = false;
};

static Reply receive_reply(cpld_data_t &cpld)
{
    Reply reply;
    uint8_t high = 0;
    uint8_t low = 0;
    if (!mailbox_receive(cpld, &reply.status) ||
        !mailbox_receive(cpld, &high) ||
        !mailbox_receive(cpld, &low)) {
        return reply;
    }
    const uint16_t size = (static_cast<uint16_t>(high) << 8) | low;
    reply.payload.resize(size);
    for (uint16_t i = 0; i < size; ++i) {
        if (!mailbox_receive(cpld, &reply.payload[i])) return reply;
    }
    reply.received = true;
    return reply;
}

static Reply get_status(cpld_data_t &cpld, uint8_t unit)
{
    if (!begin_command(cpld, 0x40) || !mailbox_send(cpld, unit)) return {};
    return receive_reply(cpld);
}

static Reply read_block(cpld_data_t &cpld, uint8_t unit, uint16_t block)
{
    if (!begin_command(cpld, 0x41) || !mailbox_send(cpld, unit) ||
        !mailbox_send(cpld, static_cast<uint8_t>(block)) ||
        !mailbox_send(cpld, static_cast<uint8_t>(block >> 8))) return {};
    return receive_reply(cpld);
}

static Reply write_block(cpld_data_t &cpld, uint8_t unit, uint16_t block,
                         const std::vector<uint8_t> &data)
{
    if (data.size() != 512 || !begin_command(cpld, 0x42) ||
        !mailbox_send(cpld, unit) ||
        !mailbox_send(cpld, static_cast<uint8_t>(block)) ||
        !mailbox_send(cpld, static_cast<uint8_t>(block >> 8))) return {};
    for (uint8_t byte : data) {
        if (!mailbox_send(cpld, byte)) return {};
    }
    return receive_reply(cpld);
}

static std::string image_path(const std::string &root)
{
    return root + "/harddrive/hdd_01.bin";
}

static bool write_file(const std::string &path, const std::vector<uint8_t> &bytes)
{
    FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) return false;
    const size_t count = std::fwrite(bytes.data(), 1, bytes.size(), file);
    const bool close_ok = std::fclose(file) == 0;
    const bool ok = count == bytes.size() && close_ok;
    return ok;
}

static bool read_file(const std::string &path, std::vector<uint8_t> *bytes)
{
    FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) return false;
    if (std::fseek(file, 0, SEEK_END) != 0) {
        std::fclose(file);
        return false;
    }
    const long length = std::ftell(file);
    if (length < 0 || std::fseek(file, 0, SEEK_SET) != 0) {
        std::fclose(file);
        return false;
    }
    bytes->resize(static_cast<size_t>(length));
    const size_t count = std::fread(bytes->data(), 1, bytes->size(), file);
    const bool read_ok = count == bytes->size() && !std::ferror(file);
    const bool close_ok = std::fclose(file) == 0;
    const bool ok = read_ok && close_ok;
    return ok;
}

static std::vector<uint8_t> make_fixture(void)
{
    std::vector<uint8_t> image(3u * 512u);
    for (unsigned i = 0; i < 512; ++i) {
        image[i] = static_cast<uint8_t>(i);
        image[512u + i] = 0xA5;
        image[1024u + i] = static_cast<uint8_t>(0x80u | (i & 0x7Fu));
    }
    return image;
}

static void test_legacy_filesystem_access(const std::string &root)
{
    const char *handler = "legacy-semantics.bin";
    const std::string path = root + "/" + handler;
    const std::vector<uint8_t> initial = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    const std::vector<uint8_t> overwrite = {0xA1, 0xB2};
    const std::vector<uint8_t> appended = {0xC3, 0xD4};
    std::vector<uint8_t> actual;

    check(filesys_drv_image_access(handler, Disc_Mode_Write, 0,
                                   const_cast<uint8_t *>(initial.data()),
                                   initial.size()) == initial.size(),
          "legacy file API creates a missing output image");
    check(filesys_drv_image_access(handler, Disc_Mode_Size, 0, nullptr, 0) == initial.size(),
          "legacy file API reports size through the shared internal accessor");
    check(filesys_drv_image_access(handler, Disc_Mode_Read, 0,
                                   actual.data(), 0) == 0,
          "legacy file API rejects an invalid zero-length read");

    actual.resize(initial.size());
    check(filesys_drv_image_access(handler, Disc_Mode_Read, 0,
                                   actual.data(), actual.size()) == initial.size() &&
          actual == initial,
          "legacy file API reads the bytes it created");
    check(filesys_drv_image_access(handler, Disc_Mode_Write, 2,
                                   const_cast<uint8_t *>(overwrite.data()),
                                   overwrite.size()) == overwrite.size(),
          "legacy random-access write updates an existing image");
    actual.resize(initial.size());
    check(filesys_drv_image_access(handler, Disc_Mode_Read, 0,
                                   actual.data(), actual.size()) == initial.size() &&
          actual == std::vector<uint8_t>({0x01, 0x02, 0xA1, 0xB2, 0x05, 0x06}),
          "legacy overwrite preserves the existing file length and untouched bytes");
    check(filesys_drv_image_access(handler, Disc_Mode_Append, 0,
                                   const_cast<uint8_t *>(appended.data()),
                                   appended.size()) == appended.size(),
          "legacy append mode writes at end regardless of requested position");
    actual.resize(initial.size() + appended.size());
    check(filesys_drv_image_access(handler, Disc_Mode_Read, 0,
                                   actual.data(), actual.size()) == actual.size() &&
          actual[6] == appended[0] && actual[7] == appended[1],
          "legacy append preserves prior bytes and extends the file");

    const uint8_t partial_write[] = {0xEE, 0xDD, 0xCC};
    filesys_drv_test_limit_next_write(1);
    check(filesys_drv_image_access(handler, Disc_Mode_Write, 1,
                                   const_cast<uint8_t *>(partial_write),
                                   sizeof(partial_write)) == 1,
          "legacy byte-count API preserves its partial-write return behavior");
    check(read_file(path, &actual) && actual.size() == 8 &&
          actual[0] == 0x01 && actual[1] == 0xEE && actual[2] == 0xA1 &&
          actual[3] == 0xB2 && actual[6] == 0xC3 && actual[7] == 0xD4,
          "legacy partial write changes only the transferred prefix");

    check(filesys_drv_image_access(handler, Disc_Mode_Remove, 0, nullptr, 0) == 0 &&
          access(path.c_str(), F_OK) != 0,
          "legacy remove mode deletes a disposable file");

    uint8_t strict_write[512] = {};
    uint32_t transferred = 0;
    check(filesys_drv_image_access_checked("strict-missing.bin", Disc_Mode_Write,
                                           0, strict_write, sizeof(strict_write),
                                           &transferred) == FILESYS_DRV_NOT_FOUND &&
          access((root + "/strict-missing.bin").c_str(), F_OK) != 0,
          "strict checked write reports missing media without creating it");
}

static void test_floppy_filesystem_regression(const std::string &root)
{
    const std::string directory = root + "/discs";
    const std::string path = directory + "/solo-flight.dsk";
    std::vector<uint8_t> source_track(4096);
    std::vector<uint8_t> expected(8192);

    if (mkdir(directory.c_str(), 0755) != 0 && access(directory.c_str(), F_OK) != 0) {
        check(false, "create disposable directory for the existing floppy caller");
        return;
    }
    for (unsigned i = 0; i < source_track.size(); ++i) {
        source_track[i] = static_cast<uint8_t>((i * 37u + 11u) & 0xFFu);
    }
    check(write_file(path, source_track), "create disposable floppy track image");

    disc_drive_init();
    (void)disc_io_access(0x0A, 0, FALSE); // Select drive 1.
    (void)disc_io_access(0x0E, 0, FALSE); // Read mode.
    const uint32_t expected_size = nibblize_track(source_track.data(), expected.data(),
                                                   Sector_Order_DSK, 0);
    check(expected_size > 0 && expected_size <= expected.size(),
          "existing floppy encoder produces a bounded expected track");
    if (expected_size == 0 || expected_size > expected.size()) return;

    bool bytes_match = true;
    for (uint32_t i = 0; i < expected_size; ++i) {
        if (disc_io_access(0x0C, 0, FALSE) != expected[i]) {
            bytes_match = false;
            break;
        }
    }
    check(bytes_match,
          "slot-6 floppy read path loads and nibblizes the disposable image through the legacy file API");
}

static void test_spi_queue(cpld_data_t &cpld)
{
    uint8_t ids[8] = {};
    spi_data_t response;

    spi_controller_init();
    for (uint8_t i = 0; i < 7; ++i) {
        check(spi_controller_data_start(SPI_REGISTER_NONE, i, &ids[i]),
              "SPI queue accepts each record up to its bounded capacity");
    }
    check(!spi_controller_data_start(SPI_REGISTER_NONE, 0xEE, &ids[7]),
          "SPI queue reports full without overwriting an outstanding request");

    for (unsigned cycle = 0; cycle < 3000; ++cycle) {
        service_access(cpld, 0x0200, true, 0, false);
    }
    for (uint8_t i = 0; i < 7; ++i) {
        check(spi_controller_check_complete(ids[i], &response),
              "SPI queue preserves every response while the RX queue is full");
    }

    spi_controller_init();
    uint8_t retained_id = 0;
    check(spi_controller_data_start(SPI_REGISTER_NONE, 0, &retained_id),
          "SPI queue allocates first identifier for wrap test");
    for (unsigned cycle = 0; cycle < 1000; ++cycle) {
        service_access(cpld, 0x0200, true, 0, false);
    }
    // Leave the completed first response unconsumed while later IDs advance.

    bool wrap_ok = true;
    for (unsigned i = 0; i < 255; ++i) {
        uint8_t id = 0;
        if (!spi_controller_data_start(SPI_REGISTER_NONE, static_cast<uint8_t>(i), &id) ||
            id == retained_id) {
            wrap_ok = false;
            break;
        }
        bool completed = false;
        for (unsigned cycle = 0; cycle < 1000; ++cycle) {
            service_access(cpld, 0x0200, true, 0, false);
            if (spi_controller_check_complete(id, &response)) {
                completed = true;
                break;
            }
        }
        if (!completed) {
            wrap_ok = false;
            break;
        }
    }
    uint8_t wrapped_id = 0;
    wrap_ok = wrap_ok && spi_controller_data_start(SPI_REGISTER_NONE, 0xFF, &wrapped_id) &&
              wrapped_id != retained_id;
    check(wrap_ok, "SPI ID wrap skips an identifier whose response remains unconsumed");
    if (wrap_ok) {
        for (unsigned cycle = 0; cycle < 1000; ++cycle) {
            service_access(cpld, 0x0200, true, 0, false);
            if (spi_controller_check_complete(wrapped_id, &response)) break;
        }
    }
    check(spi_controller_check_complete(retained_id, &response),
          "SPI queue later returns the retained response with its original ID");
}

static uint16_t dummy_reply_position;
static bool dummy_request_seen;

static uint16_t dummy_start(uint8_t opcode)
{
    (void)opcode;
    dummy_reply_position = 0;
    dummy_request_seen = false;
    return 1;
}

static void dummy_receive(uint8_t *request, uint16_t size)
{
    dummy_request_seen = request != nullptr && size == 1 && request[0] == 0x7F;
}

static bool_t dummy_transmit(uint8_t *next_byte)
{
    if (next_byte == nullptr || dummy_reply_position != 0) return FALSE;
    *next_byte = 0xA6;
    dummy_reply_position++;
    return TRUE;
}

static iomem_cmd_t opcode_only_command = {
    0x7F, dummy_start, dummy_receive, dummy_transmit, nullptr
};

static bool coordinated_emulator_restart(cpld_data_t &cpld)
{
    // This is the same co-simulation and controller initialization sequence
    // used by board_startup, factored through its production transport setup.
    memory_controller_init();
    rtl_model_reset();
    std::memset(&cpld, 0, sizeof(cpld));
    rtl_model_state_reset(&cpld);
    return onboard_transport_startup(&cpld) != FALSE;
}

static void test_real_keyboard_controller(cpld_data_t &cpld)
{
    bool all_fixture_responses_drained;

    check(coordinated_emulator_restart(cpld),
          "fresh production controller startup provides a clean queue for saturation testing");
    keyboard_fixture.clear();
    keyboard_fixture_read_index = 0;
    keyboard_fixture_read_count = 0;

    for (unsigned i = 0; i < 7; ++i) {
        fixture_spi_id_pending[i] = spi_controller_data_start(
            SPI_REGISTER_NONE, static_cast<uint8_t>(0x20u + i), &fixture_spi_ids[i]);
        check(fixture_spi_id_pending[i],
              "saturation fixture occupies each SPI outstanding slot");
    }

    keyboard_fixture.push_back(0x35);
    keyboard_controller_scheduled = true;
    scheduler_bus_cycles = 0;
    reap_fixture_spi_completions = false;
    for (unsigned cycle = 0; cycle < 10; ++cycle) service_access(cpld, 0x0200);
    check(keyboard_fixture_read_count == 1 && !input_drv_keyboard_has_data(),
          "real keyboard controller takes one deterministic key and retains it after queue-full retry");

    reap_fixture_spi_completions = true;
    check(begin_command(cpld, 0x40) && mailbox_send(cpld, 0),
          "IOMEM STATUS starts while the real keyboard controller is retrying under SPI backpressure");
    Reply reply = receive_reply(cpld);
    check(reply.received && reply.status == 0 && reply.payload.size() == 3 &&
          reply.payload[0] == 3 && reply.payload[1] == 0,
          "HDD STATUS progresses while the queued keyboard transaction is serviced");

    uint8_t keyboard_byte = 0;
    bool keyboard_seen = false;
    for (unsigned cycle = 0; cycle < 5000; ++cycle) {
        keyboard_byte = service_access(cpld, 0xC000);
        if ((keyboard_byte & 0x80u) != 0 && (keyboard_byte & 0x7Fu) == 0x35) {
            keyboard_seen = true;
            break;
        }
    }
    check(keyboard_seen,
          "actual keyboard state machine publishes the retained key to Apple C000");
    if (!keyboard_seen) std::printf("Keyboard diagnostic: last C000 read 0x%02x\n", keyboard_byte);

    service_access(cpld, 0xC010, false, 0);
    keyboard_byte = service_access(cpld, 0xC000);
    check((keyboard_byte & 0x80u) == 0,
          "Apple C010 strobe clears the first key's pending latch");

    keyboard_fixture.push_back(0x62);
    bool second_key_seen = false;
    for (unsigned cycle = 0; cycle < 5000; ++cycle) {
        keyboard_byte = service_access(cpld, 0xC000);
        if ((keyboard_byte & 0x80u) != 0 && (keyboard_byte & 0x7Fu) == 0x62) {
            second_key_seen = true;
            break;
        }
    }
    check(second_key_seen && keyboard_fixture_read_count == 2,
          "keyboard controller completes its own poll/ID sequence and accepts a subsequent key once");

    reply = get_status(cpld, 0);
    check(reply.received && reply.status == 0 && reply.payload.size() == 3,
          "HDD remains responsive while the subsequent keyboard key is pending");
    service_access(cpld, 0xC010, false, 0);
    for (unsigned cycle = 0; cycle < 1000; ++cycle) service_access(cpld, 0x0200);

    all_fixture_responses_drained = true;
    for (bool pending : fixture_spi_id_pending) all_fixture_responses_drained &= !pending;
    check(all_fixture_responses_drained && keyboard_fixture_read_count == 2,
          "queue contention drains every fixture response without dropping or duplicating keyboard input");

    keyboard_controller_scheduled = false;
    scheduler_bus_cycles = 0;
    reap_fixture_spi_completions = false;
}

static void test_harddrive_commands(cpld_data_t &cpld, const std::string &root)
{
    const std::string path = image_path(root);
    const std::vector<uint8_t> original_fixture = make_fixture();
    std::vector<uint8_t> current_fixture;
    iomem_cmd_t duplicate = {0x40, dummy_start, dummy_receive, dummy_transmit, nullptr};

    check(filesys_drv_test_set_root(root.c_str()), "storage test root selects the disposable fixture directory");
    test_legacy_filesystem_access(root);
    test_floppy_filesystem_regression(root);

    std::vector<uint8_t> production_copy;
    check(read_file(path, &production_copy) && production_copy.size() == 8u * 1024u * 1024u,
          "disposable copy retains the production image's 8 MiB raw geometry");
    Reply reply = get_status(cpld, 0);
    check(reply.received && reply.status == 0 && reply.payload.size() == 3 &&
          reply.payload[0] == 0x00 && reply.payload[1] == 0x40,
          "STATUS reports the copied production image as 16,384 blocks");
    reply = read_block(cpld, 0, 0);
    check(reply.received && reply.status == 0 && reply.payload.size() == 512 &&
          production_copy.size() == 8u * 1024u * 1024u &&
          std::equal(reply.payload.begin(), reply.payload.end(), production_copy.begin()),
          "block zero maps to byte offset zero in the disposable production image copy");
    reply = read_block(cpld, 0, 0x3FFF);
    check(reply.received && reply.status == 0 && reply.payload.size() == 512 &&
          production_copy.size() == 8u * 1024u * 1024u &&
          std::equal(reply.payload.begin(), reply.payload.end(), production_copy.end() - 512),
          "last production-image block maps to the final 512 bytes of its disposable copy");

    check(write_file(path, original_fixture), "create a three-block disposable media fixture");
    check(!iomem_register_command(nullptr), "IOMEM registry rejects a null descriptor");
    check(!iomem_register_command(&duplicate), "IOMEM registry rejects a duplicate opcode");
    check(iomem_register_command(&opcode_only_command), "IOMEM registry accepts a static-lifetime command descriptor");

    check(begin_command(cpld, 0x7F), "registered opcode receives the legacy command ACK");
    uint8_t echo = 0;
    check(mailbox_receive(cpld, &echo) && echo == 0xA6 && dummy_request_seen,
          "opcode-only command dispatches immediately without waiting for a parameter");
    test_real_keyboard_controller(cpld);

    reply = get_status(cpld, 0);
    check(reply.received && reply.status == 0 && reply.payload.size() == 3 &&
          reply.payload[0] == 3 && reply.payload[1] == 0 && reply.payload[2] == 1,
          "STATUS reports three little-endian blocks and writable capability");

    reply = get_status(cpld, 1);
    check(reply.received && reply.status == 1 && reply.payload.empty(),
          "STATUS rejects absent unit 1 with an empty error payload");

    reply = read_block(cpld, 0, 0);
    check(reply.received && reply.status == 0 && reply.payload ==
          std::vector<uint8_t>(original_fixture.begin(), original_fixture.begin() + 512),
          "READ_BLOCK returns exact first-sector bytes including 00 and FF");

    reply = read_block(cpld, 0, 2);
    check(reply.received && reply.status == 0 && reply.payload ==
          std::vector<uint8_t>(original_fixture.begin() + 1024, original_fixture.end()),
          "READ_BLOCK decodes little-endian block index and reads last valid block");

    reply = read_block(cpld, 0, 3);
    check(reply.received && reply.status == 2 && reply.payload.empty(),
          "READ_BLOCK rejects one-past-end before storage access");

    reply = read_block(cpld, 1, 0);
    check(reply.received && reply.status == 1 && reply.payload.empty(),
          "READ_BLOCK rejects absent unit 1");

    std::vector<uint8_t> new_block(512);
    for (unsigned i = 0; i < new_block.size(); ++i) new_block[i] = static_cast<uint8_t>(255u - i);
    reply = write_block(cpld, 0, 1, new_block);
    check(reply.received && reply.status == 0 && reply.payload.empty(),
          "WRITE_BLOCK reports success only after a checked 512-byte write");

    reply = read_block(cpld, 0, 1);
    check(reply.received && reply.status == 0 && reply.payload == new_block,
          "WRITE_BLOCK data reads back byte-for-byte");
    check(read_file(path, &current_fixture) && current_fixture.size() == 1536 &&
          std::equal(current_fixture.begin(), current_fixture.begin() + 512, original_fixture.begin()) &&
          std::equal(current_fixture.begin() + 1024, current_fixture.end(), original_fixture.begin() + 1024),
          "WRITE_BLOCK leaves adjacent sectors unchanged");

    const std::vector<uint8_t> short_write_block(512, 0x3C);
    filesys_drv_test_limit_next_write(64);
    reply = write_block(cpld, 0, 1, short_write_block);
    check(reply.received && reply.status == 3 && reply.payload.empty(),
          "short WRITE_BLOCK with data different from the existing sector returns failure");
    std::vector<uint8_t> after_short_write;
    check(read_file(path, &after_short_write) && after_short_write.size() == 1536 &&
          std::equal(after_short_write.begin(), after_short_write.begin() + 512, current_fixture.begin()) &&
          std::equal(after_short_write.begin() + 512, after_short_write.begin() + 576,
                     short_write_block.begin()) &&
          std::equal(after_short_write.begin() + 576, after_short_write.begin() + 1024,
                     current_fixture.begin() + 576) &&
          std::equal(after_short_write.begin() + 1024, after_short_write.end(), current_fixture.begin() + 1024),
          "short write error leaves exactly its transferred target prefix and preserves the rest and adjacent sectors");
    check(write_file(path, current_fixture), "restore disposable fixture after simulated short write");

    if (chmod(path.c_str(), 0444) != 0) {
        check(false, "make disposable fixture read-only");
    } else {
        reply = get_status(cpld, 0);
        check(reply.received && reply.status == 0 && reply.payload.size() == 3 &&
              reply.payload[2] == 0,
              "STATUS clears writable flag for a read-only image");
        reply = write_block(cpld, 0, 1, new_block);
        check(reply.received && reply.status == 4 && reply.payload.empty(),
              "WRITE_BLOCK returns write-protected without changing read-only media");
        chmod(path.c_str(), 0644);
    }

    filesys_drv_test_limit_next_read(64);
    reply = read_block(cpld, 0, 0);
    check(reply.received && reply.status == 3 && reply.payload.empty(),
          "short storage read becomes an I/O error with no partial success payload");

    check(write_file(path, std::vector<uint8_t>(1535, 0x12)), "create invalid-geometry fixture");
    reply = get_status(cpld, 0);
    check(reply.received && reply.status == 3 && reply.payload.empty(),
          "STATUS rejects non-sector-aligned image geometry");

    check(write_file(path, original_fixture), "restore valid disposable image after geometry test");
    const std::string hidden_path = path + ".hidden";
    check(std::rename(path.c_str(), hidden_path.c_str()) == 0, "hide disposable image to test missing-media handling");
    reply = get_status(cpld, 0);
    check(reply.received && reply.status == 3 && reply.payload.empty(),
          "STATUS reports missing default media as an I/O failure");
    reply = write_block(cpld, 0, 0, new_block);
    check(reply.received && reply.status == 3 && reply.payload.empty() && access(path.c_str(), F_OK) != 0,
          "WRITE_BLOCK reports missing media and does not create an image");
    check(std::rename(hidden_path.c_str(), path.c_str()) == 0, "restore disposable image after missing-media test");

    check(begin_command(cpld, 0x7E, 0x55), "unknown opcode emits only the legacy rejection byte");
    for (unsigned i = 0; i < 256; ++i) {
        check((service_access(cpld, 0xC0F3) & 0x80u) == 0,
              "unknown opcode does not collect parameters or send a final response");
    }

    check(read_file(path, &current_fixture), "capture disposable media before aborted write");
    check(begin_command(cpld, 0x42), "WRITE_BLOCK opcode is acknowledged before parameters");
    const uint8_t partial_request[] = {0, 1, 0, 0xDE, 0xAD, 0xBE};
    bool sent = true;
    for (uint8_t byte : partial_request) sent = sent && mailbox_send(cpld, byte);
    check(sent, "send only a prefix of the WRITE_BLOCK request");
    for (unsigned cycle = 0; cycle < 64; ++cycle) service_access(cpld, 0x0200);
    const uint32_t request_budget = iomem_controller_test_timeout_remaining();
    uint32_t request_timeout_calls = 0;
    while (request_budget != 0 && request_timeout_calls < request_budget &&
           !iomem_controller_is_faulted()) {
        service_access(cpld, 0x0200);
        ++request_timeout_calls;
    }
    check(request_budget != 0 && request_timeout_calls == request_budget &&
          iomem_controller_is_faulted(),
          "partial request faults on the exact remaining per-phase service-call deadline");
    std::vector<uint8_t> after_abort;
    check(read_file(path, &after_abort) && after_abort == current_fixture,
          "aborted WRITE_BLOCK never reaches the storage callback");

    uint8_t stale_id = 0;
    check(spi_controller_data_start(SPI_REGISTER_NONE, 0xEE, &stale_id),
          "leave an in-flight SPI request to verify restart clearing");
    check(coordinated_emulator_restart(cpld),
          "production startup sequence resets RTL mailbox, SPI IDs, keyboard and IOMEM registration");
    spi_data_t stale_response;
    check(!spi_controller_check_complete(stale_id, &stale_response),
          "coordinated restart exposes no stale completion from the previous run");
    reply = get_status(cpld, 0);
    check(reply.received && reply.status == 0 && reply.payload.size() == 3,
          "valid STATUS works after the supported full-emulator restart path");

    check(begin_command(cpld, 0x41) && mailbox_send(cpld, 0) &&
          mailbox_send(cpld, 0) && mailbox_send(cpld, 0),
          "READ_BLOCK begins before controller-to-Apple response timeout test");
    uint8_t read_status = 0xFF;
    uint8_t length_high = 0;
    uint8_t length_low = 0;
    const bool header_received = mailbox_receive(cpld, &read_status) &&
                                 mailbox_receive(cpld, &length_high) &&
                                 mailbox_receive(cpld, &length_low);
    check(header_received && read_status == 0 && length_high == 0x02 && length_low == 0,
          "READ_BLOCK emits the complete 512-byte response header before timeout");
    for (unsigned cycle = 0; cycle < 64; ++cycle) service_access(cpld, 0x0200);
    const uint32_t response_budget = iomem_controller_test_timeout_remaining();
    uint32_t response_timeout_calls = 0;
    while (response_budget != 0 && response_timeout_calls < response_budget &&
           !iomem_controller_is_faulted()) {
        service_access(cpld, 0x0200);
        ++response_timeout_calls;
    }
    check(response_budget != 0 && response_timeout_calls == response_budget &&
          iomem_controller_is_faulted(),
          "stalled reply faults on its exact remaining service-call deadline without overwriting the mailbox");

    check(coordinated_emulator_restart(cpld),
          "same production startup path recovers from response-side timeout");
    reply = get_status(cpld, 0);
    check(reply.received && reply.status == 0 && reply.payload.size() == 3,
          "STATUS recovers after response-side timeout and full restart");
}

int run_iomem_hdd_tests(cpld_data_t *cpld, const char *fixture_root)
{
    if (cpld == nullptr || fixture_root == nullptr) return 1;
    checks = 0;
    failures = 0;

    memory_controller_init();
    rtl_model_reset();
    std::memset(cpld, 0, sizeof(*cpld));
    rtl_model_state_reset(cpld);
    check(onboard_transport_startup(cpld) != FALSE,
          "production transport startup registers HDD commands after resetting the default RTL");

    test_spi_queue(*cpld);
    test_harddrive_commands(*cpld, fixture_root);

    std::printf("IOMEM HDD: %u checks, %u failures\n", checks, failures);
    return static_cast<int>(failures);
}
