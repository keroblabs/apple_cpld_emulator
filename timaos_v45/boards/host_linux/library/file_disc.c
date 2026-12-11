#include "system.h"

#ifdef TIMA_HOST_DISK_IMAGE

#define DISK_SECTORS 32768u
#define DISK_BYTES (DISK_SECTORS * 512u)

static msd_driver_t disk;

static int disk_init(void)
{
    FILE * image = fopen(TIMA_HOST_DISK_IMAGE, "r+b");
    disk.is_mount = FALSE;
    if (image == NULL) return 1;

    bool_t valid = fseek(image, 0, SEEK_END) == 0 && ftell(image) >= (long)DISK_BYTES;
    if (fclose(image) != 0 || !valid) return 1;

    disk.is_mount = TRUE;
    return 0;
}

static FILE * open_transfer(uint64_t address, uint32_t size, const char * mode)
{
    if (!disk.is_mount || address > DISK_BYTES || size > DISK_BYTES - address) return NULL;

    FILE * image = fopen(TIMA_HOST_DISK_IMAGE, mode);
    if (image != NULL && fseek(image, (long)address, SEEK_SET) != 0)
    {
        fclose(image);
        return NULL;
    }
    return image;
}

static int disk_read(uint64_t address, uint8_t * buffer, uint32_t size)
{
    FILE * image = open_transfer(address, size, "rb");
    if (image == NULL) return 1;

    bool_t complete = fread(buffer, 1, size, image) == size;
    return fclose(image) == 0 && complete ? 0 : 1;
}

static int disk_write(uint64_t address, uint8_t * buffer, uint32_t size)
{
    FILE * image = open_transfer(address, size, "r+b");
    if (image == NULL) return 1;

    bool_t complete = fwrite(buffer, 1, size, image) == size;
    return fclose(image) == 0 && complete ? 0 : 1;
}

static msd_driver_t disk = {
    .name = "/flash",
    .init = disk_init,
    .read_block = disk_read,
    .write_block = disk_write,
    .page_count = DISK_SECTORS,
};
DECLARE_STORAGE_DEVICE_SECTION(disk);

#endif // TIMA_HOST_DISK_IMAGE
