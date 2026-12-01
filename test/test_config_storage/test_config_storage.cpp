#include <gtest/gtest.h>

#include <map>
#include <string>

#include "../../src/config_storage.h"
#include "../../src/config_storage.cpp"

using config_storage::Source;

/// In-memory card with fault injection.
class Fake_fs : public Config_fs
{
  public:
  std::map<std::string, std::string> files;
  int ops_left = -1;          ///< number of modifying operations before the "power loss", -1 = unlimited
  bool garble_writes = false; ///< the card reports success but stores damaged data
  bool fail_writes = false;

  bool exists(const char* path) override
  {
    return files.count(path) > 0;
  }
  bool read(const char* path, std::string& out) override
  {
    if (!exists(path))
      return false;
    out = files[path];
    return true;
  }
  bool write(const char* path, const std::string& data) override
  {
    if (fail_writes || ops_left == 0)
      return false;
    if (ops_left > 0 && --ops_left == 0)
    {
      files[path] = data.substr(0, data.size() / 2); // interrupted in the middle
      return false;
    }
    files[path] = garble_writes ? data.substr(0, data.size() - 1) : data;
    return true;
  }
  bool remove(const char* path) override
  {
    if (!spend())
      return false;
    return files.erase(path) > 0;
  }
  bool rename(const char* from, const char* to) override
  {
    if (!spend() || !exists(from) || exists(to))
      return false;
    files[to] = files[from];
    files.erase(from);
    return true;
  }

  private:
  bool spend()
  {
    if (ops_left == 0)
      return false;
    if (ops_left > 0 && --ops_left == 0)
      return false;
    return true;
  }
};

static const std::string cfg_a = "{\"ssid\":\"a\",\"pass\":\"1\"}";
static const std::string cfg_b = "{\"ssid\":\"b\",\"pass\":\"2\"}";
static const std::string cfg_c = "{\"ssid\":\"c\",\"pass\":\"3\"}";

TEST(Config_storage_test, crc32_matches_reference_value)
{
  EXPECT_EQ(0xCBF43926u, config_storage::crc32("123456789"));
}

TEST(Config_storage_test, empty_card)
{
  Fake_fs fs;
  std::string out = "old";
  EXPECT_EQ(Source::no_file, config_storage::load(fs, out));
  EXPECT_TRUE(out.empty());
}

TEST(Config_storage_test, first_save_creates_primary_and_backup)
{
  Fake_fs fs;
  std::string out;
  ASSERT_TRUE(config_storage::save(fs, cfg_a));
  EXPECT_EQ(Source::primary, config_storage::load(fs, out));
  EXPECT_EQ(cfg_a, out);
  EXPECT_EQ(cfg_a, fs.files["/config.bak"]);
  EXPECT_FALSE(fs.exists("/config.tmp"));
}

TEST(Config_storage_test, previous_configuration_becomes_backup)
{
  Fake_fs fs;
  ASSERT_TRUE(config_storage::save(fs, cfg_a));
  ASSERT_TRUE(config_storage::save(fs, cfg_b));
  ASSERT_TRUE(config_storage::save(fs, cfg_c));
  EXPECT_EQ(cfg_c, fs.files["/config.json"]);
  EXPECT_EQ(cfg_b, fs.files["/config.bak"]);
}

TEST(Config_storage_test, hand_written_config_without_crc_is_accepted)
{
  Fake_fs fs;
  fs.files["/config.json"] = cfg_a;
  std::string out;
  EXPECT_EQ(Source::primary, config_storage::load(fs, out));
  EXPECT_EQ(cfg_a, out);
}

TEST(Config_storage_test, changed_but_parsable_file_falls_back_to_backup)
{
  Fake_fs fs;
  ASSERT_TRUE(config_storage::save(fs, cfg_a));
  ASSERT_TRUE(config_storage::save(fs, cfg_b));
  fs.files["/config.json"] = cfg_c; // crc no longer matches
  std::string out;
  EXPECT_EQ(Source::backup, config_storage::load(fs, out));
  EXPECT_EQ(cfg_a, out);
}

TEST(Config_storage_test, truncated_file_falls_back_to_backup)
{
  Fake_fs fs;
  ASSERT_TRUE(config_storage::save(fs, cfg_a));
  fs.files["/config.json"] = "{\"ssid\":";
  std::string out;
  EXPECT_EQ(Source::backup, config_storage::load(fs, out));
  EXPECT_EQ(cfg_a, out);
}

TEST(Config_storage_test, both_damaged_is_reported)
{
  Fake_fs fs;
  fs.files["/config.json"] = "garbage";
  fs.files["/config.bak"] = "";
  std::string out;
  EXPECT_EQ(Source::corrupted, config_storage::load(fs, out));
}

TEST(Config_storage_test, save_recovers_from_both_damaged)
{
  Fake_fs fs;
  fs.files["/config.json"] = "garbage";
  fs.files["/config.bak"] = "garbage";
  ASSERT_TRUE(config_storage::save(fs, cfg_a));
  std::string out;
  EXPECT_EQ(Source::primary, config_storage::load(fs, out));
  EXPECT_EQ(cfg_a, out);
  EXPECT_EQ(cfg_a, fs.files["/config.bak"]); // the damaged backup is replaced too
}

TEST(Config_storage_test, damaged_primary_does_not_overwrite_good_backup)
{
  Fake_fs fs;
  ASSERT_TRUE(config_storage::save(fs, cfg_a));
  fs.files["/config.json"] = "garbage";
  ASSERT_TRUE(config_storage::save(fs, cfg_b));
  EXPECT_EQ(cfg_a, fs.files["/config.bak"]);
  EXPECT_EQ(cfg_b, fs.files["/config.json"]);
}

TEST(Config_storage_test, card_storing_wrong_data_is_detected)
{
  Fake_fs fs;
  ASSERT_TRUE(config_storage::save(fs, cfg_a));
  fs.garble_writes = true;
  EXPECT_FALSE(config_storage::save(fs, cfg_b));
  std::string out;
  EXPECT_EQ(Source::primary, config_storage::load(fs, out));
  EXPECT_EQ(cfg_a, out);
}

TEST(Config_storage_test, write_failure_keeps_old_configuration)
{
  Fake_fs fs;
  ASSERT_TRUE(config_storage::save(fs, cfg_a));
  fs.fail_writes = true;
  EXPECT_FALSE(config_storage::save(fs, cfg_b));
  std::string out;
  EXPECT_EQ(Source::primary, config_storage::load(fs, out));
  EXPECT_EQ(cfg_a, out);
}

TEST(Config_storage_test, invalid_content_is_rejected)
{
  Fake_fs fs;
  EXPECT_FALSE(config_storage::save(fs, ""));
  EXPECT_FALSE(config_storage::save(fs, "[1,2]"));
  EXPECT_TRUE(fs.files.empty());
}

TEST(Config_storage_test, power_loss_at_any_step_leaves_old_or_new_configuration)
{
  for (int damaged = 0; damaged < 2; ++damaged)
  {
    for (int step = 1; step <= 12; ++step)
    {
      Fake_fs fs;
      ASSERT_TRUE(config_storage::save(fs, cfg_a));
      ASSERT_TRUE(config_storage::save(fs, cfg_b));
      if (damaged)
        fs.files["/config.json"] = "garbage";
      fs.ops_left = step;
      config_storage::save(fs, cfg_c);

      std::string out;
      const Source source = config_storage::load(fs, out);
      EXPECT_TRUE(source == Source::primary || source == Source::backup) << "step " << step << " damaged " << damaged;
      const std::string old_cfg = damaged ? cfg_a : cfg_b;
      EXPECT_TRUE(out == old_cfg || out == cfg_c || out == cfg_a) << "step " << step << ": " << out;
    }
  }
}

TEST(Config_storage_test, saving_twice_removes_old_data_from_backup)
{
  Fake_fs fs;
  ASSERT_TRUE(config_storage::save(fs, cfg_a));
  ASSERT_TRUE(config_storage::save(fs, cfg_b));
  ASSERT_TRUE(config_storage::save(fs, cfg_b));
  EXPECT_EQ(cfg_b, fs.files["/config.json"]);
  EXPECT_EQ(cfg_b, fs.files["/config.bak"]);
}

using config_storage::File_state;
using config_storage::Load_report;
using config_storage::Save_error;

TEST(Config_storage_report_test, fresh_save_reports_both_files_ok)
{
  Fake_fs fs;
  ASSERT_TRUE(config_storage::save(fs, cfg_a));
  std::string out;
  Load_report report;
  EXPECT_EQ(Source::primary, config_storage::load(fs, out, &report));
  EXPECT_EQ(cfg_a, out);
  EXPECT_EQ(File_state::ok, report.primary.state);
  EXPECT_EQ(File_state::ok, report.backup.state);
  EXPECT_EQ(cfg_a.size(), report.primary.size);
}

TEST(Config_storage_report_test, hand_written_file_without_backup)
{
  Fake_fs fs;
  fs.files["/config.json"] = cfg_a;
  std::string out;
  Load_report report;
  config_storage::load(fs, out, &report);
  EXPECT_EQ("config.json ok, no checksum (23 B), config.bak missing", config_storage::summary(report));
}

TEST(Config_storage_report_test, checksum_mismatch_is_named)
{
  Fake_fs fs;
  ASSERT_TRUE(config_storage::save(fs, cfg_a));
  fs.files["/config.json"] = cfg_c;
  std::string out;
  Load_report report;
  EXPECT_EQ(Source::backup, config_storage::load(fs, out, &report));
  EXPECT_EQ(cfg_a, out);
  EXPECT_EQ(File_state::checksum_mismatch, report.primary.state);
  EXPECT_EQ(File_state::ok, report.backup.state);
}

TEST(Config_storage_report_test, damaged_files_are_named)
{
  Fake_fs fs;
  fs.files["/config.json"] = "{\"ssid\":";
  std::string out;
  Load_report report;
  EXPECT_EQ(Source::corrupted, config_storage::load(fs, out, &report));
  EXPECT_EQ("config.json is not valid JSON (8 B), config.bak missing", config_storage::summary(report));
}

TEST(Config_storage_report_test, save_names_the_failed_step)
{
  Fake_fs fs;
  Save_error error = Save_error::final_rename;
  ASSERT_TRUE(config_storage::save(fs, cfg_a, &error));
  EXPECT_EQ(Save_error::none, error);

  EXPECT_FALSE(config_storage::save(fs, "[1]", &error));
  EXPECT_EQ(Save_error::invalid_content, error);

  fs.garble_writes = true;
  EXPECT_FALSE(config_storage::save(fs, cfg_b, &error));
  EXPECT_EQ(Save_error::temp_verify, error);

  fs.garble_writes = false;
  fs.fail_writes = true;
  EXPECT_FALSE(config_storage::save(fs, cfg_b, &error));
  EXPECT_EQ(Save_error::temp_write, error);
}

