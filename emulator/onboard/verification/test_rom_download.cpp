// CPLD-HW-0012. Host-side stream tests plus production IOMEM service through
// the real SPI master and Verilated mailbox. CPU mailbox accesses here are an
// isolated verification fixture; no SRAM writes or boot-state shortcuts occur.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "rom_download_stream.h"
#include "rom_firmware.h"
#include "rom_backing.h"
#include "iomem_controller.h"
#include "memory_controller.h"
#include "onboard_transport.h"
#include "rtl_model.h"
#include "spi_controller.h"
#include "filesys_drv.h"
#include "board_service.h"

namespace {
struct ExpectedRecord {
    uint8_t header[3];
    uint32_t source_offset;
    uint32_t byte_count;
};

static const ExpectedRecord expected_records[] = {
    {{0x01, 0x10, 0x10}, 0x01000u, 0x01000u},
    {{0x01, 0x20, 0x10}, 0x02000u, 0x01000u},
    {{0x01, 0x40, 0x40}, 0x04000u, 0x04000u},
    {{0x01, 0x80, 0x40}, 0x08000u, 0x04000u},
    {{0x09, 0xD0, 0x10}, 0x0C000u, 0x01000u},
    {{0x01, 0xD0, 0x30}, 0x0D000u, 0x03000u},
};

static unsigned checks;
static unsigned failures;

static void check(bool ok, const char *message)
{
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL ROM download: %s\n", message);
    }
}

static std::vector<uint8_t> expected_payload(const uint8_t *image)
{
    std::vector<uint8_t> bytes;
    if (image == nullptr) return bytes;
    bytes.reserve(ROM_DOWNLOAD_PAYLOAD_SIZE);
    for (const ExpectedRecord &record : expected_records) {
        bytes.insert(bytes.end(), record.header, record.header + sizeof(record.header));
        bytes.insert(bytes.end(), image + record.source_offset,
                     image + record.source_offset + record.byte_count);
    }
    bytes.push_back(0x00);
    return bytes;
}

static std::vector<uint8_t> produce_stream(rom_download_stream_t *stream)
{
    std::vector<uint8_t> bytes;
    uint8_t next = 0;
    while (rom_download_stream_next(stream, &next)) bytes.push_back(next);
    return bytes;
}

static uint8_t raw_access(cpld_data_t &cpld, uint16_t address,
                          bool read = true, uint8_t data = 0)
{
    rtl_model_iterate(address, read, data, &cpld.MMU, &cpld.IOU);
    board_service_validate_data_bus(&cpld);
    (void)memory_controller_access(&cpld, address, data);
    return board_service_resolve_data_bus(&cpld);
}

static uint8_t service_access(cpld_data_t &cpld, uint16_t address,
                              bool read = true, uint8_t data = 0)
{
    spi_controller_process(&cpld);
    iomem_controller_process();
    return raw_access(cpld, address, read, data);
}

static bool mailbox_send(cpld_data_t &cpld, uint8_t byte)
{
    bool ready = false;
    for (unsigned cycle = 0; cycle < 100000; ++cycle) {
        if ((service_access(cpld, 0xC0F1) & 0x80u) == 0) {
            ready = true;
            break;
        }
    }
    if (!ready) return false;

    (void)service_access(cpld, 0xC0F1, false, byte);
    for (unsigned cycle = 0; cycle < 100000; ++cycle) {
        if ((service_access(cpld, 0xC0F1) & 0x80u) == 0) return true;
    }
    return false;
}

static bool mailbox_receive(cpld_data_t &cpld, uint8_t *byte,
                            unsigned timeout = 100000)
{
    if (byte == nullptr) return false;
    for (unsigned cycle = 0; cycle < timeout; ++cycle) {
        if ((service_access(cpld, 0xC0F3) & 0x80u) != 0) {
            *byte = service_access(cpld, 0xC0F2);
            return true;
        }
    }
    return false;
}

static bool begin_download(cpld_data_t &cpld, uint8_t expected_ack = 0x60)
{
    uint8_t ack = 0;
    return mailbox_send(cpld, ROM_DOWNLOAD_OPCODE) &&
           mailbox_receive(cpld, &ack) && ack == expected_ack;
}

static bool receive_envelope(cpld_data_t &cpld, uint8_t *status,
                             uint16_t *length)
{
    uint8_t high = 0;
    uint8_t low = 0;
    if (status == nullptr || length == nullptr ||
        !mailbox_receive(cpld, status) ||
        !mailbox_receive(cpld, &high) || !mailbox_receive(cpld, &low)) return false;
    *length = (static_cast<uint16_t>(high) << 8) | low;
    return true;
}

static bool receive_and_compare(cpld_data_t &cpld,
                               const std::vector<uint8_t> &expected,
                               unsigned compare_count = ROM_DOWNLOAD_PAYLOAD_SIZE)
{
    uint8_t status = 0xFF;
    uint16_t length = 0;
    if (!receive_envelope(cpld, &status, &length)) return false;
    check(status == 0x00, "success response status is 00");
    check(length == ROM_DOWNLOAD_RESPONSE_LENGTH,
          "response length is big-endian E013 for 57,363 payload bytes");
    if (length != expected.size()) return false;

    const unsigned count = compare_count < expected.size()
                         ? compare_count : static_cast<unsigned>(expected.size());
    unsigned mismatches = 0;
    unsigned first_mismatch = count;
    uint8_t actual = 0;
    for (unsigned index = 0; index < count; ++index) {
        if (!mailbox_receive(cpld, &actual)) return false;
        if (actual != expected[index]) {
            if (mismatches == 0) first_mismatch = index;
            ++mismatches;
        }
    }
    check(mismatches == 0, "stream bytes match all prepared ROM source bytes and record boundaries");
    if (mismatches != 0) {
        std::printf("ROM stream mismatch: %u bytes; first offset $%04X got $%02X expected $%02X\n",
                    mismatches, first_mismatch, actual, expected[first_mismatch]);
    }
    return true;
}

static bool restart(cpld_data_t &cpld, cpld_mode_t mode)
{
    memory_controller_init();
    rtl_model_reset(&cpld, mode);
    return onboard_transport_startup(&cpld) != FALSE;
}

static bool bank7_has_pattern(void)
{
    for (uint32_t offset = 0; offset < 0x10000u; ++offset) {
        uint8_t value = 0;
        if (!memory_controller_inspect_physical(0x70000u + offset, &value) ||
            value != 0xA0u) return false;
    }
    return true;
}

static void test_unprepared_image_and_unknown_opcode(cpld_data_t &cpld)
{
    check(restart(cpld, CPLD_MODE_INTEGRATED),
          "production transport registers before controller-side ROM image preparation");
    check(begin_download(cpld), "BOOT_DOWNLOAD gets its registered ACK before image validation");
    uint8_t status = 0;
    uint16_t length = 1;
    check(receive_envelope(cpld, &status, &length) && status == 0x01 && length == 0,
          "unprepared image returns image-unavailable status and zero payload");
    check(!iomem_controller_is_faulted(),
          "invalid image completes a bounded error response without faulting transport");

    check(mailbox_send(cpld, 0x7E), "unknown-opcode request is consumed");
    uint8_t nack = 0;
    check(mailbox_receive(cpld, &nack) && nack == 0x55,
          "unknown opcode receives the existing standalone 55 rejection");
    check(bank7_has_pattern(),
          "controller request and error path do not populate physical SRAM bank 7");
}

static void test_queue_backpressure(cpld_data_t &cpld,
                                    const std::vector<uint8_t> &expected)
{
    uint8_t ids[7] = {};
    bool completed[7] = {};
    uint8_t ack = 0;
    bool mailbox_clear = false;

    check(restart(cpld, CPLD_MODE_INTEGRATED),
          "full queue test starts with the production integrated transport");
    for (unsigned i = 0; i < 7; ++i) {
        check(spi_controller_data_start(SPI_REGISTER_NONE, 0, &ids[i]) != FALSE,
              "fill each available bounded SPI request slot");
    }
    uint8_t extra_id = 0;
    check(spi_controller_data_start(SPI_REGISTER_NONE, 0, &extra_id) == FALSE,
          "eighth SPI request is rejected while all seven slots are outstanding");

    // Publish the opcode at the real CPU mailbox pins while the SPI queue is
    // full. The IOMEM state machine must keep it pending until a slot opens.
    (void)raw_access(cpld, 0xC0F1, false, ROM_DOWNLOAD_OPCODE);
    for (unsigned cycle = 0; cycle < 20000 && !mailbox_clear; ++cycle) {
        spi_controller_process(&cpld);
        iomem_controller_process();
        (void)raw_access(cpld, 0x0200);
        for (unsigned index = 0; index < 7; ++index) {
            if (completed[index]) continue;
            spi_data_t response;
            if (spi_controller_check_complete(ids[index], &response))
                completed[index] = true;
        }
        mailbox_clear = (raw_access(cpld, 0xC0F1) & 0x80u) == 0;
    }
    bool drained = true;
    for (bool item_complete : completed) drained &= item_complete;
    check(drained, "queue saturation fixture reaps every response with its original ID");
    check(mailbox_clear, "queued opcode is consumed after SPI backpressure clears");
    check(mailbox_receive(cpld, &ack) && ack == 0x60,
          "production IOMEM command ACK survives queue saturation without loss");
    check(receive_and_compare(cpld, expected, 32),
          "download response begins correctly after bounded queue backpressure");
}

static bool receive_prefix_after_reset(cpld_data_t &cpld,
                                       const std::vector<uint8_t> &expected,
                                       unsigned prefix)
{
    if (!begin_download(cpld)) return false;
    return receive_and_compare(cpld, expected, prefix);
}

static void test_reset_recovery(cpld_data_t &cpld,
                                const std::vector<uint8_t> &expected)
{
    uint8_t status = 0;
    uint16_t length = 0;
    uint8_t byte = 0;

    check(restart(cpld, CPLD_MODE_INTEGRATED), "reset test starts cleanly");
    // Reset immediately after the CPU publishes the opcode, before service
    // consumes it or returns an ACK.
    (void)raw_access(cpld, 0xC0F1, false, ROM_DOWNLOAD_OPCODE);
    check(restart(cpld, CPLD_MODE_INTEGRATED), "coordinated reset aborts pending opcode");
    check(receive_prefix_after_reset(cpld, expected, 12),
          "download restarts at its first record after command-phase reset");

    check(restart(cpld, CPLD_MODE_INTEGRATED), "header reset starts cleanly");
    check(begin_download(cpld) && receive_envelope(cpld, &status, &length) &&
          status == 0 && length == ROM_DOWNLOAD_RESPONSE_LENGTH &&
          mailbox_receive(cpld, &byte),
          "response header is pending before a coordinated mid-header reset");
    check(restart(cpld, CPLD_MODE_INTEGRATED), "coordinated reset aborts response header");
    check(receive_prefix_after_reset(cpld, expected, 12),
          "download restarts from the first record after envelope reset");

    check(restart(cpld, CPLD_MODE_INTEGRATED), "payload reset starts cleanly");
    check(begin_download(cpld) && receive_and_compare(cpld, expected, 8),
          "partial record header and payload are consumed before reset");
    check(restart(cpld, CPLD_MODE_INTEGRATED), "coordinated reset aborts partial payload");
    check(receive_prefix_after_reset(cpld, expected, 12),
          "no stale or duplicated bytes precede a repeated download after payload reset");
}

static void test_complete_download(cpld_data_t &cpld,
                                   cpld_mode_t mode,
                                   const std::vector<uint8_t> &expected,
                                   unsigned repeats)
{
    check(restart(cpld, mode), "production transport startup succeeds for requested mode");
    for (unsigned repeat = 0; repeat < repeats; ++repeat) {
        check(begin_download(cpld), "one-byte BOOT_DOWNLOAD request receives ACK 60");
        const bool complete = receive_and_compare(cpld, expected);
        check(complete, "complete response arrives over the SPI/IOMEM RTL mailbox");
        check(!iomem_controller_is_faulted(),
              "complete stream stays within controller service deadline");
        check(bank7_has_pattern(),
              "host-side stream leaves physical bank 7 untouched without CPU writes");
        uint8_t extra = 0;
        check(!mailbox_receive(cpld, &extra, 64),
              "END is the single final payload byte and is consumed exactly once");
    }
}
}

int run_rom_download_stream_host_tests(const char *image_root)
{
    checks = 0;
    failures = 0;
    rom_download_stream_t stream{};
    uint8_t byte = 0;

    check(!rom_download_stream_init(&stream),
          "unprepared image cannot initialize a ROM stream");
    check(!rom_download_stream_next(&stream, &byte),
          "uninitialized stream returns no byte");
    check(filesys_drv_test_set_root("images") != FALSE,
          "select repository image root so production XA sources resolve");
    check(rom_firmware_init() != FALSE,
          "production rom_firmware path assembles configured slot firmware and prepares image");

    const uint8_t *image = rom_backing_data();
    check(image != nullptr, "prepared controller-side image is available after XA succeeds");
    const std::vector<uint8_t> expected = expected_payload(image);
    check(expected.size() == ROM_DOWNLOAD_PAYLOAD_SIZE,
          "approved record manifest has 57,363 payload bytes");
    check(ROM_DOWNLOAD_RESPONSE_LENGTH == 0xE013u,
          "approved response length constant is E013");

    check(rom_download_stream_init(&stream) != FALSE,
          "valid prepared image initializes the host stream");
    const std::vector<uint8_t> actual = produce_stream(&stream);
    check(actual.size() == expected.size(),
          "stream emits the exact payload length, with no missing or extra bytes");
    check(actual == expected,
          "all source bytes, six headers, LC commands and END match the independent manifest");
    check(!rom_download_stream_next(&stream, &byte),
          "END cannot be duplicated after the exact payload is consumed");

    check(rom_download_stream_init(&stream) != FALSE,
          "a repeated transfer reinitializes its cursor");
    check(produce_stream(&stream) == expected,
          "repeated stream is byte-identical and begins with the first record");

    std::printf("ROM download host stream: %u checks, %u failures, %zu bytes\n",
                checks, failures, actual.size());
    return static_cast<int>(failures);
}

int run_iomem_rom_download_tests(const char *image_root)
{
    checks = 0;
    failures = 0;
    cpld_data_t cpld{};

    test_unprepared_image_and_unknown_opcode(cpld);
    check(filesys_drv_test_set_root("images") != FALSE,
          "select repository image root so production XA sources resolve");
    check(rom_firmware_init() != FALSE,
          "production XA firmware image preparation succeeds before transport use");
    check(image_root != nullptr && filesys_drv_test_set_root(image_root) != FALSE,
          "switch file-backed HDD service to its disposable image root");
    const uint8_t *image = rom_backing_data();
    check(image != nullptr, "ROM controller image is prepared for the SPI service");
    const std::vector<uint8_t> expected = expected_payload(image);
    check(expected.size() == ROM_DOWNLOAD_PAYLOAD_SIZE,
          "integration oracle is exactly 57,363 bytes");

    const std::string missing_firmware_root = std::string(image_root) + "/missing-rom-sources";
    check(filesys_drv_test_set_root(missing_firmware_root.c_str()) != FALSE &&
          rom_firmware_init() == FALSE && rom_backing_data() == nullptr,
          "failed XA reinitialization invalidates the previously prepared ROM image");
    check(restart(cpld, CPLD_MODE_INTEGRATED) && begin_download(cpld),
          "failed image preparation still registers a bounded ROM error response");
    uint8_t unavailable_status = 0;
    uint16_t unavailable_length = 1;
    check(receive_envelope(cpld, &unavailable_status, &unavailable_length) &&
          unavailable_status == 0x01 && unavailable_length == 0 && bank7_has_pattern(),
          "failed reinitialization cannot stream stale bytes or populate physical SRAM");
    check(filesys_drv_test_set_root("images") != FALSE &&
          rom_firmware_init() != FALSE && rom_backing_data() != nullptr,
          "ROM source preparation recovers after restoring the valid XA root");

    test_queue_backpressure(cpld, expected);
    test_reset_recovery(cpld, expected);
    test_complete_download(cpld, CPLD_MODE_INTEGRATED, expected, 2);

    // Existing HDD commands remain integrated-only. The boot stream is
    // registered and exercised in desktop mode while RTL owns C0Fx access.
    check(restart(cpld, CPLD_MODE_DESKTOP),
          "desktop startup registers the bootstrap service without HDD service");
    uint8_t ack = 0;
    check(mailbox_send(cpld, 0x40) && mailbox_receive(cpld, &ack) && ack == 0x55,
          "HDD STATUS remains unavailable in desktop mode");
    test_complete_download(cpld, CPLD_MODE_DESKTOP, expected, 1);

    std::printf("ROM download SPI/IOMEM integration: %u checks, %u failures\n",
                checks, failures);
    return static_cast<int>(failures);
}
