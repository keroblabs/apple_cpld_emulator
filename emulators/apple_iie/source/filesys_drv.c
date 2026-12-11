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
    // Resolve the machine-local images directory, including launches from
    // the platform root and its host CMake build directory.
    static const char * const candidates[] = {
        "images",
        "../images",
        "../../images",
        "emulators/apple_iie/images",
        "../emulators/apple_iie/images",
        "../../emulators/apple_iie/images"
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

bool_t filesys_drv_project_file_path(const char *relative_path,
                                     char *resolved_path,
                                     size_t resolved_size)
{
    const char *separator;
    size_t root_size;
    int written;

    if (relative_path == NULL || relative_path[0] == '\0' ||
        relative_path[0] == '/' || relative_path[0] == '\\' ||
        resolved_path == NULL || resolved_size == 0) {
        return FALSE;
    }

    for (const char *part = relative_path; *part != '\0'; ++part) {
        if ((part == relative_path || part[-1] == '/' || part[-1] == '\\') &&
            part[0] == '.' && part[1] == '.' &&
            (part[2] == '\0' || part[2] == '/' || part[2] == '\\')) {
            return FALSE;
        }
    }

    filesys_drv_init();
    separator = strrchr(image_root, '/');
    if (separator == NULL) {
        written = snprintf(resolved_path, resolved_size, "./%s", relative_path);
    } else {
        root_size = (size_t)(separator - image_root);
        if (root_size == 0) {
            written = snprintf(resolved_path, resolved_size, "./%s", relative_path);
        } else {
            written = snprintf(resolved_path, resolved_size, "%.*s/%s",
                               (int)root_size, image_root, relative_path);
        }
    }
    return written >= 0 && (size_t)written < resolved_size;
}

#define FILESYS_INTERNAL_CHECK_WRITABLE 0xFFu

typedef enum filesys_access_policy_t_
{
    FILESYS_ACCESS_LEGACY,
    FILESYS_ACCESS_STRICT
} filesys_access_policy_t;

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

// Shared file-access path for both public APIs. Policy controls creation and
// error reporting; open/seek/read/write/size/flush/close behavior stays here.
static filesys_drv_result_t filesys_image_access_internal(const char *handler,
                                                           uint8_t mode,
                                                           uint32_t pos,
                                                           uint8_t *buffer,
                                                           uint32_t size,
                                                           filesys_access_policy_t policy,
                                                           uint32_t *transferred,
                                                           bool_t *writable,
                                                           int *remove_result)
{
    char path[IMAGE_PATH_CAPACITY];
    FILE *fp = NULL;
    filesys_drv_result_t result = FILESYS_DRV_OK;
    uint32_t actual = 0;
    bool_t strict = policy == FILESYS_ACCESS_STRICT;

    if (transferred != NULL) *transferred = 0;
    if (writable != NULL) *writable = FALSE;
    if (remove_result != NULL) *remove_result = -1;

    if (mode != FILESYS_INTERNAL_CHECK_WRITABLE &&
        mode != Disc_Mode_Read && mode != Disc_Mode_Write &&
        mode != Disc_Mode_Append && mode != Disc_Mode_Size && mode != Disc_Mode_Remove) {
        return FILESYS_DRV_INVALID_ARGUMENT;
    }
    if (strict && mode != FILESYS_INTERNAL_CHECK_WRITABLE &&
        mode != Disc_Mode_Read && mode != Disc_Mode_Write && mode != Disc_Mode_Size) {
        return FILESYS_DRV_INVALID_ARGUMENT;
    }
    if (mode == FILESYS_INTERNAL_CHECK_WRITABLE && writable == NULL) {
        return FILESYS_DRV_INVALID_ARGUMENT;
    }
    if ((mode == Disc_Mode_Read || mode == Disc_Mode_Write || mode == Disc_Mode_Append) &&
        (buffer == NULL || size == 0)) {
        return FILESYS_DRV_INVALID_ARGUMENT;
    }
    if (strict && (mode == Disc_Mode_Read || mode == Disc_Mode_Write) &&
        (buffer == NULL || size == 0)) {
        return FILESYS_DRV_INVALID_ARGUMENT;
    }
    if (!filesys_make_path(handler, path, sizeof(path))) return FILESYS_DRV_INVALID_ARGUMENT;

    if (mode == Disc_Mode_Remove) {
        int rc = remove(path);
        if (remove_result != NULL) *remove_result = rc;
        if (rc == 0) return FILESYS_DRV_OK;
        return filesys_open_error(Disc_Mode_Read);
    }

    if (mode == FILESYS_INTERNAL_CHECK_WRITABLE) {
        struct stat info;
        if (stat(path, &info) != 0) return filesys_open_error(Disc_Mode_Read);
        if (!filesys_file_has_write_bits(path)) return FILESYS_DRV_OK;

        fp = fopen(path, "r+b");
        if (fp == NULL) {
            if (errno == EACCES || errno == EPERM || errno == EROFS) return FILESYS_DRV_OK;
            return filesys_open_error(Disc_Mode_Read);
        }
        if (fclose(fp) != 0) return FILESYS_DRV_IO_ERROR;
        *writable = TRUE;
        return FILESYS_DRV_OK;
    }

    if (mode == Disc_Mode_Write && strict && !filesys_file_has_write_bits(path)) {
        struct stat info;
        if (stat(path, &info) == 0) return FILESYS_DRV_WRITE_PROTECTED;
    }

    if (mode == Disc_Mode_Read || mode == Disc_Mode_Size) {
        fp = fopen(path, "rb");
    } else if (mode == Disc_Mode_Append) {
        fp = fopen(path, "ab");
    } else {
        fp = fopen(path, "r+b");
        if (fp == NULL && !strict && (errno == ENOENT || errno == ENOTDIR)) {
            // Legacy write historically creates missing outputs. Only absence
            // permits creation; do not truncate after arbitrary open failures.
            fp = fopen(path, "w+b");
        }
    }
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

        if (mode != Disc_Mode_Append) {
#if LONG_MAX < UINT32_MAX
            if (pos > (uint32_t)LONG_MAX) result = FILESYS_DRV_IO_ERROR;
#endif
            if (result == FILESYS_DRV_OK && fseek(fp, (long)pos, SEEK_SET) != 0) {
                result = FILESYS_DRV_IO_ERROR;
            }
        }

        if (result == FILESYS_DRV_OK) {
#ifdef FILESYS_DRV_TEST
            if (mode == Disc_Mode_Read && test_limit_next_read) {
                if (requested > test_next_read_limit) requested = test_next_read_limit;
                test_limit_next_read = FALSE;
            }
            if ((mode == Disc_Mode_Write || mode == Disc_Mode_Append) && test_limit_next_write) {
                if (requested > test_next_write_limit) requested = test_next_write_limit;
                test_limit_next_write = FALSE;
            }
#endif
            count = mode == Disc_Mode_Read
                  ? fread(buffer, 1, requested, fp)
                  : fwrite(buffer, 1, requested, fp);
            actual = (uint32_t)count;
            if (count != size || ferror(fp)) result = FILESYS_DRV_SHORT_IO;

            if (mode == Disc_Mode_Write || mode == Disc_Mode_Append) {
                if (fflush(fp) != 0) result = FILESYS_DRV_IO_ERROR;
            }
        }
    }

    if (fclose(fp) != 0 && result == FILESYS_DRV_OK) result = FILESYS_DRV_IO_ERROR;
    if (transferred != NULL) *transferred = actual;
    return result;
}

filesys_drv_result_t filesys_drv_image_is_writable(const char *handler, bool_t *writable)
{
    return filesys_image_access_internal(handler, FILESYS_INTERNAL_CHECK_WRITABLE,
                                         0, NULL, 0, FILESYS_ACCESS_STRICT,
                                         NULL, writable, NULL);
}

filesys_drv_result_t filesys_drv_image_access_checked(const char *handler,
                                                       uint8_t mode,
                                                       uint32_t pos,
                                                       uint8_t *buffer,
                                                       uint32_t size,
                                                       uint32_t *transferred)
{
    return filesys_image_access_internal(handler, mode, pos, buffer, size,
                                         FILESYS_ACCESS_STRICT, transferred,
                                         NULL, NULL);
}

uint32_t filesys_drv_image_access(const char *handler, uint8_t mode, uint32_t pos,
                                  uint8_t *buffer, uint32_t size)
{
    uint32_t transferred = 0;
    int remove_result = -1;
    const filesys_drv_result_t result = filesys_image_access_internal(
        handler, mode, pos, buffer, size, FILESYS_ACCESS_LEGACY,
        &transferred, NULL, &remove_result);

    if (mode == Disc_Mode_Remove) {
        if (result == FILESYS_DRV_INVALID_ARGUMENT) return 0;
        return (uint32_t)remove_result;
    }
    if (result == FILESYS_DRV_OK || result == FILESYS_DRV_SHORT_IO) return transferred;
    return 0;
}
