#include <gtest/gtest.h>

#include "../../src/log_files.h"

TEST(Old_log_path_test, extension_stays_at_the_end)
{
  EXPECT_EQ("/logs.old.txt", old_log_path("/logs.txt"));
}

TEST(Old_log_path_test, only_the_last_dot_counts)
{
  EXPECT_EQ("/a.b.old.log", old_log_path("/a.b.log"));
}

TEST(Old_log_path_test, name_without_extension_gets_a_suffix)
{
  EXPECT_EQ("/logs.old", old_log_path("/logs"));
  EXPECT_EQ("/dir.d/logs.old", old_log_path("/dir.d/logs"));
}

TEST(Old_log_path_test, history_is_a_different_file)
{
  EXPECT_NE("/logs.txt", old_log_path("/logs.txt"));
}
