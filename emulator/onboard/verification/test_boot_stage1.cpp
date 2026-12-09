// CPLD-HW-0013. Verify the generated Stage 1 artifact and BOOT_STAGE1 through
// the production SPI master, IOMEM dispatcher, and Verilated mailbox RTL.
#include <array>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "board_service.h"
#include "boot_stage1_controller.h"
#include "boot_stage1_image.h"
#include "boot_stage1_stream.h"
#include "filesys_drv.h"
#include "iomem_controller.h"
#include "memory_controller.h"
#include "mmu_controller.h"
#include "onboard_transport.h"
#include "rom_backing.h"
#include "rom_download_stream.h"
#include "rom_firmware.h"
#include "rtl_cpu_65816.h"
#include "rtl_model.h"
#include "spi_controller.h"

namespace {
static unsigned checks;
static unsigned failures;

static void check(bool ok, const char *message)
{
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL BOOT_STAGE1: %s\n", message);
    }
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

static bool mailbox_send(cpld_data_t &cpld, uint8_t byte,
                         uint32_t *readiness_cycles = nullptr)
{
    uint32_t cycles = 0;
    bool ready = false;
    for (; cycles < 100000u; ++cycles) {
        if ((service_access(cpld, 0xC0F1u) & 0x80u) == 0) {
            ready = true;
            break;
        }
    }
    if (!ready) return false;

    (void)service_access(cpld, 0xC0F1u, false, byte);
    for (; cycles < 100000u; ++cycles) {
        if ((service_access(cpld, 0xC0F1u) & 0x80u) == 0) {
            if (readiness_cycles != nullptr) *readiness_cycles = cycles + 1u;
            return true;
        }
    }
    return false;
}

static bool mailbox_receive(cpld_data_t &cpld, uint8_t *byte,
                            unsigned timeout = 100000u)
{
    if (byte == nullptr) return false;
    for (unsigned cycle = 0; cycle < timeout; ++cycle) {
        if ((service_access(cpld, 0xC0F3u) & 0x80u) != 0) {
            *byte = service_access(cpld, 0xC0F2u);
            return true;
        }
    }
    return false;
}

static bool begin_command(cpld_data_t &cpld, uint8_t opcode,
                          uint8_t *ack, uint32_t *readiness_cycles = nullptr)
{
    return mailbox_send(cpld, opcode, readiness_cycles) &&
           mailbox_receive(cpld, ack);
}

static bool read_envelope(cpld_data_t &cpld, uint8_t *status, uint16_t *length)
{
    uint8_t high = 0;
    uint8_t low = 0;
    if (status == nullptr || length == nullptr ||
        !mailbox_receive(cpld, status) || !mailbox_receive(cpld, &high) ||
        !mailbox_receive(cpld, &low)) return false;
    *length = (static_cast<uint16_t>(high) << 8) | low;
    return true;
}

static bool restart(cpld_data_t &cpld, cpld_mode_t mode)
{
    memory_controller_init();
    rtl_model_reset(&cpld, mode);
    return onboard_transport_startup(&cpld) != FALSE;
}

static bool bank_is_poisoned(uint32_t begin, uint32_t size)
{
    for (uint32_t offset = 0; offset < size; ++offset) {
        uint8_t value = 0;
        if (!memory_controller_inspect_physical(begin + offset, &value) ||
            value != 0xA0u) return false;
    }
    return true;
}

static std::vector<uint8_t> read_hex_image(const char *path)
{
    std::ifstream input(path);
    std::vector<uint8_t> image;
    std::string line;
    while (std::getline(input, line)) {
        if (line.empty() || line.size() > 2u) return {};
        try {
            const unsigned value = static_cast<unsigned>(std::stoul(line, nullptr, 16));
            if (value > 0xFFu) return {};
            image.push_back(static_cast<uint8_t>(value));
        } catch (...) {
            return {};
        }
    }
    return image;
}

static void test_image_and_stream(const char *hex_path,
                                  const std::vector<uint8_t> &source_image)
{
    check(BOOT_STAGE1_ORIGIN == 0x0800u,
          "generated C image declares MAIN SRAM origin $0800");
    check(sizeof(boot_stage1_image) == 256u &&
          source_image.size() == BOOT_STAGE1_IMAGE_SIZE,
          "generated Stage 1 image and binary artifact are exactly 256 bytes");
    check(hex_path != nullptr && source_image ==
          read_hex_image(hex_path),
          "generated C image and byte-oriented XA hex artifact match exactly");
    check(source_image.size() == 256u && source_image[0] == 0x78u &&
          source_image[1] == 0xD8u,
          "Stage 1 begins with SEI/CLD at relocated execution address $0800");
    check(source_image.size() == 256u && source_image[250] == 0u &&
          source_image[251] == 0u && source_image[252] == 0u &&
          source_image[253] == 0u && source_image[254] == 0u &&
          source_image[255] == 0u,
          "Stage 1 has no NMI/reset/IRQ vector table in its final six bytes");

    boot_stage1_stream_t stream{};
    check(boot_stage1_stream_init(&stream, boot_stage1_image,
                                  sizeof(boot_stage1_image)) != FALSE,
          "valid generated image initializes its byte stream");
    bool exact = true;
    uint8_t actual = 0;
    for (unsigned index = 0; index < BOOT_STAGE1_IMAGE_SIZE; ++index) {
        if (!boot_stage1_stream_next(&stream, &actual) ||
            actual != boot_stage1_image[index]) exact = false;
    }
    check(exact, "stream yields all 256 image bytes in source order");
    check(!boot_stage1_stream_next(&stream, &actual),
          "stream ends immediately after byte 255 with no duplicate");
    check(boot_stage1_stream_init(&stream, nullptr, BOOT_STAGE1_IMAGE_SIZE) == FALSE,
          "absent image is rejected before a success envelope can be prepared");
    check(boot_stage1_stream_init(&stream, boot_stage1_image,
                                  BOOT_STAGE1_IMAGE_SIZE - 1u) == FALSE,
          "truncated image is rejected before a success envelope can be prepared");
}

static bool receive_valid_stage1(cpld_data_t &cpld,
                                 const std::vector<uint8_t> &expected,
                                 unsigned *received_bytes)
{
    uint8_t ack = 0;
    uint8_t status = 0xFF;
    uint16_t length = 0;
    if (!begin_command(cpld, BOOT_STAGE1_OPCODE, &ack) || ack != 0x60u) return false;
    if (received_bytes != nullptr) ++*received_bytes;
    if (!read_envelope(cpld, &status, &length)) return false;
    if (received_bytes != nullptr) *received_bytes += 3u;
    check(status == 0x00u && length == BOOT_STAGE1_RESPONSE_LENGTH,
          "BOOT_STAGE1 response is ACK 60, status 00, BE length 0100");
    if (length != expected.size()) return false;

    bool matches = true;
    for (unsigned index = 0; index < BOOT_STAGE1_IMAGE_SIZE; ++index) {
        uint8_t actual = 0;
        if (!mailbox_receive(cpld, &actual)) return false;
        if (received_bytes != nullptr) ++*received_bytes;
        if (actual != expected[index]) matches = false;
    }
    check(matches, "all 256 SPI/IOMEM payload bytes match the XA artifact byte-for-byte");
    return matches;
}

static void test_service_modes(const std::vector<uint8_t> &expected)
{
    for (const cpld_mode_t mode : {CPLD_MODE_INTEGRATED, CPLD_MODE_DESKTOP}) {
        cpld_data_t cpld{};
        check(restart(cpld, mode), "production transport registers commands in both modes");
        check(bank_is_poisoned(0x00000u, 0x10000u) &&
              bank_is_poisoned(0x70000u, 0x10000u),
              "controller startup and request image leave MAIN and physical bank 7 poisoned");

        unsigned response_bytes = 0;
        check(receive_valid_stage1(cpld, expected, &response_bytes),
              mode == CPLD_MODE_INTEGRATED
                  ? "integrated mode transfers the complete Stage 1 image"
                  : "desktop mode transfers the complete Stage 1 image");
        check(response_bytes == 260u,
              "successful request contains exactly 260 RX bytes including ACK/envelope");
        uint8_t extra = 0;
        check(!mailbox_receive(cpld, &extra, 128u),
              "successful response has no extra or duplicate byte");
        check(!iomem_controller_is_faulted(),
              "complete Stage 1 transfer stays within the dispatcher deadline");
        check(bank_is_poisoned(0x00000u, 0x10000u) &&
              bank_is_poisoned(0x70000u, 0x10000u),
              "host-side transfer does not write Stage 1 into modeled SRAM");
        if (mode == CPLD_MODE_INTEGRATED) {
            unsigned repeated_bytes = 0;
            check(receive_valid_stage1(cpld, expected, &repeated_bytes) &&
                  repeated_bytes == 260u,
                  "repeated Stage 1 requests return a fresh byte-identical response");
        }
    }
}

static void test_unavailable_images(void)
{
    cpld_data_t cpld{};
    check(restart(cpld, CPLD_MODE_INTEGRATED),
          "invalid-image tests start with production command registration");

    const std::array<uint8_t, BOOT_STAGE1_IMAGE_SIZE> truncated{};
    const std::array<std::pair<const uint8_t *, uint16_t>, 2> invalid_images = {{
        {nullptr, 0u},
        {truncated.data(), static_cast<uint16_t>(BOOT_STAGE1_IMAGE_SIZE - 1u)},
    }};
    for (const auto &image : invalid_images) {
        boot_stage1_controller_test_set_image(image.first, image.second);
        uint8_t ack = 0;
        uint8_t status = 0;
        uint16_t length = 1;
        check(begin_command(cpld, BOOT_STAGE1_OPCODE, &ack) && ack == 0x60u,
              "registered opcode ACK remains separate from image availability");
        check(read_envelope(cpld, &status, &length) && status != 0u && length == 0u,
              "invalid/unavailable image returns a nonzero status and zero length");
        uint8_t extra = 0;
        check(!mailbox_receive(cpld, &extra, 128u),
              "error response emits no partial image data");
    }
    boot_stage1_controller_test_set_image(boot_stage1_image,
                                          BOOT_STAGE1_IMAGE_SIZE);
}

static uint16_t dummy_start(uint8_t opcode)
{
    (void)opcode;
    return 1u;
}

static void dummy_receive(uint8_t *request, uint16_t size)
{
    (void)request;
    (void)size;
}

static bool_t dummy_transmit(uint8_t *next_byte)
{
    (void)next_byte;
    return FALSE;
}

static void test_registration_and_existing_commands(void)
{
    cpld_data_t cpld{};
    iomem_cmd_t duplicate_stage1 = {
        BOOT_STAGE1_OPCODE, dummy_start, dummy_receive, dummy_transmit, nullptr
    };
    check(restart(cpld, CPLD_MODE_INTEGRATED),
          "integrated startup registers BOOT_STAGE1, BOOT_DOWNLOAD and HDD descriptors");
    check(iomem_register_command(&duplicate_stage1) == FALSE,
          "dispatcher rejects duplicate opcode 11 instead of replacing BOOT_STAGE1");

    uint8_t ack = 0;
    uint8_t status = 0;
    uint16_t length = 0;
    check(begin_command(cpld, 0x40u, &ack) && ack == 0x60u &&
          mailbox_send(cpld, 0x00u) && read_envelope(cpld, &status, &length),
          "integrated HDD STATUS opcode 40 remains registered and usable");
    std::array<uint8_t, 3> payload{};
    bool status_payload = true;
    for (uint8_t &byte : payload) {
        if (!mailbox_receive(cpld, &byte)) status_payload = false;
    }
    check(status == 0u && length == 3u && status_payload &&
          payload[0] == 0x00u && payload[1] == 0x40u && payload[2] == 0x01u,
          "HDD STATUS envelope and payload remain unchanged after opcode 11 registration");

    check(restart(cpld, CPLD_MODE_DESKTOP),
          "desktop startup registers bootstrap commands without HDD commands");
    check(mailbox_send(cpld, 0x40u) && mailbox_receive(cpld, &ack) && ack == 0x55u,
          "HDD opcode 40 remains unavailable in desktop mode");
}

static void test_delayed_consumer_and_reset(void)
{
    cpld_data_t cpld{};
    check(restart(cpld, CPLD_MODE_INTEGRATED),
          "delayed-consumer test starts with coordinated reset");
    uint8_t ack = 0;
    check(begin_command(cpld, BOOT_STAGE1_OPCODE, &ack) && ack == 0x60u,
          "Stage 1 command is accepted before delayed envelope consumption");
    for (unsigned cycle = 0; cycle < 256u; ++cycle) {
        (void)service_access(cpld, static_cast<uint16_t>(0x0200u + (cycle & 0x0Fu)));
    }
    check((service_access(cpld, 0xC0F3u) & 0x80u) != 0,
          "response remains pending while the CPU delays consumption");
    uint8_t status = 0;
    uint16_t length = 0;
    check(read_envelope(cpld, &status, &length) && status == 0u &&
          length == BOOT_STAGE1_RESPONSE_LENGTH,
          "delayed consumer receives the original intact response envelope");
    bool payload_prefix_matches = true;
    for (unsigned index = 0; index < 24u; ++index) {
        uint8_t byte = 0;
        if (!mailbox_receive(cpld, &byte) || byte != boot_stage1_image[index])
            payload_prefix_matches = false;
    }
    check(payload_prefix_matches,
          "payload bytes remain ordered after delayed response consumption");

    check(restart(cpld, CPLD_MODE_INTEGRATED),
          "coordinated reset aborts a partially consumed response payload");
    unsigned received = 0;
    std::vector<uint8_t> expected(boot_stage1_image,
                                  boot_stage1_image + BOOT_STAGE1_IMAGE_SIZE);
    check(receive_valid_stage1(cpld, expected, &received) && received == 260u,
          "request after payload reset restarts at byte zero with no stale bytes");

    check(restart(cpld, CPLD_MODE_INTEGRATED),
          "coordinated reset aborts an unacknowledged command");
    (void)raw_access(cpld, 0xC0F1u, false, BOOT_STAGE1_OPCODE);
    check(restart(cpld, CPLD_MODE_INTEGRATED),
          "reset clears the pending opcode and hardware mailbox state");
    received = 0;
    check(receive_valid_stage1(cpld, expected, &received) && received == 260u,
          "repeated request after command reset receives the complete image once");
}

static void test_queue_backpressure(const std::vector<uint8_t> &expected)
{
    cpld_data_t cpld{};
    check(restart(cpld, CPLD_MODE_INTEGRATED),
          "SPI backpressure test starts with the integrated production transport");
    std::array<uint8_t, 7> ids{};
    std::array<bool, 7> completed{};
    bool queue_filled = true;
    for (uint8_t &id : ids) {
        if (!spi_controller_data_start(SPI_REGISTER_NONE, 0, &id)) queue_filled = false;
    }
    uint8_t extra_id = 0;
    check(queue_filled, "all seven real SPI request slots can be occupied");
    check(spi_controller_data_start(SPI_REGISTER_NONE, 0, &extra_id) == FALSE,
          "SPI controller rejects an eighth request while backpressured");

    (void)raw_access(cpld, 0xC0F1u, false, BOOT_STAGE1_OPCODE);
    bool request_consumed = false;
    for (unsigned cycle = 0; cycle < 20000u && !request_consumed; ++cycle) {
        spi_controller_process(&cpld);
        iomem_controller_process();
        (void)raw_access(cpld, 0x0200u);
        for (unsigned index = 0; index < ids.size(); ++index) {
            if (completed[index]) continue;
            spi_data_t response{};
            if (spi_controller_check_complete(ids[index], &response))
                completed[index] = true;
        }
        request_consumed = (raw_access(cpld, 0xC0F1u) & 0x80u) == 0;
    }
    bool queue_drained = true;
    for (bool item_complete : completed) queue_drained &= item_complete;
    check(queue_drained && request_consumed,
          "deferred opcode is accepted after genuine queue backpressure clears");
    uint8_t ack = 0;
    check(mailbox_receive(cpld, &ack) && ack == 0x60u,
          "ACK is not lost while the SPI master queue is saturated");
    uint8_t status = 0;
    uint16_t length = 0;
    check(read_envelope(cpld, &status, &length) && status == 0u &&
          length == BOOT_STAGE1_RESPONSE_LENGTH,
          "response envelope survives queue saturation");
    bool prefix_matches = true;
    for (unsigned index = 0; index < 32u; ++index) {
        uint8_t byte = 0;
        if (!mailbox_receive(cpld, &byte) || byte != expected[index])
            prefix_matches = false;
    }
    check(prefix_matches,
          "first payload bytes remain ordered after queue saturation without duplication");
}

static void test_back_to_back_download(const std::vector<uint8_t> &expected)
{
    cpld_data_t cpld{};
    check(filesys_drv_test_set_root("images") != FALSE && rom_firmware_init() != FALSE,
          "canonical ROM/XA image is prepared for the $11-to-$10 transition");
    check(restart(cpld, CPLD_MODE_INTEGRATED),
          "back-to-back test starts with both production download services registered");
    uint8_t ack = 0;
    check(begin_command(cpld, BOOT_STAGE1_OPCODE, &ack) && ack == 0x60u,
          "first request is BOOT_STAGE1 $11");
    uint8_t status = 0;
    uint16_t length = 0;
    check(read_envelope(cpld, &status, &length) && status == 0u &&
          length == BOOT_STAGE1_RESPONSE_LENGTH,
          "first response has exact Stage 1 envelope");
    bool stage1_matches = true;
    for (unsigned index = 0; index < expected.size(); ++index) {
        uint8_t byte = 0;
        if (!mailbox_receive(cpld, &byte) || byte != expected[index])
            stage1_matches = false;
    }
    check(stage1_matches, "all 256 Stage 1 bytes are consumed before the next opcode");

    uint32_t readiness_cycles = 0;
    check(begin_command(cpld, ROM_DOWNLOAD_OPCODE, &ack, &readiness_cycles) &&
          ack == 0x60u,
          "BOOT_DOWNLOAD $10 is accepted immediately after final $11 byte consumption");
    check(read_envelope(cpld, &status, &length) && status == 0u &&
          length == ROM_DOWNLOAD_RESPONSE_LENGTH,
          "second command returns the unchanged $10 response envelope");
    rom_download_stream_t stream{};
    check(rom_download_stream_init(&stream) != FALSE,
          "existing $10 ROM response stream initializes after $11 completion");
    bool prefix_matches = true;
    for (unsigned index = 0; index < 32u; ++index) {
        uint8_t expected_byte = 0;
        uint8_t actual_byte = 0;
        if (!rom_download_stream_next(&stream, &expected_byte) ||
            !mailbox_receive(cpld, &actual_byte) || actual_byte != expected_byte)
            prefix_matches = false;
    }
    check(prefix_matches,
          "$10 starts at its first record byte with no lost or duplicated boundary data");
    check(readiness_cycles != 0u,
          "natural mailbox readiness polling drains $11 without any injected emulator delay");
    std::printf("BOOT_STAGE1 to BOOT_DOWNLOAD transition: readiness service cycles=%u\n",
                readiness_cycles);
}

static bool fixture_write(cpld_data_t &cpld, uint16_t address, uint8_t data)
{
    const bool_t valid = rtl_model_iterate(address, FALSE, data,
                                           &cpld.MMU, &cpld.IOU);
    board_service_validate_data_bus(&cpld);
    if (!valid || !cpld.MMU.cpu_write_data_valid ||
        !cpld.MMU.cpu_write_terminated || !cpld.MMU.cpu_write_sram_committed ||
        cpld.MMU.cpu_write_data != data ||
        cpld.MMU.cpu_write_address != address ||
        cpld.MMU.cpu_write_mem_address != address ||
        cpld.MMU.cpu_write_ram_en_n || !cpld.MMU.cpu_write_bus_rd_n ||
        cpld.MMU.cpu_write_bus_wr_n || !cpld.MMU.bus_wr_n) return false;
    (void)memory_controller_access(&cpld, address, data);
    return true;
}

static void test_relocated_stage1_execution(void)
{
    cpld_data_t cpld{};
    rtl_access_t cpu{};
    check(filesys_drv_test_set_root("images") != FALSE && rom_firmware_init() != FALSE,
          "Apple/slot ROM image is prepared for isolated Stage 1 execution fixture");
    const uint8_t *rom_image = rom_backing_data();
    check(rom_image != nullptr, "prepared Apple reset vector is available");
    if (rom_image == nullptr) return;

    memory_controller_init();
    rtl_model_reset(&cpld, CPLD_MODE_INTEGRATED);
    mmu_controller_init();
    check(onboard_transport_startup(&cpld) != FALSE,
          "production IOMEM/SPI services start for relocated Stage 1 fixture");

    // This isolated test-only CPU bus exerciser places the generated image in
    // MAIN through actual RTL SRAM pins. Production startup never calls it.
    (void)raw_access(cpld, 0xC004u, false, 0u);
    check(cpld.MMU.cpu_bus_valid && cpld.MMU.cpu_address == 0xC004u &&
          !cpld.MMU.cpu_rw,
          "fixture selects MAIN RAMWR through the real CPU/RTL soft switch");
    bool loaded = true;
    for (unsigned index = 0; index < BOOT_STAGE1_IMAGE_SIZE; ++index) {
        if (!fixture_write(cpld, static_cast<uint16_t>(0x0800u + index),
                           boot_stage1_image[index])) loaded = false;
    }
    check(loaded, "CPU bus fixture writes all Stage 1 bytes to MAIN $0800-$08FF");
    bool initial_match = true;
    for (unsigned index = 0; index < BOOT_STAGE1_IMAGE_SIZE; ++index) {
        uint8_t value = 0;
        if (!memory_controller_inspect_physical(0x0800u + index, &value) ||
            value != boot_stage1_image[index]) initial_match = false;
    }
    check(initial_match, "physical MAIN page equals the generated Stage 1 image before execution");

    rtl_init_65816(&cpu);
    cpu.cpu_real_time = FALSE;
    cpu.cpu_halt = CPU_HALT_NONE;
    cpu.exec_state = Exec_State_Fetch;
    cpu.regs.e = TRUE;
    cpu.regs.p.f_m = TRUE;
    cpu.regs.p.f_x = TRUE;
    cpu.regs.p.f_i = TRUE;
    cpu.regs.pc = 0x0800u;
    cpu.regs.sp.w = 0x01FFu;

    const uint16_t apple_vector = static_cast<uint16_t>(
        rom_image[0xFFFCu] | (static_cast<uint16_t>(rom_image[0xFFFDu]) << 8));
    uint64_t mailbox_rx = 0;
    uint64_t request_writes = 0;
    uint64_t overlay_release_writes = 0;
    uint64_t main_stage1_reads = 0;
    uint64_t main_stage1_writes = 0;
    bool wrong_stage1_read_address = false;
    bool last_request_write = false;
    bool last_rx_read = false;
    bool last_release_write = false;
    bool reached_vector = false;

    constexpr uint64_t maximum_cycles = 12000000u;
    for (uint64_t cycle = 0; cycle < maximum_cycles; ++cycle) {
        board_service_cpu_cycle(&cpu, &cpld, nullptr);
        const cpld_model_MMU_t &mmu = cpld.MMU;
        const bool request_write = mmu.cpu_bus_valid && mmu.cpu_address == 0xC0F1u &&
                                   !mmu.cpu_rw;
        const bool rx_read = mmu.cpu_bus_valid && mmu.cpu_address == 0xC0F2u &&
                             mmu.cpu_rw;
        const bool release_write = mmu.cpu_bus_valid && mmu.cpu_address == 0xC046u &&
                                   !mmu.cpu_rw;
        if (request_write && !last_request_write) ++request_writes;
        if (rx_read && !last_rx_read) ++mailbox_rx;
        if (release_write && !last_release_write) ++overlay_release_writes;
        last_request_write = request_write;
        last_rx_read = rx_read;
        last_release_write = release_write;

        if (mmu.cpu_bus_valid && mmu.cpu_rw &&
            mmu.cpu_address >= 0x0800u && mmu.cpu_address <= 0x08FFu) {
            ++main_stage1_reads;
            if (mmu.mem_address != mmu.cpu_address) wrong_stage1_read_address = true;
        }
        if (mmu.cpu_bus_valid && !mmu.cpu_rw && mmu.cpu_write_cycle_valid &&
            mmu.cpu_write_data_valid && mmu.cpu_write_terminated &&
            mmu.cpu_write_sram_committed && !mmu.cpu_write_ram_en_n &&
            mmu.cpu_write_bus_rd_n && !mmu.cpu_write_bus_wr_n &&
            mmu.cpu_write_mem_address >= 0x00800u &&
            mmu.cpu_write_mem_address <= 0x008FFu) {
            ++main_stage1_writes;
        }
        if (overlay_release_writes != 0u && cpu.regs.pc == apple_vector &&
            cpu.exec_state == Exec_State_Fetch) {
            reached_vector = true;
            break;
        }
    }

    check(reached_vector,
          "Stage 1 executes at MAIN $0800 and reaches the downloaded Apple vector");
    check(main_stage1_reads != 0u,
          "instruction fetches and constant reads occur from the relocated MAIN page");
    check(!wrong_stage1_read_address,
          "relocated Stage 1 reads map to physical MAIN addresses $0800-$08FF");
    check(main_stage1_writes == 0u,
          "BOOT_DOWNLOAD does not overwrite Stage 1 code or constants in MAIN SRAM");
    check(request_writes == 1u && mailbox_rx == ROM_DOWNLOAD_RESPONSE_LENGTH + 4u,
          "executed Stage 1 sends one $10 request and consumes all 57,367 response bytes");
    check(overlay_release_writes == 1u,
          "executed Stage 1 releases the overlay exactly once after complete ROM download");
    static const char expected_message[] = "1ST BOOT - WAIT";
    bool message_matches = true;
    for (unsigned index = 0; index < sizeof(expected_message) - 1u; ++index) {
        uint8_t value = 0;
        if (!memory_controller_inspect_physical(0x0400u + index, &value) ||
            (value & 0x7Fu) != static_cast<uint8_t>(expected_message[index]))
            message_matches = false;
    }
    check(message_matches,
          "the relocated Stage 1 CPU execution prints the existing boot progress message");
    bool preserved = true;
    for (unsigned index = 0; index < BOOT_STAGE1_IMAGE_SIZE; ++index) {
        uint8_t value = 0;
        if (!memory_controller_inspect_physical(0x0800u + index, &value) ||
            value != boot_stage1_image[index]) preserved = false;
    }
    check(preserved, "all Stage 1 bytes remain unchanged after downloading the Apple ROM");
    std::printf("Relocated Stage 1 fixture: vector=$%04X reached=%u cycles=%llu MAIN reads=%llu page writes=%llu mailbox RX=%llu\n",
                apple_vector, reached_vector ? 1u : 0u,
                static_cast<unsigned long long>(cpu.cpu_cycles),
                static_cast<unsigned long long>(main_stage1_reads),
                static_cast<unsigned long long>(main_stage1_writes),
                static_cast<unsigned long long>(mailbox_rx));
}

} // namespace

int run_boot_stage1_tests(const char *hex_path)
{
    checks = 0;
    failures = 0;
    const std::vector<uint8_t> source_image = read_hex_image(hex_path);
    const std::vector<uint8_t> expected(boot_stage1_image,
                                        boot_stage1_image + BOOT_STAGE1_IMAGE_SIZE);

    test_image_and_stream(hex_path, source_image);
    check(filesys_drv_test_set_root("images") != FALSE && rom_firmware_init() != FALSE,
          "production XA firmware preparation succeeds before SPI integration tests");
    test_registration_and_existing_commands();
    test_unavailable_images();
    test_service_modes(expected);
    test_delayed_consumer_and_reset();
    test_queue_backpressure(expected);
    test_back_to_back_download(expected);
    test_relocated_stage1_execution();

    std::printf("BOOT_STAGE1 host and real SPI/IOMEM tests: %u checks, %u failures; %u image bytes\n",
                checks, failures, static_cast<unsigned>(source_image.size()));
    return static_cast<int>(failures);
}
