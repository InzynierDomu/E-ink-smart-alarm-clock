#include <gtest/gtest.h>

#include "../../src/update_manifest.h"

using namespace update_manifest;

namespace
{
const std::string hash64 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

std::string manifest(const std::string& version = "1.3.6", const std::string& url = "https://example.com/firmware.bin",
                     const std::string& size = "1555120", const std::string& sha = "")
{
  return "{\"version\":\"" + version + "\",\"url\":\"" + url + "\",\"size\":" + size + ",\"sha256\":\"" + (sha.empty() ? hash64 : sha) +
         "\",\"notes\":\"Nowe funkcje\"}";
}
} // namespace

TEST(UpdateVersion, ParsesPlainVersion)
{
  Version v;
  ASSERT_TRUE(parse_version("1.3.5", v));
  EXPECT_EQ(1, v.major);
  EXPECT_EQ(3, v.minor);
  EXPECT_EQ(5, v.patch);
}

TEST(UpdateVersion, IgnoresTextAfterThirdNumber)
{
  Version v;
  ASSERT_TRUE(parse_version("1.3.4-onecall6", v));
  EXPECT_EQ(4, v.patch);
}

TEST(UpdateVersion, RejectsNotVersions)
{
  Version v;
  EXPECT_FALSE(parse_version("", v));
  EXPECT_FALSE(parse_version("1.3", v));
  EXPECT_FALSE(parse_version("v1.3.5", v));
  EXPECT_FALSE(parse_version("1.3.5.1", v));
  EXPECT_FALSE(parse_version("1.3.5a", v));
  EXPECT_FALSE(parse_version("a.b.c", v));
}

TEST(UpdateVersion, ComparesNumbersNotText)
{
  EXPECT_TRUE(is_newer("1.3.5", "1.3.6"));
  EXPECT_TRUE(is_newer("1.3.9", "1.3.10"));
  EXPECT_TRUE(is_newer("1.9.0", "1.10.0"));
  EXPECT_TRUE(is_newer("1.3.5", "2.0.0"));
  EXPECT_FALSE(is_newer("1.3.5", "1.3.5"));
  EXPECT_FALSE(is_newer("1.3.5", "1.3.4"));
  EXPECT_FALSE(is_newer("1.3.5", "1.3.5-test")); // same numbers, nothing to install
}

TEST(UpdateVersion, InvalidVersionIsNeverNewer)
{
  EXPECT_FALSE(is_newer("1.3.5", "garbage"));
  EXPECT_FALSE(is_newer("garbage", "1.3.6"));
}

TEST(UpdateManifest, ReadsAllFields)
{
  Manifest m;
  ASSERT_EQ(Parse_error::none, parse(manifest(), m));
  EXPECT_EQ("1.3.6", m.version);
  EXPECT_EQ("https://example.com/firmware.bin", m.url);
  EXPECT_EQ(1555120u, m.size);
  EXPECT_EQ(hash64, m.sha256);
  EXPECT_EQ("Nowe funkcje", m.notes);
}

TEST(UpdateManifest, NotesAreOptional)
{
  Manifest m;
  const std::string json = "{\"version\":\"1.3.6\",\"url\":\"https://e.com/f.bin\",\"size\":1500000,\"sha256\":\"" + hash64 + "\"}";
  ASSERT_EQ(Parse_error::none, parse(json, m));
  EXPECT_TRUE(m.notes.empty());
}

TEST(UpdateManifest, ShaIsStoredInLowerCase)
{
  Manifest m;
  std::string upper = hash64;
  for (char& c : upper)
    if (c >= 'a' && c <= 'f')
      c = static_cast<char>(c - ('a' - 'A'));
  ASSERT_EQ(Parse_error::none, parse(manifest("1.3.6", "https://e.com/f.bin", "1555120", upper), m));
  EXPECT_EQ(hash64, m.sha256);
}

TEST(UpdateManifest, RefusesInvalidJson)
{
  Manifest m;
  EXPECT_EQ(Parse_error::invalid_json, parse("not json", m));
  EXPECT_EQ(Parse_error::invalid_json, parse("[1,2]", m));
  EXPECT_EQ(Parse_error::invalid_json, parse("", m));
}

TEST(UpdateManifest, RefusesMissingFields)
{
  Manifest m;
  EXPECT_EQ(Parse_error::missing_field, parse("{\"version\":\"1.3.6\"}", m));
  EXPECT_EQ(Parse_error::missing_field,
            parse("{\"version\":\"1.3.6\",\"url\":\"https://e.com/f\",\"size\":\"x\",\"sha256\":\"" + hash64 + "\"}", m));
}

TEST(UpdateManifest, RefusesBadValues)
{
  Manifest m;
  EXPECT_EQ(Parse_error::bad_version, parse(manifest("latest"), m));
  EXPECT_EQ(Parse_error::bad_url, parse(manifest("1.3.6", "http://example.com/firmware.bin"), m));
  EXPECT_EQ(Parse_error::bad_url, parse(manifest("1.3.6", "https://"), m));
  EXPECT_EQ(Parse_error::bad_size, parse(manifest("1.3.6", "https://e.com/f.bin", "100"), m));
  EXPECT_EQ(Parse_error::bad_size, parse(manifest("1.3.6", "https://e.com/f.bin", "99999999"), m));
  EXPECT_EQ(Parse_error::bad_sha256, parse(manifest("1.3.6", "https://e.com/f.bin", "1555120", "abc"), m));
  EXPECT_EQ(Parse_error::bad_sha256, parse(manifest("1.3.6", "https://e.com/f.bin", "1555120", std::string(64, 'g')), m));
}

TEST(UpdateManifest, RefusesTooLargeManifest)
{
  Manifest m;
  EXPECT_EQ(Parse_error::too_large, parse(std::string(5000, ' '), m));
}

TEST(UpdateManifest, FailureLeavesOutputUnchanged)
{
  Manifest m;
  m.version = "keep";
  EXPECT_NE(Parse_error::none, parse("{}", m));
  EXPECT_EQ("keep", m.version);
}

TEST(UpdateManifest, TruncatesLongNotes)
{
  Manifest m;
  std::string json = "{\"version\":\"1.3.6\",\"url\":\"https://e.com/f.bin\",\"size\":1500000,\"sha256\":\"" + hash64 +
                     "\",\"notes\":\"" + std::string(500, 'x') + "\"}";
  ASSERT_EQ(Parse_error::none, parse(json, m));
  EXPECT_EQ(200u, m.notes.size());
}
