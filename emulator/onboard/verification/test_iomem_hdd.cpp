// CPLD-HDD-0001. Exercise the real IOMEM FSM, SPI scheduler, Verilated IOU
// mailbox and disposable file-backed media; never use the production image.
#include "harddrive_controller.h"
#include "iomem_controller.h"
#include "memory_controller.h"
#include "rtl_model.h"
#include "spi_controller.h"
#include "filesys_drv.h"

#include <cstdio>
#include <cstring>
#include <algorithm>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
void *tthread_mutex_init(void) { return reinterpret_cast<void *>(1); }
void tthread_mutex_lock(void *) {}
void tthread_mutex_unlock(void *) {}
}

static unsigned checks;
static unsigned failures;

static void check(bool condition, const char *message)
{
    ++checks;
    if (!condition) {
        ++failures;
        std::printf("FAIL: %s\n", message);
    }
}

static uint8_t service_access(cpld_data_t &cpld, uint16_t address,
                              bool read = true, uint8_t byte = 0,
                              bool process_iomem = true)
{
    spi_controller_process(&cpld);
    if (process_iomem) iomem_controller_process();
    rtl_model_iterate(address, read, byte, &cpld.MMU, &cpld.IOU);
    return memory_controller_access(&cpld, address, read, byte);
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

static void test_harddrive_commands(cpld_data_t &cpld, const std::string &root)
{
    const std::string path = image_path(root);
    const std::vector<uint8_t> original_fixture = make_fixture();
    std::vector<uint8_t> current_fixture;
    iomem_cmd_t duplicate = {0x40, dummy_start, dummy_receive, dummy_transmit, nullptr};

    check(filesys_drv_test_set_root(root.c_str()), "storage test root selects the disposable fixture directory");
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

    uint8_t keyboard_id = 0;
    check(spi_controller_data_start(SPI_REGISTER_KEYBOARD, 0x35, &keyboard_id),
          "keyboard producer queues a key while the IOMEM service is active");
    check(begin_command(cpld, 0x40), "IOMEM STATUS progresses behind queued keyboard traffic");
    check(mailbox_send(cpld, 0), "IOMEM receives STATUS unit while keyboard traffic is queued");
    reply = receive_reply(cpld);
    check(reply.received && reply.status == 0 && reply.payload.size() == 3 &&
          reply.payload[0] == 3 && reply.payload[1] == 0 && reply.payload[2] == 1,
          "IOMEM STATUS completes while preserving keyboard queue ownership");

    uint8_t keyboard_byte = 0;
    bool keyboard_seen = false;
    for (unsigned cycle = 0; cycle < 5000; ++cycle) {
        keyboard_byte = service_access(cpld, 0xC000);
        if ((keyboard_byte & 0x7Fu) == 0x35) {
            keyboard_seen = true;
            break;
        }
    }
    check(keyboard_seen && (keyboard_byte & 0x80u) != 0,
          "Apple keyboard latch receives the interleaved keycode and pending bit");
    if (!keyboard_seen) std::printf("Keyboard diagnostic: last C000 read 0x%02x\n", keyboard_byte);
    if (keyboard_seen) service_access(cpld, 0xC010, false, 0);

    spi_data_t keyboard_response;
    bool keyboard_response_received = false;
    for (unsigned cycle = 0; cycle < 5000; ++cycle) {
        if (spi_controller_check_complete(keyboard_id, &keyboard_response)) {
            keyboard_response_received = true;
            break;
        }
        service_access(cpld, 0x0200);
    }
    check(keyboard_response_received, "keyboard producer receives its own SPI completion after IOMEM traffic");
    uint8_t poll_id = 0;
    bool poll_started = spi_controller_data_start(SPI_REGISTER_NONE, 0, &poll_id);
    bool poll_completed = false;
    for (unsigned cycle = 0; poll_started && cycle < 5000; ++cycle) {
        if (spi_controller_check_complete(poll_id, &keyboard_response)) {
            poll_completed = true;
            break;
        }
        service_access(cpld, 0x0200);
    }
    check(poll_started && poll_completed &&
          (keyboard_response.flags & (1u << SPI_REGISTER_KEYBOARD)) == 0,
          "keyboard pending bit clears while IOMEM returns to idle polling");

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

    filesys_drv_test_limit_next_write(64);
    reply = write_block(cpld, 0, 1, new_block);
    check(reply.received && reply.status == 3 && reply.payload.empty(),
          "short WRITE_BLOCK transfer returns failure instead of success");
    std::vector<uint8_t> after_short_write;
    check(read_file(path, &after_short_write) && after_short_write.size() == 1536 &&
          std::equal(after_short_write.begin(), after_short_write.begin() + 512, current_fixture.begin()) &&
          std::equal(after_short_write.begin() + 1024, after_short_write.end(), current_fixture.begin() + 1024),
          "short write failure does not alter adjacent sectors");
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
    for (unsigned cycle = 0; cycle < 12000; ++cycle) service_access(cpld, 0x0200);
    check(iomem_controller_is_faulted(), "incomplete request times out into an explicit desynchronized fault");
    std::vector<uint8_t> after_abort;
    check(read_file(path, &after_abort) && after_abort == current_fixture,
          "aborted WRITE_BLOCK never reaches the storage callback");

    rtl_model_reset();
    rtl_model_state_reset(&cpld);
    spi_controller_init();
    iomem_controller_init();
    check(harddrive_controller_init(), "controller and registered handlers recover after coordinated RTL reset");
    reply = get_status(cpld, 0);
    check(reply.received && reply.status == 0 && reply.payload.size() == 3,
          "valid STATUS works after explicit transport resynchronization");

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
    for (unsigned cycle = 0; cycle < 12000; ++cycle) service_access(cpld, 0x0200);
    check(iomem_controller_is_faulted(),
          "unacknowledged response byte times out without overwriting the pending mailbox");

    rtl_model_reset();
    rtl_model_state_reset(&cpld);
    spi_controller_init();
    iomem_controller_init();
    check(harddrive_controller_init(), "controller re-registers handlers after response timeout reset");
    reply = get_status(cpld, 0);
    check(reply.received && reply.status == 0 && reply.payload.size() == 3,
          "STATUS recovers after response-side timeout and coordinated reset");
}

int run_iomem_hdd_tests(cpld_data_t *cpld, const char *fixture_root)
{
    if (cpld == nullptr || fixture_root == nullptr) return 1;
    checks = 0;
    failures = 0;

    rtl_model_reset();
    rtl_model_state_reset(cpld);
    spi_controller_init();
    iomem_controller_init();
    check(harddrive_controller_init(), "board startup registers all three HDD commands after IOMEM init");

    test_spi_queue(*cpld);
    test_harddrive_commands(*cpld, fixture_root);

    std::printf("IOMEM HDD: %u checks, %u failures\n", checks, failures);
    return static_cast<int>(failures);
}
