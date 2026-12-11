#include "embedded.h"
#include "filesys_drv.h"

#define MAX_ASM_FILES 20
#define TEMP_BUFFER_SIZE 512
#define SOURCE_PATH_CAPACITY 1024

typedef struct
{
    FILE *stream;
    int last_char;
    int last_char_valid;
} source_entry_t;

typedef struct
{
    const char *filename;
    uint8_t *buffer;
    uint32_t pointer;
    uint16_t max_index;
} output_entry_t;

static source_entry_t source_list[MAX_ASM_FILES];
static output_entry_t output_file;
static uint8_t temp_binary[TEMP_BUFFER_SIZE];
static uint16_t buffer_index;
static int temp_index;
static int output_failed;

void print_log(char *s)
{
    if (s != NULL) printf("%s", s);
}

int open_file(char *name)
{
    char path[SOURCE_PATH_CAPACITY];

    if (name == NULL || !filesys_drv_project_file_path(name, path, sizeof(path))) return -1;
    for (int i = 0; i < MAX_ASM_FILES; ++i) {
        if (source_list[i].stream == NULL) {
            source_list[i].stream = fopen(path, "rb");
            source_list[i].last_char_valid = 0;
            return source_list[i].stream == NULL ? -1 : i;
        }
    }
    return -1;
}

int read_char(int index)
{
    int value;

    if (index < 0 || index >= MAX_ASM_FILES || source_list[index].stream == NULL) return EOF;
    value = fgetc(source_list[index].stream);
    if (value != EOF) {
        source_list[index].last_char = value;
        source_list[index].last_char_valid = 1;
    }
    return value;
}

void unget_char(int index)
{
    if (index >= 0 && index < MAX_ASM_FILES && source_list[index].stream != NULL &&
        source_list[index].last_char_valid) {
        if (ungetc(source_list[index].last_char, source_list[index].stream) != EOF) {
            source_list[index].last_char_valid = 0;
        }
    }
}

int write_file(unsigned char data)
{
    if (output_failed) return -1;

    if (output_file.filename != NULL) {
        temp_binary[temp_index++] = data;
        if (temp_index >= TEMP_BUFFER_SIZE) {
            if (filesys_drv_image_access(output_file.filename, Disc_Mode_Write,
                                         output_file.pointer, temp_binary,
                                         TEMP_BUFFER_SIZE) != TEMP_BUFFER_SIZE) {
                output_failed = 1;
                temp_index = 0;
                return -1;
            }
            output_file.pointer += TEMP_BUFFER_SIZE;
            temp_index = 0;
        }
    } else {
        if (output_file.buffer == NULL || buffer_index >= output_file.max_index) {
            output_failed = 1;
            return -1;
        }
        output_file.buffer[buffer_index++] = (uint8_t)data;
    }
    return 1;
}

void close_file(int index)
{
    if (index >= 0 && index < MAX_ASM_FILES && source_list[index].stream != NULL) {
        (void)fclose(source_list[index].stream);
        source_list[index].stream = NULL;
        source_list[index].last_char_valid = 0;
    }
}

static void close_source_files(void)
{
    for (int i = 0; i < MAX_ASM_FILES; ++i) close_file(i);
}

static const file_hdl_t file_handler = {
    open_file,
    read_char,
    unget_char,
    write_file,
    close_file,
};

int assembler_to_mem(const char **filelist, int total_files,
                     uint8_t *bin_buffer, uint16_t max_size)
{
    int ret;

    if (bin_buffer != NULL && max_size > 0) memset(bin_buffer, 0, max_size);
    if (filelist == NULL || total_files < 1 || total_files > MAX_ASM_FILES ||
        bin_buffer == NULL || max_size == 0) return Asm_ErrorInvalidInput;
    for (int i = 0; i < total_files; ++i) {
        if (filelist[i] == NULL || filelist[i][0] == '\0') return Asm_ErrorInvalidInput;
    }

    close_source_files();
    memset(source_list, 0, sizeof(source_list));
    memset(&output_file, 0, sizeof(output_file));
    buffer_index = 0;
    temp_index = 0;
    output_failed = 0;
    output_file.buffer = bin_buffer;
    output_file.max_index = max_size;

    ret = assembler_embedded(filelist, total_files, (void *)&file_handler,
                             (void *)print_log, NULL);
    close_source_files();
    if (ret == Asm_NoError && output_failed) ret = Asm_ErrorOutput;
    if (ret != Asm_NoError) memset(bin_buffer, 0, max_size);
    return ret;
}

int assembler(const char **filelist, int total_files, char *output)
{
    int ret;

    if (filelist == NULL || total_files < 1 || total_files > MAX_ASM_FILES ||
        output == NULL || output[0] == '\0') return Asm_ErrorInvalidInput;

    close_source_files();
    memset(source_list, 0, sizeof(source_list));
    memset(&output_file, 0, sizeof(output_file));
    buffer_index = 0;
    temp_index = 0;
    output_failed = 0;
    output_file.filename = output;

    ret = assembler_embedded(filelist, total_files, (void *)&file_handler,
                             (void *)print_log, NULL);
    close_source_files();
    // Host I/O failure may leave a prefix in place. Report partial output and
    // never retry the failed chunk or flush bytes emitted after the failure.
    if (!output_failed && temp_index != 0 &&
        filesys_drv_image_access(output_file.filename, Disc_Mode_Write,
                                 output_file.pointer, temp_binary,
                                 (uint32_t)temp_index) != (uint32_t)temp_index) {
        output_failed = 1;
    }
    temp_index = 0;
    return output_failed ? Asm_ErrorOutput : ret;
}
