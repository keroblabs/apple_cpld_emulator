#ifndef TEST_INPUT_DRIVER_H
#define TEST_INPUT_DRIVER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void test_input_driver_clear(void);
void test_input_driver_set(const uint8_t *bytes, size_t count);
void test_input_driver_append(uint8_t byte);
size_t test_input_driver_read_count(void);
int test_input_driver_has_data(void);

#ifdef __cplusplus
}
#endif

#endif
