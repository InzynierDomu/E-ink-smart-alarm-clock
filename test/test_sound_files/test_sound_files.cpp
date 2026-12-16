#include <gtest/gtest.h>

#include "../../src/sound_files.h"

#include <vector>

using namespace sound_files;

namespace
{
void put_u16(std::vector<uint8_t>& v, uint16_t x)
{
  v.push_back(x & 0xFF);
  v.push_back(x >> 8);
}

void put_u32(std::vector<uint8_t>& v, uint32_t x)
{
  for (int i = 0; i < 4; ++i)
    v.push_back((x >> (8 * i)) & 0xFF);
}

void put_tag(std::vector<uint8_t>& v, const char* tag)
{
  for (int i = 0; i < 4; ++i)
    v.push_back(static_cast<uint8_t>(tag[i]));
}

/// Builds a canonical header; extra_chunk adds a LIST chunk of that many bytes before "data".
std::vector<uint8_t> make_wav(uint16_t format = 1, uint16_t channels = 2, uint32_t rate = 44100, uint16_t bits = 16,
                              uint32_t data_size = 1000, size_t extra_chunk = 0)
{
  std::vector<uint8_t> v;
  put_tag(v, "RIFF");
  put_u32(v, 36 + data_size);
  put_tag(v, "WAVE");
  put_tag(v, "fmt ");
  put_u32(v, 16);
  put_u16(v, format);
  put_u16(v, channels);
  put_u32(v, rate);
  put_u32(v, rate * channels * bits / 8);
  put_u16(v, channels * bits / 8);
  put_u16(v, bits);
  if (extra_chunk > 0)
  {
    put_tag(v, "LIST");
    put_u32(v, static_cast<uint32_t>(extra_chunk));
    v.insert(v.end(), extra_chunk, 'x');
    if (extra_chunk & 1U)
      v.push_back(0);
  }
  put_tag(v, "data");
  put_u32(v, data_size);
  return v;
}

Wav_check check(const std::vector<uint8_t>& v, Wav_info& info)
{
  return check_wav(v.data(), v.size(), info);
}
} // namespace

TEST(Sound_name_test, plain_name_is_kept)
{
  EXPECT_EQ("Dzwonek.wav", sanitize_name("Dzwonek.wav"));
  EXPECT_EQ("my sound (2).wav", sanitize_name("my sound (2).wav"));
}

TEST(Sound_name_test, extension_is_forced_to_lower_case)
{
  EXPECT_EQ("Alarm.wav", sanitize_name("Alarm.WAV"));
}

TEST(Sound_name_test, folders_are_removed)
{
  EXPECT_EQ("a.wav", sanitize_name("../../etc/a.wav"));
  EXPECT_EQ("a.wav", sanitize_name("C:\\Users\\x\\a.wav"));
}

TEST(Sound_name_test, unusual_characters_are_replaced)
{
  EXPECT_EQ("a_b_.wav", sanitize_name("a:b?.wav"));
  EXPECT_EQ("__.wav", sanitize_name("ć.wav")); // a UTF-8 letter is two bytes
}

TEST(Sound_name_test, other_extensions_are_rejected)
{
  EXPECT_EQ("", sanitize_name("song.mp3"));
  EXPECT_EQ("", sanitize_name("song.wav.exe"));
  EXPECT_EQ("", sanitize_name("song"));
}

TEST(Sound_name_test, empty_or_hidden_names_are_rejected)
{
  EXPECT_EQ("", sanitize_name(""));
  EXPECT_EQ("", sanitize_name(".wav"));
  EXPECT_EQ("", sanitize_name("   .wav"));
}

TEST(Sound_name_test, too_long_name_is_rejected)
{
  EXPECT_EQ("", sanitize_name(std::string(max_name_length, 'a') + ".wav"));
  EXPECT_NE("", sanitize_name(std::string(max_name_length - 4, 'a') + ".wav"));
}

TEST(Wav_check_test, stereo_44100_is_accepted)
{
  Wav_info info;
  EXPECT_EQ(Wav_check::ok, check(make_wav(), info));
  EXPECT_EQ(2, info.channels);
  EXPECT_EQ(44100u, info.sample_rate);
  EXPECT_EQ(44u, info.data_offset);
  EXPECT_EQ(1000u, info.data_size);
}

TEST(Wav_check_test, mono_and_other_rates_are_accepted)
{
  Wav_info info;
  EXPECT_EQ(Wav_check::ok, check(make_wav(1, 1, 22050), info));
  EXPECT_EQ(1, info.channels);
  EXPECT_EQ(22050u, info.sample_rate);
  EXPECT_EQ(Wav_check::ok, check(make_wav(1, 2, 48000), info));
  EXPECT_EQ(Wav_check::ok, check(make_wav(1, 2, 8000), info));
}

TEST(Wav_check_test, audio_data_is_found_after_extra_chunks)
{
  Wav_info info;
  EXPECT_EQ(Wav_check::ok, check(make_wav(1, 2, 44100, 16, 1000, 101), info));
  EXPECT_EQ(44u + 8u + 102u, info.data_offset); // odd chunk is padded
}

TEST(Wav_check_test, compressed_audio_is_rejected)
{
  Wav_info info;
  EXPECT_EQ(Wav_check::not_pcm, check(make_wav(2), info));
  EXPECT_EQ(Wav_check::not_pcm, check(make_wav(0x55), info));
}

TEST(Wav_check_test, only_16_bit_is_accepted)
{
  Wav_info info;
  EXPECT_EQ(Wav_check::bad_bits, check(make_wav(1, 2, 44100, 8), info));
  EXPECT_EQ(Wav_check::bad_bits, check(make_wav(1, 2, 44100, 24), info));
}

TEST(Wav_check_test, channels_and_rate_are_limited)
{
  Wav_info info;
  EXPECT_EQ(Wav_check::bad_channels, check(make_wav(1, 6), info));
  EXPECT_EQ(Wav_check::bad_rate, check(make_wav(1, 2, 96000), info));
  EXPECT_EQ(Wav_check::bad_rate, check(make_wav(1, 2, 4000), info));
}

TEST(Wav_check_test, not_a_wav_file_is_rejected)
{
  Wav_info info;
  const uint8_t mp3[] = {'I', 'D', '3', 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_EQ(Wav_check::not_wav, check_wav(mp3, sizeof(mp3), info));
  EXPECT_EQ(Wav_check::not_wav, check_wav(mp3, 4, info));
}

TEST(Wav_check_test, file_without_audio_is_rejected)
{
  Wav_info info;
  EXPECT_EQ(Wav_check::no_data, check(make_wav(1, 2, 44100, 16, 0), info));
  std::vector<uint8_t> cut = make_wav();
  cut.resize(36); // header ends before the data chunk
  EXPECT_EQ(Wav_check::no_data, check(cut, info));
}

TEST(Wav_check_test, chunk_size_overflow_does_not_loop)
{
  Wav_info info;
  std::vector<uint8_t> v = make_wav(1, 2, 44100, 16, 1000, 4);
  // make the LIST chunk claim the largest possible size
  const size_t list_size_pos = 36 + 4;
  for (int i = 0; i < 4; ++i)
    v[list_size_pos + i] = 0xFF;
  EXPECT_EQ(Wav_check::no_data, check(v, info));
}

TEST(Wav_check_test, every_result_has_a_description)
{
  for (uint8_t i = 0; i <= static_cast<uint8_t>(Wav_check::no_data); ++i)
    EXPECT_STRNE("", describe(static_cast<Wav_check>(i)));
}
