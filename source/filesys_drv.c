#define _POSIX_C_SOURCE 200809L

#include "filesys_drv.h"

#include <errno.h>
#include <limits.h>
#include <sys/stat.h>

////////////////////////////////////////////////////////////////////////

#define IMAGE_ROOT_CAPACITY 512
#define IMAGE_PATH_CAPACITY 1024

static char image_root[IMAGE_ROOT_CAPACITY];
static bool_t image_root_initialized;

#ifdef FILESYS_DRV_TEST
static bool_t test_limit_next_read;
static uint32_t test_next_read_limit;
static bool_t test_limit_next_write;
static uint32_t test_next_write_limit;
#endif

static bool_t filesys_set_root(const char *root)
{
    size_t length;

    if (root == NULL || root[0] == '\0') return FALSE;
    length = strlen(root);
    if (length >= sizeof(image_root)) return FALSE;

    memcpy(image_root, root, length + 1);
    image_root_initialized = TRUE;
    return TRUE;
}

void filesys_drv_init(void)
{
    static const char * const candidates[] = {
        "images",
        "../images",
        "../../images"
    };
    struct stat info;
    size_t i;

    if (image_root_initialized) return;

    for (i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        if (stat(candidates[i], &info) == 0 && S_ISDIR(info.st_mode) &&
            filesys_set_root(candidates[i])) {
            return;
        }
    }

    // Keep the root-relative default deterministic; accesses report NOT_FOUND
    // if the emulator was launched from an unsupported working directory.
    (void)filesys_set_root("images");
}

#ifdef FILESYS_DRV_TEST
bool_t filesys_drv_test_set_root(const char *root)
{
    return filesys_set_root(root);
}

void filesys_drv_test_limit_next_read(uint32_t max_bytes)
{
    test_next_read_limit = max_bytes;
    test_limit_next_read = TRUE;
}

void filesys_drv_test_limit_next_write(uint32_t max_bytes)
{
    test_next_write_limit = max_bytes;
    test_limit_next_write = TRUE;
}
#endif

static bool_t filesys_make_path(const char *handler, char *path, size_t path_size)
{
    int written;

    if (handler == NULL || handler[0] == '\0' || path == NULL || path_size == 0) {
        return FALSE;
    }

    filesys_drv_init();
    if (handler[0] == '/' || handler[0] == '\\') return FALSE;

    written = snprintf(path, path_size, "%s/%s", image_root, handler);
    return written >= 0 && (size_t)written < path_size;
}

static filesys_drv_result_t filesys_open_error(uint8_t mode)
{
    if (errno == ENOENT || errno == ENOTDIR) return FILESYS_DRV_NOT_FOUND;
    if (mode == Disc_Mode_Write && (errno == EACCES || errno == EPERM || errno == EROFS)) {
        return FILESYS_DRV_WRITE_PROTECTED;
    }
    return FILESYS_DRV_IO_ERROR;
}

static bool_t filesys_file_has_write_bits(const char *path)
{
    struct stat info;

    if (stat(path, &info) != 0) return FALSE;
#if defined(_WIN32) || defined(WIN32)
    return (info.st_mode & S_IWRITE) != 0;
#else
    return (info.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)) != 0;
#endif
}

filesys_drv_result_t filesys_drv_image_is_writable(const char *handler, bool_t *writable)
{
    char path[IMAGE_PATH_CAPACITY];
    FILE *fp;

    if (writable == NULL) return FILESYS_DRV_INVALID_ARGUMENT;
    *writable = FALSE;
    if (!filesys_make_path(handler, path, sizeof(path))) return FILESYS_DRV_INVALID_ARGUMENT;
    if (!filesys_file_has_write_bits(path)) {
        struct stat info;
        if (stat(path, &info) != 0) return filesys_open_error(Disc_Mode_Read);
        return FILESYS_DRV_OK;
    }

    fp = fopen(path, "r+b");
    if (fp == NULL) {
        if (errno == EACCES || errno == EPERM || errno == EROFS) return FILESYS_DRV_OK;
        return filesys_open_error(Disc_Mode_Read);
    }

    if (fclose(fp) != 0) return FILESYS_DRV_IO_ERROR;
    *writable = TRUE;
    return FILESYS_DRV_OK;
}

filesys_drv_result_t filesys_drv_image_access_checked(const char *handler,
                                                       uint8_t mode,
                                                       uint32_t pos,
                                                       uint8_t *buffer,
                                                       uint32_t size,
                                                       uint32_t *transferred)
{
    char path[IMAGE_PATH_CAPACITY];
    FILE *fp;
    filesys_drv_result_t result = FILESYS_DRV_OK;
    uint32_t actual = 0;

    if (transferred != NULL) *transferred = 0;
    if (mode != Disc_Mode_Read && mode != Disc_Mode_Write && mode != Disc_Mode_Size) {
        return FILESYS_DRV_INVALID_ARGUMENT;
    }
    if ((mode == Disc_Mode_Read || mode == Disc_Mode_Write) &&
        (buffer == NULL || size == 0)) {
        return FILESYS_DRV_INVALID_ARGUMENT;
    }
    if (!filesys_make_path(handler, path, sizeof(path))) return FILESYS_DRV_INVALID_ARGUMENT;

    if (mode == Disc_Mode_Write && !filesys_file_has_write_bits(path)) {
        struct stat info;
        if (stat(path, &info) == 0) return FILESYS_DRV_WRITE_PROTECTED;
    }

    fp = fopen(path, mode == Disc_Mode_Write ? "r+b" : "rb");
    if (fp == NULL) return filesys_open_error(mode);

    if (mode == Disc_Mode_Size) {
        long end;
        if (fseek(fp, 0, SEEK_END) != 0) {
            result = FILESYS_DRV_IO_ERROR;
        } else {
            end = ftell(fp);
            if (end < 0 || (unsigned long long)end > UINT32_MAX) {
                result = FILESYS_DRV_IO_ERROR;
            } else {
                actual = (uint32_t)end;
            }
        }
    } else {
        size_t requested = size;
        size_t count;

        if (fseek(fp, (long)pos, SEEK_SET) != 0) {
            result = FILESYS_DRV_IO_ERROR;
        } else {
#ifdef FILESYS_DRV_TEST
            if (mode == Disc_Mode_Read && test_limit_next_read) {
                if (requested > test_next_read_limit) requested = test_next_read_limit;
                test_limit_next_read = FALSE;
            }
            if (mode == Disc_Mode_Write && test_limit_next_write) {
                if (requested > test_next_write_limit) requested = test_next_write_limit;
                test_limit_next_write = FALSE;
            }
#endif
            count = mode == Disc_Mode_Read
                  ? fread(buffer, 1, requested, fp)
                  : fwrite(buffer, 1, requested, fp);
            actual = (uint32_t)count;
            if (count != size || ferror(fp)) {
                result = FILESYS_DRV_SHORT_IO;
            }
            if (mode == Disc_Mode_Write && result == FILESYS_DRV_OK && fflush(fp) != 0) {
                result = FILESYS_DRV_IO_ERROR;
            }
        }
    }

    if (fclose(fp) != 0 && result == FILESYS_DRV_OK) result = FILESYS_DRV_IO_ERROR;
    if (transferred != NULL) *transferred = actual;
    return result;
}

////////////////////////////////////////////////////////////////////////

static bool_t filesys_make_legacy_path(const char *handler, char *path, size_t path_size)
{
    return filesys_make_path(handler, path, path_size);
}

uint32_t filesys_drv_image_access(const char *handler, uint8_t mode, uint32_t pos,
                                  uint8_t *buffer, uint32_t size)
{
    char path[IMAGE_PATH_CAPACITY];
    FILE *fp = NULL;
    uint32_t ret = 0;

    if (!filesys_make_legacy_path(handler, path, sizeof(path))) return 0;

    if (mode == Disc_Mode_Remove) return (uint32_t)remove(path);

    if (mode == Disc_Mode_Append) {
        fp = fopen(path, "ab");
    } else if (mode == Disc_Mode_Write) {
        fp = fopen(path, "r+b");
        if (fp == NULL) fp = fopen(path, "w+b");
    } else {
        fp = fopen(path, "rb");
    }
    if (fp == NULL) return 0;

    if (mode != Disc_Mode_Append && mode != Disc_Mode_Size && fseek(fp, (long)pos, SEEK_SET) != 0) {
        (void)fclose(fp);
        return 0;
    }

    switch (mode) {
        case Disc_Mode_Read:
            ret = (uint32_t)fread(buffer, 1, size, fp);
            break;
        case Disc_Mode_Append:
        case Disc_Mode_Write:
            ret = (uint32_t)fwrite(buffer, 1, size, fp);
            if (fflush(fp) != 0) ret = 0;
            break;
        case Disc_Mode_Size:
            if (fseek(fp, 0, SEEK_END) == 0) {
                long end = ftell(fp);
                if (end >= 0 && (unsigned long long)end <= UINT32_MAX) ret = (uint32_t)end;
            }
            break;
        default:
            break;
    }

    if (fclose(fp) != 0 && mode != Disc_Mode_Read) ret = 0;
    return ret;
}
