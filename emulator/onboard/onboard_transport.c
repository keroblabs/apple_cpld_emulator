#include "onboard_transport.h"

#include "boot_stage1_controller.h"
#include "harddrive_controller.h"
#include "iomem_controller.h"
#include "keyboard_controller.h"
#include "rom_download_controller.h"
#include "spi_controller.h"

bool_t onboard_transport_startup(cpld_data_t *cpld)
{
    if (cpld == NULL) return FALSE;

    spi_controller_init();
    // Discard the previous transport state. The ROM bootstrap command is
    // available in both modes; HDD remains integrated-mode functionality.
    iomem_controller_init();
    keyboard_controller_init();
    if (!boot_stage1_controller_init()) return FALSE;
    if (!rom_download_controller_init()) return FALSE;
    if (cpld->mode == CPLD_MODE_INTEGRATED && !harddrive_controller_init()) return FALSE;

    // Match the reset pins and mailbox state established by board_startup.
    cpld->IOU.C0XX_N = TRUE;
    cpld->IOU.spi_pending = FALSE;
    cpld->IOU.spi_slave_state = SPI_SLAVE_STATE_IDLE;
    cpld->MMU.C0XX_N = TRUE;
    return TRUE;
}
