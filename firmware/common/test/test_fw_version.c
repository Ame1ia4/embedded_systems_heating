// Host unit tests for fw_version_is_newer(): run on a laptop, no ESP32 needed.
//     cd firmware/common/test && make test
#include "fw_version.h"
#include "unity.h"

void setUp(void) {}
void tearDown(void) {}

static void test_newer_patch_minor_major(void)
{
    TEST_ASSERT_TRUE(fw_version_is_newer("1.0.0", "1.0.1"));
    TEST_ASSERT_TRUE(fw_version_is_newer("1.0.9", "1.1.0"));
    TEST_ASSERT_TRUE(fw_version_is_newer("1.9.9", "2.0.0"));
}

static void test_same_is_not_newer(void)
{
    TEST_ASSERT_FALSE(fw_version_is_newer("1.2.3", "1.2.3"));
}

static void test_older_is_not_newer(void)
{
    TEST_ASSERT_FALSE(fw_version_is_newer("1.2.3", "1.2.2"));
    TEST_ASSERT_FALSE(fw_version_is_newer("2.0.0", "1.9.9"));
    TEST_ASSERT_FALSE(fw_version_is_newer("1.1.0", "1.0.99"));
}

static void test_numbers_not_strings(void)
{
    TEST_ASSERT_TRUE(fw_version_is_newer("1.2.9", "1.2.10"));
    TEST_ASSERT_FALSE(fw_version_is_newer("1.10.0", "1.9.0"));
}

static void test_malformed_candidate_refused(void)
{
    TEST_ASSERT_FALSE(fw_version_is_newer("1.0.0", NULL));
    TEST_ASSERT_FALSE(fw_version_is_newer("1.0.0", ""));
    TEST_ASSERT_FALSE(fw_version_is_newer("1.0.0", "2.0"));
    TEST_ASSERT_FALSE(fw_version_is_newer("1.0.0", "2.0.0.1"));
    TEST_ASSERT_FALSE(fw_version_is_newer("1.0.0", "2.x.0"));
    TEST_ASSERT_FALSE(fw_version_is_newer("1.0.0", "v2.0.0"));
    TEST_ASSERT_FALSE(fw_version_is_newer("1.0.0", "2..0"));
    TEST_ASSERT_FALSE(fw_version_is_newer("1.0.0", "2.0.0 "));
    TEST_ASSERT_FALSE(fw_version_is_newer("1.0.0", "-2.0.0"));
}

static void test_malformed_running_refused(void)
{
    TEST_ASSERT_FALSE(fw_version_is_newer(NULL, "1.0.0"));
    TEST_ASSERT_FALSE(fw_version_is_newer("garbage", "1.0.0"));
}

static void test_big_numbers(void)
{
    TEST_ASSERT_TRUE(fw_version_is_newer("1.0.65535", "1.0.65536"));
    TEST_ASSERT_FALSE(fw_version_is_newer("1.0.0", "1.0.99999999999999999999"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_newer_patch_minor_major);
    RUN_TEST(test_same_is_not_newer);
    RUN_TEST(test_older_is_not_newer);
    RUN_TEST(test_numbers_not_strings);
    RUN_TEST(test_malformed_candidate_refused);
    RUN_TEST(test_malformed_running_refused);
    RUN_TEST(test_big_numbers);
    return UNITY_END();
}
