/*
 * Minimal test runner. Every test runs in its own process: the firmware's globals start fresh, and a crash, an
 * AddressSanitizer report or an endless loop only fails that test.
 */
#ifndef TEST_H
#define TEST_H

#include <stdint.h>
#include <stddef.h>

typedef struct TestCase{
    const char * name;
    void (*run)(void);
    const char * expectedFailure;   //reason if this test shows a known bug, NULL otherwise
    struct TestCase * next;
} TestCase;

void test_register(TestCase * test);
void test_fail(const char * file, int line, const char * format, ...) __attribute__((noreturn, format(printf, 3, 4)));
void test_checkEq(const char * file, int line, const char * what, long long actual, long long expected);
void test_checkStr(const char * file, int line, const char * what, const char * actual, const char * expected);
void test_checkMem(const char * file, int line, const char * what, const void * actual, const void * expected, size_t length);
void test_checkContains(const char * file, int line, const char * what, const char * text, const char * part);

#define TEST_DEFINE(NAME, REASON)                                                                                       \
    static void NAME(void);                                                                                             \
    __attribute__((constructor)) static void register_##NAME(void){                                                    \
        static TestCase test = {#NAME, NAME, REASON, 0};                                                                \
        test_register(&test);                                                                                           \
    }                                                                                                                   \
    static void NAME(void)

#define TEST(NAME) TEST_DEFINE(NAME, NULL)
//shows a known bug: expected to fail until the firmware is fixed
#define XFAIL(NAME, REASON) TEST_DEFINE(NAME, REASON)
//Shows a known bug of a library under Modules/. The fixes exist in the libraries' working trees but are not committed
//there yet, so both states have to be green: expected to fail without the fix, a normal test with it. The Makefile
//finds out which state a library is in (TTERM_FIXED, UTILH_FIXED, FASTSD_FIXED)
#if TTERM_FIXED
#define XFAIL_TTERM(NAME, REASON) TEST_DEFINE(NAME, NULL)
#else
#define XFAIL_TTERM(NAME, REASON) TEST_DEFINE(NAME, REASON)
#endif
#if UTILH_FIXED
#define XFAIL_UTILH(NAME, REASON) TEST_DEFINE(NAME, NULL)
#else
#define XFAIL_UTILH(NAME, REASON) TEST_DEFINE(NAME, REASON)
#endif

#if FASTSD_FIXED
#define XFAIL_FASTSD(NAME, REASON) TEST_DEFINE(NAME, NULL)
#else
#define XFAIL_FASTSD(NAME, REASON) TEST_DEFINE(NAME, REASON)
#endif

#define FAIL(...) test_fail(__FILE__, __LINE__, __VA_ARGS__)
#define CHECK(COND) do{ if(!(COND)) test_fail(__FILE__, __LINE__, "not true: %s", #COND); }while(0)
#define CHECK_EQ(ACTUAL, EXPECTED) test_checkEq(__FILE__, __LINE__, #ACTUAL, (long long) (ACTUAL), (long long) (EXPECTED))
#define CHECK_STR(ACTUAL, EXPECTED) test_checkStr(__FILE__, __LINE__, #ACTUAL, ACTUAL, EXPECTED)
#define CHECK_MEM(ACTUAL, EXPECTED, LENGTH) test_checkMem(__FILE__, __LINE__, #ACTUAL, ACTUAL, EXPECTED, LENGTH)
#define CHECK_CONTAINS(TEXT, PART) test_checkContains(__FILE__, __LINE__, #TEXT, TEXT, PART)

#endif
