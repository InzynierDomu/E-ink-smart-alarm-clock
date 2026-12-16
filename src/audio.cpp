/**
 * @file audio.cpp
 * @brief Implementation of WAV file playback over the I2S interface on ESP32.
 */

#include "audio.h"

#include "config.h"
#include "sound_files.h"

#include <SD.h>
#include <driver/i2s.h>
#include <freertos/semphr.h>

extern SemaphoreHandle_t g_sd_mutex;

/**
 * @brief Initializes the I2S driver with the current audio configuration.
 */
void Audio::setup()
{
  i2s_config_t i2s_config = {.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
                             .sample_rate = config.sample_rate,
                             .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
                             .channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT,
                             .communication_format = I2S_COMM_FORMAT_I2S,
                             .intr_alloc_flags = 0,
                             .dma_buf_count = 8,
                             .dma_buf_len = audio_buffer_size,
                             .use_apll = false};
  i2s_pin_config_t pin_config = {.bck_io_num = config::speaker_bck_pin,
                                 .ws_io_num = config::speaker_ws_pin,
                                 .data_out_num = config::speaker_dout_pin,
                                 .data_in_num = I2S_PIN_NO_CHANGE};
  i2s_driver_install(I2S_NUM_1, &i2s_config, 0, NULL);
  i2s_set_pin(I2S_NUM_1, &pin_config);
  current_rate = config.sample_rate;
}

/**
 * @brief Plays an audio file from the SD card over I2S with volume scaling applied.
 *        Plays the chosen own sound, or the default one when none is chosen or the chosen file cannot be opened.
 *        A WAV header is used to skip to the audio data and to set the sample rate; mono is played on both channels.
 *        A file without a readable header is played from its first byte at the configured sample rate.
 */
void Audio::play_audio()
{
  if (xSemaphoreTake(g_sd_mutex, pdMS_TO_TICKS(2000)) != pdTRUE)
  {
    last_error = Audio_error::mutex_timeout;
    return;
  }

  File audioFile;
  bool own_missing = false;
  if (sound_path.length() > 0)
  {
    audioFile = SD.open(sound_path, FILE_READ);
    own_missing = !audioFile;
  }
  if (!audioFile)
    audioFile = SD.open(config::audio_path, FILE_READ);
  if (!audioFile)
  {
    last_error = Audio_error::file_not_found;
    xSemaphoreGive(g_sd_mutex);
    return;
  }
  if (own_missing)
    last_error = Audio_error::own_sound_missing;

  int16_t buffer[audio_buffer_size]; // also used first to read the WAV header
  static_assert(sizeof(buffer) >= sound_files::header_scan_size, "the header must fit in the playback buffer");

  uint32_t rate = config.sample_rate;
  bool mono = false;
  uint32_t remaining = UINT32_MAX;
  sound_files::Wav_info info;
  const size_t head_bytes = audioFile.read((uint8_t*)buffer, sound_files::header_scan_size);
  if (sound_files::check_wav((const uint8_t*)buffer, head_bytes, info) == sound_files::Wav_check::ok)
  {
    rate = info.sample_rate;
    mono = info.channels == 1;
    const uint32_t file_left = audioFile.size() > info.data_offset ? audioFile.size() - info.data_offset : 0;
    remaining = info.data_size < file_left ? info.data_size : file_left;
    audioFile.seek(info.data_offset);
  }
  else
  {
    audioFile.seek(0);
  }

  if (rate != current_rate)
  {
    i2s_set_clk(I2S_NUM_1, rate, I2S_BITS_PER_SAMPLE_16BIT, I2S_CHANNEL_STEREO);
    current_rate = rate;
  }

  i2s_start(I2S_NUM_1);
  size_t bytesRead;
  const float volFactor = config.volume / 100.0f;
  const size_t chunk_bytes = mono ? audio_buffer_size : audio_buffer_size * sizeof(int16_t); // mono doubles when expanded

  while (remaining > 0 && audioFile.available() && !stop_requested)
  {
    const size_t want = remaining < chunk_bytes ? remaining : chunk_bytes;
    bytesRead = audioFile.read((uint8_t*)buffer, want);
    if (bytesRead == 0)
      break;
    remaining -= bytesRead;

    size_t samples = bytesRead / sizeof(int16_t);
    if (mono)
    {
      // spread backwards in the same buffer: sample i becomes the left and the right sample 2i, 2i+1
      for (size_t i = samples; i-- > 0;)
      {
        buffer[2 * i + 1] = buffer[i];
        buffer[2 * i] = buffer[i];
      }
      samples *= 2;
    }
    else if (samples % 2 != 0)
    {
      samples--; // never send half of a stereo frame
    }

    for (size_t i = 0; i < samples; i++)
    {
      int32_t sample = (int32_t)(buffer[i] * volFactor);
      buffer[i] = (int16_t)sample;
    }

    size_t written = 0;
    i2s_write(I2S_NUM_1, buffer, samples * sizeof(int16_t), &written, pdMS_TO_TICKS(500));
    vTaskDelay(1);
  }

  audioFile.close();
  i2s_stop(I2S_NUM_1);
  if (current_rate != config.sample_rate)
  {
    i2s_set_clk(I2S_NUM_1, config.sample_rate, I2S_BITS_PER_SAMPLE_16BIT, I2S_CHANNEL_STEREO);
    current_rate = config.sample_rate;
  }
  xSemaphoreGive(g_sd_mutex);
}

/**
 * @brief Chooses the sound played by the alarm. Waits for the SD card, so that it never changes during playback.
 * @param path Full path of a WAV file on the SD card, or an empty string for the default sound.
 * @return true when the choice was stored, false when the SD card stayed busy.
 */
bool Audio::set_sound(const String& path)
{
  if (g_sd_mutex == nullptr) // before the logger created the mutex nothing plays yet
  {
    sound_path = path;
    return true;
  }
  if (xSemaphoreTake(g_sd_mutex, pdMS_TO_TICKS(2000)) != pdTRUE)
    return false;
  sound_path = path;
  xSemaphoreGive(g_sd_mutex);
  return true;
}

/**
 * @brief Sets the audio configuration — sample rate and volume (range 1–100).
 * @param _config Reference to the structure with the new configuration.
 */
void Audio::set_config(Audio_config& _config)
{
  if (_config.sample_rate > 0)
    config.sample_rate = _config.sample_rate;
  if (_config.volume > 0)
    config.volume = (_config.volume > 100) ? 100 : _config.volume;
}

/**
 * @brief Copies the current audio configuration into the provided structure.
 * @param _config Reference to the structure that will receive the configuration.
 */
void Audio::get_config(Audio_config& _config)
{
  _config = config;
}

/**
 * @brief Requests audio playback to stop.
 */
void Audio::stop()
{
  stop_requested = true;
}

/**
 * @brief Allows audio playback to proceed by clearing the stop flag.
 */
void Audio::start()
{
  stop_requested = false;
  last_error = Audio_error::none;
}

Audio_error Audio::take_last_error()
{
  Audio_error err = last_error;
  last_error = Audio_error::none;
  return err;
}

/**
 * @brief Blocks until the audio task has released the SD mutex (i.e. finished the current file read).
 */
void Audio::wait_until_idle()
{
  if (xSemaphoreTake(g_sd_mutex, pdMS_TO_TICKS(1000)) == pdTRUE)
    xSemaphoreGive(g_sd_mutex);
}
