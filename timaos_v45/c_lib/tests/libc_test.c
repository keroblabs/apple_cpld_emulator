#include "tima_libc.h"

#include <assert.h>
#include <errno.h>
#include <limits.h>

static void test_integer_parser(void)
{
    const char one_byte[] = {'0'};
    errno = 0;
    assert(tima_atoi_n(one_byte, sizeof(one_byte)) == 0 && errno == 0);
    assert(tima_atoi(" -0x8000000000000000 ") == INT64_MIN);
    assert(tima_atoi("9223372036854775807") == INT64_MAX);
    assert(tima_atoi("hCAFE") == 0xCAFE && tima_atoi("AB12") == 0xAB12);
    assert(tima_atoi("b101") == 5);
    assert(tima_atoi("9223372036854775808") == 0 && errno == ERANGE);
    assert(tima_atoi("b102") == 0 && errno == EINVAL);
    assert(tima_atoi("1-2") == 0 && errno == EINVAL);
    assert(tima_is_numeric("0123") && !tima_is_numeric("12x") && !tima_is_numeric(""));
}

static void test_numeric_output(void)
{
    char text[96];
    tima_itoa(INT_MIN, text, 2);
    assert(strlen(text) == sizeof(int) * CHAR_BIT + 1u);
    assert(text[0] == '-' && text[1] == '1');
    assert(strspn(text + 2, "0") == sizeof(int) * CHAR_BIT - 1u);
    tima_itoa(35, text, 36);
    assert(strcmp(text, "Z") == 0);
    tima_itoa_padding(0, text, 10, 4, '0');
    assert(strcmp(text, "0000") == 0);
    tima_itoa_padding(-7, text, 10, 4, '0');
    assert(strcmp(text, "-007") == 0);
    tima_itoa(1, text, 1);
    assert(text[0] == '\0' && errno == EINVAL);

    tima_ftoa(-1.25f, text, 8, 2, '0');
    assert(strcmp(text, "-0001.25") == 0);
    tima_ftoa(-0.125f, text, 0, 2, ' ');
    assert(strcmp(text, "-0.12") == 0);
    tima_ftoa(1.0f, text, 0, 2, ' ');
    assert(strcmp(text, "1.00") == 0);
    tima_ftoa(NAN, text, 0, 2, ' ');
    assert(text[0] == '\0' && errno == ERANGE);
}

static int format_into(char * buf, int size, const char * fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int status = vsnprintk(buf, size, fmt, args);
    va_end(args);
    return status;
}

static void test_formatter(void)
{
    char text[96];
    const char * expected = "-9223372036854775808 FFFFFFFFFFFFFFFF 17";
    assert(sprintk(text, sizeof(text), "%lld %llX %zu", LLONG_MIN, ULLONG_MAX, (size_t)17) ==
           (int)strlen(expected));
    assert(strcmp(text, expected) == 0);

    int count = 0;
    expected = "+0000007|abc   |0x001a|0|";
    const char not_terminated[] = {'a', 'b', 'c'};
    assert(sprintk(text, sizeof(text), "%+08d|%*.*s|%#06x|%#.0o|%.0u%n", 7, -6, 3, not_terminated,
                   26u, 0u, 0u, &count) == (int)strlen(expected));
    assert(strcmp(text, expected) == 0 && count == (int)strlen(expected));

    char bounded[5] = {'x', 'x', 'x', 'x', 'y'};
    assert(format_into(bounded, 4, "%s", "abcdef") == 6);
    assert(strcmp(bounded, "abc") == 0 && bounded[4] == 'y');
    assert(sprintk(NULL, 0, "%08d", 5) == 8);
    assert(sprintk(bounded, sizeof(bounded), "%*s!", INT_MAX, "") == -1 && errno == EOVERFLOW);
    assert(sprintk(bounded, sizeof(bounded), "incomplete %") == -1 && errno == EINVAL);
    assert(bounded[0] == '\0');
}

static void test_strings_and_bytes(void)
{
    assert(strcmp_scs("Alpha", "aLPHA") == 0);
    char extended[] = {(char)0x80, '\0'};
    assert(strcmp_scs(extended, "Z") > 0);

    const char * token;
    char * next;
    int length;
    assert(tima_tokenizer(",a,,bc,", &token, &length, ",", &next));
    assert(length == 1 && *token == 'a');
    assert(tima_tokenizer(NULL, &token, &length, ",", &next) && length == 0);
    assert(tima_tokenizer(NULL, &token, &length, ",", &next) && length == 2);
    assert(memcmp(token, "bc", 2) == 0);
    assert(tima_tokenizer(NULL, &token, &length, ",", &next) && length == 0);
    assert(!tima_tokenizer(NULL, &token, &length, ",", &next));

    uint8_t bytes[] = {1, 2, 3, 4, 0};
    const uint8_t reversed[] = {1, 4, 3, 2, 1};
    assert(memcpy_be(bytes + 1, bytes, 4) == bytes + 1);
    assert(memcmp(bytes, reversed, sizeof(bytes)) == 0);
    assert(memcpy_be(bytes, NULL, 0) == bytes);
    assert(memcpy_be(bytes, bytes, -1) == NULL && errno == EINVAL);
}

static void test_ipv4(void)
{
    uint8_t address[4];
    const uint8_t expected[] = {127, 0, 255, 1};
    assert(tima_str_to_ip("127.0.255.1", address));
    assert(!tima_str_to_ip("1.2.3.", address));
    assert(!tima_str_to_ip("1..3.4", address));
    assert(!tima_str_to_ip("1.2.256.4", address));
    assert(!tima_str_to_ip("1.2.3.4.5", address));
    assert(memcmp(address, expected, sizeof(address)) == 0);
}

static void test_calendar(void)
{
    date_time_t march = {.tm_year = 100, .tm_mon = 2, .tm_mday = 1};
    time_t timestamp = tima_mktime(&march);
    assert(timestamp == (time_t)951868800);
    date_time_t * tm = tima_localtime(timestamp);
    assert(tm != NULL && tm->tm_year == 100 && tm->tm_mon == 2 && tm->tm_yday == 60);
    assert(tima_mktime(tm) == timestamp);

    march.tm_year = 200;
    const int64_t after_2038 = INT64_C(4107542400);
    if ((int64_t)(time_t)after_2038 == after_2038)
    {
        assert(tima_mktime(&march) == (time_t)after_2038);
    }
    else
    {
        assert(tima_mktime(&march) == (time_t)-1 && errno == EOVERFLOW);
    }
    march.tm_mon = 1;
    march.tm_mday = 29;
    assert(tima_mktime(&march) == (time_t)-1 && errno == EINVAL);
    assert(tima_asctime(&march) == NULL);
    const char * before_epoch = tima_ctime((time_t)-1);
    assert(before_epoch != NULL && strcmp(before_epoch, "Wed Dec 31 23:59:59 1969") == 0);
}

static void test_inverse_cosine(void)
{
    assert(acos_table(cos_table(0)) == 0);
    assert(acos_table(0) == SINE_TABLE_SIZE / 4);
    assert(acos_table(INT_MIN) == SINE_TABLE_SIZE / 2);
    int angle = acos_table(-18000);
    assert(cos_table(angle) <= -18000 && cos_table(angle - 1) > -18000);
}

int main(void)
{
    test_integer_parser();
    test_numeric_output();
    test_formatter();
    test_strings_and_bytes();
    test_ipv4();
    test_calendar();
    test_inverse_cosine();
    puts("C library tests passed");
    return 0;
}
