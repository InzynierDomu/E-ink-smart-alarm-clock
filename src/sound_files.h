/**
 * @file sound_files.h
 * @brief Rules for the user's own alarm sounds: safe file names and the check of the WAV header.
 *        No Arduino dependencies, so that it can be covered by unit tests on the computer.
 */

#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace sound_files
{
constexpr const char* folder = "/sounds"; ///< Folder with the user's sounds on the SD card.
constexpr size_t max_name_length = 40; ///< Longest accepted file name, with the extension.
constexpr size_t max_files = 10; ///< How many own sounds can be stored.
constexpr uint32_t max_file_size = 8UL * 1024UL * 1024UL; ///< Largest accepted file (about 45 s of CD quality).
constexpr uint32_t min_sample_rate = 8000; ///< Lowest accepted sample rate in Hz.
constexpr uint32_t max_sample_rate = 48000; ///< Highest accepted sample rate in Hz.
constexpr size_t header_scan_size = 1024; ///< How many leading bytes are searched for the WAV chunks (the playback buffer size).

/**
 * @brief Turns the name sent by the browser into a name that is safe to use on the SD card.
 *        Keeps only the file name (no folders), replaces unusual characters with '_' and forces the ".wav" extension in lower case.
 * @param raw Name as sent by the browser.
 * @return Safe name, or an empty string when nothing usable is left (not a .wav file, too long, empty).
 */
inline std::string sanitize_name(const std::string& raw)
{
  size_t start = raw.find_last_of("/\\");
  std::string name = (start == std::string::npos) ? raw : raw.substr(start + 1);

  const size_t dot = name.find_last_of('.');
  if (dot == std::string::npos || dot == 0)
    return "";
  std::string ext = name.substr(dot);
  for (char& c : ext)
    c = static_cast<char>((c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c);
  if (ext != ".wav")
    return "";

  std::string base;
  for (size_t i = 0; i < dot; ++i)
  {
    const char c = name[i];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == ' ' ||
                    c == '(' || c == ')';
    base += ok ? c : '_';
  }
  while (!base.empty() && base.front() == ' ')
    base.erase(base.begin());
  while (!base.empty() && base.back() == ' ')
    base.pop_back();
  if (base.empty())
    return "";

  name = base + ".wav";
  return name.size() > max_name_length ? "" : name;
}

/// Result of the WAV header check.
enum class Wav_check : uint8_t
{
  ok = 0,
  not_wav, ///< Not a RIFF/WAVE file or the header is cut.
  not_pcm, ///< Compressed audio (for example ADPCM or MP3 inside WAV).
  bad_bits, ///< Not 16 bits per sample.
  bad_channels, ///< Neither mono nor stereo.
  bad_rate, ///< Sample rate out of the accepted range.
  no_data, ///< No audio data chunk found at the beginning of the file.
};

/// Parameters of the audio data found in a WAV file.
struct Wav_info
{
  uint16_t channels = 0;
  uint32_t sample_rate = 0;
  uint32_t data_offset = 0; ///< Position of the first audio byte in the file.
  uint32_t data_size = 0; ///< Number of audio bytes declared in the header (may exceed the real file size).
};

namespace detail
{
inline uint16_t read_u16(const uint8_t* p)
{
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

inline uint32_t read_u32(const uint8_t* p)
{
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

inline bool same_tag(const uint8_t* p, const char* tag)
{
  return p[0] == static_cast<uint8_t>(tag[0]) && p[1] == static_cast<uint8_t>(tag[1]) && p[2] == static_cast<uint8_t>(tag[2]) &&
         p[3] == static_cast<uint8_t>(tag[3]);
}
} // namespace detail

/**
 * @brief Checks the beginning of a WAV file and finds where the audio data starts.
 *        Accepts uncompressed 16 bit PCM, mono or stereo, with a sample rate from 8 to 48 kHz.
 * @param buf Leading bytes of the file.
 * @param len Number of bytes in buf.
 * @param info Receives the parameters of the audio data when the result is ok.
 * @return Wav_check::ok or the first problem found.
 */
inline Wav_check check_wav(const uint8_t* buf, size_t len, Wav_info& info)
{
  if (len < 12 || !detail::same_tag(buf, "RIFF") || !detail::same_tag(buf + 8, "WAVE"))
    return Wav_check::not_wav;

  bool have_fmt = false;
  size_t pos = 12;
  while (pos + 8 <= len)
  {
    const uint8_t* chunk = buf + pos;
    const uint32_t size = detail::read_u32(chunk + 4);
    const size_t body = pos + 8;

    if (detail::same_tag(chunk, "fmt "))
    {
      if (size < 16 || body + 16 > len)
        return Wav_check::not_wav;
      uint16_t format = detail::read_u16(buf + body);
      if (format == 0xFFFE) // WAVE_FORMAT_EXTENSIBLE: the real format is the first 2 bytes of the sub-format GUID
      {
        if (size < 40 || body + 26 > len)
          return Wav_check::not_pcm;
        format = detail::read_u16(buf + body + 24);
      }
      if (format != 1)
        return Wav_check::not_pcm;
      info.channels = detail::read_u16(buf + body + 2);
      info.sample_rate = detail::read_u32(buf + body + 4);
      if (detail::read_u16(buf + body + 14) != 16)
        return Wav_check::bad_bits;
      if (info.channels != 1 && info.channels != 2)
        return Wav_check::bad_channels;
      if (info.sample_rate < min_sample_rate || info.sample_rate > max_sample_rate)
        return Wav_check::bad_rate;
      have_fmt = true;
    }
    else if (detail::same_tag(chunk, "data"))
    {
      if (!have_fmt)
        return Wav_check::not_wav;
      info.data_offset = static_cast<uint32_t>(body);
      info.data_size = size;
      return info.data_size > 0 ? Wav_check::ok : Wav_check::no_data;
    }

    const size_t next = body + size + (size & 1U); // chunks are padded to an even size
    if (next <= pos)
      break;
    pos = next;
  }
  return Wav_check::no_data;
}

/**
 * @brief Describes a failed check for the user (Polish, shown on the configuration page).
 * @param result Value returned by check_wav.
 */
inline const char* describe(Wav_check result)
{
  switch (result)
  {
    case Wav_check::ok:
      return "OK";
    case Wav_check::not_wav:
      return "To nie jest poprawny plik WAV.";
    case Wav_check::not_pcm:
      return "Plik WAV jest skompresowany. Zapisz go jako zwykły WAV (PCM, 16 bit).";
    case Wav_check::bad_bits:
      return "Plik musi mieć 16 bitów na próbkę (PCM 16 bit).";
    case Wav_check::bad_channels:
      return "Plik musi być mono albo stereo.";
    case Wav_check::bad_rate:
      return "Częstotliwość próbkowania musi być w zakresie 8000-48000 Hz.";
    case Wav_check::no_data:
      return "W pliku nie znaleziono dźwięku.";
  }
  return "";
}
} // namespace sound_files
