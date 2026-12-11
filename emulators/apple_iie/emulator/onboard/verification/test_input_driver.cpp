#include "test_input_driver.h"

#include "types.h"

#include <vector>

static std::vector<uint8_t> keyboard_fixture;
static size_t keyboard_fixture_position;
static size_t keyboard_fixture_read_count;

extern "C" bool_t input_drv_keyboard_has_data(void);
extern "C" uint8_t input_drv_keyboard_read(void);

extern "C" bool_t input_drv_keyboard_has_data(void)
{
    return keyboard_fixture_position < keyboard_fixture.size() ? TRUE : FALSE;
}

extern "C" uint8_t input_drv_keyboard_read(void)
{
    if (keyboard_fixture_position >= keyboard_fixture.size()) return 0;
    ++keyboard_fixture_read_count;
    return keyboard_fixture[keyboard_fixture_position++];
}

extern "C" void test_input_driver_clear(void)
{
    keyboard_fixture.clear();
    keyboard_fixture_position = 0;
    keyboard_fixture_read_count = 0;
}

extern "C" void test_input_driver_set(const uint8_t *bytes, size_t count)
{
    keyboard_fixture.clear();
    if (bytes != nullptr && count != 0) {
        keyboard_fixture.assign(bytes, bytes + count);
    }
    keyboard_fixture_position = 0;
    keyboard_fixture_read_count = 0;
}

extern "C" void test_input_driver_append(uint8_t byte)
{
    keyboard_fixture.push_back(byte);
}

extern "C" size_t test_input_driver_read_count(void)
{
    return keyboard_fixture_read_count;
}

extern "C" int test_input_driver_has_data(void)
{
    return keyboard_fixture_position < keyboard_fixture.size() ? 1 : 0;
}
