#include "mass_mal.h"
#include "system.h"

#define MAL_BLOCK_SIZE 512u

#if MAL_ENABLE_SECTOR_CACHE
#ifdef USE_FIBER
#include "fiber.h"
#define MAL_CACHE_START() fiber_critical_enter()
#define MAL_CACHE_END() fiber_critical_exit()
#else
#define MAL_CACHE_START() DI()
#define MAL_CACHE_END() EI()
#endif

static struct
{
    uint8_t data[MAL_BLOCK_SIZE];
    uint64_t address;
    uint8_t lun;
    bool_t valid;
} last_sector;

static bool_t mal_cache_read(uint8_t lun, uint64_t address, uint8_t * buffer)
{
    MAL_CACHE_START();
    bool_t hit = last_sector.valid && last_sector.lun == lun && last_sector.address == address;
    if (hit) memcpy(buffer, last_sector.data, MAL_BLOCK_SIZE);
    MAL_CACHE_END();
    return hit;
}

static void mal_cache_store(uint8_t lun, uint64_t address, const uint8_t * buffer)
{
    MAL_CACHE_START();
    memcpy(last_sector.data, buffer, MAL_BLOCK_SIZE);
    last_sector.address = address;
    last_sector.lun = lun;
    last_sector.valid = TRUE;
    MAL_CACHE_END();
}

static void mal_cache_invalidate(uint8_t lun, uint64_t first_byte, uint64_t last_byte)
{
    MAL_CACHE_START();
    uint64_t sector = last_sector.address / MAL_BLOCK_SIZE;
    if (last_sector.valid && last_sector.lun == lun && sector >= first_byte / MAL_BLOCK_SIZE &&
        sector <= last_byte / MAL_BLOCK_SIZE)
    {
        last_sector.valid = FALSE;
    }
    MAL_CACHE_END();
}
#endif

static const msd_driver_t * mal_driver(uint32_t lun)
{
    return lun < LUN_NOT_FOUND ? system_Get_Storage_Driver(lun) : NULL;
}

static bool_t mal_transfer_address(const msd_driver_t * driver, uint64_t offset, uint16_t length,
                                   uint64_t * address)
{
    if (length == 0 || offset > UINT64_MAX - driver->addr_offset) return FALSE;

    *address = offset + driver->addr_offset;
    return (uint64_t)(length - 1u) <= UINT64_MAX - *address;
}

void MAL_Init_All(void)
{
#if MAL_ENABLE_SECTOR_CACHE
    MAL_CACHE_START();
    last_sector.valid = FALSE;
    MAL_CACHE_END();
#endif
}
DECLARE_INIT_DEVICE_SECTION(MAL_Init_All);

uint16_t MAL_Init(uint8_t lun)
{
    const msd_driver_t * driver = mal_driver(lun);
    if (driver == NULL || driver->init == NULL) return MAL_FAIL;

    int result = driver->init();
#if MAL_ENABLE_SECTOR_CACHE
    mal_cache_invalidate(lun, 0, UINT64_MAX);
#endif
    return result == 0 ? MAL_OK : MAL_FAIL;
}

uint16_t MAL_IsMount(uint8_t lun)
{
    const msd_driver_t * driver = mal_driver(lun);
    if (driver == NULL) return MAL_FAIL;
    return driver->is_mount ? MAL_OK : MAL_NO_MOUNT;
}

uint16_t MAL_Write(uint8_t lun, uint64_t offset, uint8_t * buffer, uint16_t length)
{
    const msd_driver_t * driver = mal_driver(lun);
    uint64_t address;
    if (driver == NULL || driver->write_block == NULL || buffer == NULL ||
        !mal_transfer_address(driver, offset, length, &address))
    {
        return MAL_FAIL;
    }

    int result = driver->write_block(address, buffer, length);
#if MAL_ENABLE_SECTOR_CACHE
    // A failed backend write can still have modified some bytes.
    mal_cache_invalidate(lun, address, address + (length - 1u));
#endif
    return result == 0 ? MAL_OK : MAL_FAIL;
}

uint16_t MAL_Read(uint8_t lun, uint64_t offset, uint8_t * buffer, uint16_t length)
{
    const msd_driver_t * driver = mal_driver(lun);
    uint64_t address;
    if (driver == NULL || driver->read_block == NULL || buffer == NULL ||
        !mal_transfer_address(driver, offset, length, &address))
    {
        return MAL_FAIL;
    }

#if MAL_ENABLE_SECTOR_CACHE
    bool_t cacheable = length == MAL_BLOCK_SIZE && address % MAL_BLOCK_SIZE == 0;
    if (cacheable && mal_cache_read(lun, address, buffer)) return MAL_OK;
#endif
    if (driver->read_block(address, buffer, length) != 0) return MAL_FAIL;

#if MAL_ENABLE_SECTOR_CACHE
    if (cacheable) mal_cache_store(lun, address, buffer);
#endif
    return MAL_OK;
}

uint8_t MAL_GetLun(const char * name)
{
    if (name == NULL) return LUN_NOT_FOUND;

    for (uint32_t lun = 0; lun < LUN_NOT_FOUND; lun++)
    {
        const msd_driver_t * driver = mal_driver(lun);
        if (driver == NULL) break;
        if (driver->init != NULL && driver->name != NULL && strcmp(driver->name, name) == 0)
        {
            return (uint8_t)lun;
        }
    }
    return LUN_NOT_FOUND;
}

uint32_t MAL_GetBlockCount(uint8_t lun)
{
    const msd_driver_t * driver = mal_driver(lun);
    if (driver == NULL) return 0;
    return driver->get_block_count != NULL ? driver->get_block_count() : driver->page_count;
}

uint32_t MAL_GetBlockSize(uint8_t lun)
{
    (void)lun;
    return MAL_BLOCK_SIZE;
}

uint16_t MAL_GetStatus(uint8_t lun)
{
    return mal_driver(lun) != NULL ? MAL_OK : MAL_FAIL;
}

uint8_t * MAL_RetrieveInquiryData(uint8_t lun)
{
    const msd_driver_t * driver = mal_driver(lun);
    return driver != NULL ? (uint8_t *)driver->inquiry_data : NULL;
}

const char * MAL_RetrieveVolumeName(uint8_t lun)
{
    const msd_driver_t * driver = mal_driver(lun);
    return driver != NULL ? driver->name : NULL;
}

uint32_t MAL_GetTotalLun(void)
{
    uint32_t count = 0;
    while (mal_driver(count) != NULL)
    {
        count++;
    }
    return count;
}
