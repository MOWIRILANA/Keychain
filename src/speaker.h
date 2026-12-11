#ifndef SPEAKER_H
#define SPEAKER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#define SPEAKER_BCLK_GPIO GPIO_NUM_6
#define SPEAKER_WS_GPIO   GPIO_NUM_7
#define SPEAKER_DOUT_GPIO GPIO_NUM_10
#define SPEAKER_SAMPLE_RATE_HZ 16000
#define SPEAKER_FRAMES_PER_WRITE 128
#define SPEAKER_DMA_DESC_NUM 6
#define SPEAKER_DMA_FRAME_NUM 240
#define SPEAKER_DRAIN_FRAME_COUNT (SPEAKER_DMA_DESC_NUM * SPEAKER_DMA_FRAME_NUM)

extern const uint8_t _binary_welcome_wav_start[];
extern const uint8_t _binary_welcome_wav_end[];

static uint16_t speaker_read_le16(const uint8_t *data)
{
    return (uint16_t)data[0] | ((uint16_t)data[1] << 8);
}

static uint32_t speaker_read_le32(const uint8_t *data)
{
    return (uint32_t)data[0] |
           ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

static esp_err_t speaker_find_pcm(
    const uint8_t *wav,
    size_t wav_size,
    const uint8_t **pcm,
    size_t *pcm_size
)
{
    if (wav == NULL || pcm == NULL || pcm_size == NULL ||
        wav_size < 12 ||
        memcmp(wav, "RIFF", 4) != 0 ||
        memcmp(wav + 8, "WAVE", 4) != 0) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    uint16_t format = 0;
    uint16_t channels = 0;
    uint16_t bits_per_sample = 0;
    uint32_t sample_rate = 0;
    bool found_format = false;
    bool found_data = false;
    size_t offset = 12;

    while (offset <= wav_size && wav_size - offset >= 8) {
        const uint8_t *chunk = wav + offset;
        uint32_t chunk_size = speaker_read_le32(chunk + 4);
        size_t chunk_data_offset = offset + 8;
        if ((size_t)chunk_size > wav_size - chunk_data_offset) {
            return ESP_ERR_INVALID_RESPONSE;
        }

        if (memcmp(chunk, "fmt ", 4) == 0) {
            if (chunk_size < 16) {
                return ESP_ERR_INVALID_RESPONSE;
            }
            const uint8_t *fmt = wav + chunk_data_offset;
            format = speaker_read_le16(fmt);
            channels = speaker_read_le16(fmt + 2);
            sample_rate = speaker_read_le32(fmt + 4);
            bits_per_sample = speaker_read_le16(fmt + 14);
            found_format = true;
        } else if (memcmp(chunk, "data", 4) == 0) {
            *pcm = wav + chunk_data_offset;
            *pcm_size = chunk_size;
            found_data = true;
        }

        offset = chunk_data_offset + chunk_size + (chunk_size & 1U);
    }

    if (!found_format || !found_data) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (format != 1 || channels != 1 || bits_per_sample != 16 ||
        sample_rate != SPEAKER_SAMPLE_RATE_HZ || (*pcm_size & 1U) != 0) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    return ESP_OK;
}

static esp_err_t speaker_cleanup(
    i2s_chan_handle_t channel,
    bool enabled,
    esp_err_t result
)
{
    if (enabled) {
        esp_err_t cleanup_result = i2s_channel_disable(channel);
        if (result == ESP_OK && cleanup_result != ESP_OK) {
            result = cleanup_result;
        }
    }

    esp_err_t cleanup_result = i2s_del_channel(channel);
    if (result == ESP_OK && cleanup_result != ESP_OK) {
        result = cleanup_result;
    }
    return result;
}

static esp_err_t speaker_start_i2s(i2s_chan_handle_t *tx_channel)
{
    if (tx_channel == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *tx_channel = NULL;
    i2s_chan_config_t channel_config =
        I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    channel_config.dma_desc_num = SPEAKER_DMA_DESC_NUM;
    channel_config.dma_frame_num = SPEAKER_DMA_FRAME_NUM;
    esp_err_t result = i2s_new_channel(&channel_config, tx_channel, NULL);
    if (result != ESP_OK) {
        return result;
    }

    i2s_std_config_t std_config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SPEAKER_SAMPLE_RATE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_32BIT,
            I2S_SLOT_MODE_STEREO
        ),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = SPEAKER_BCLK_GPIO,
            .ws = SPEAKER_WS_GPIO,
            .dout = SPEAKER_DOUT_GPIO,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    result = i2s_channel_init_std_mode(*tx_channel, &std_config);
    if (result != ESP_OK) {
        return speaker_cleanup(*tx_channel, false, result);
    }

    result = i2s_channel_enable(*tx_channel);
    if (result != ESP_OK) {
        return speaker_cleanup(*tx_channel, false, result);
    }

    return ESP_OK;
}

static int32_t speaker_expand_sample(int16_t sample)
{
    return (int32_t)sample * 65536;
}

static int16_t speaker_compress_sample(int16_t sample, uint16_t volume_percent)
{
    const int32_t threshold = 5000;
    int32_t magnitude = sample < 0 ? -(int32_t)sample : sample;

    if (magnitude > threshold) {
        magnitude = threshold + (magnitude - threshold) / 5;
    }
    magnitude *= 3;
    magnitude = magnitude * volume_percent / 100;
    if (magnitude > 26000) {
        magnitude = 26000 + (magnitude - 26000) / 10;
    }
    if (magnitude > INT16_MAX) {
        magnitude = INT16_MAX;
    }

    return (int16_t)(sample < 0 ? -magnitude : magnitude);
}

static esp_err_t speaker_write_stereo(
    i2s_chan_handle_t tx_channel,
    const int32_t *samples,
    size_t frame_count
)
{
    const uint8_t *bytes = (const uint8_t *)samples;
    size_t block_size = frame_count * 2 * sizeof(samples[0]);
    size_t block_offset = 0;
    while (block_offset < block_size) {
        size_t bytes_written = 0;
        esp_err_t result = i2s_channel_write(
            tx_channel,
            bytes + block_offset,
            block_size - block_offset,
            &bytes_written,
            portMAX_DELAY
        );
        if (result != ESP_OK) {
            return result;
        }
        if (bytes_written == 0) {
            return ESP_FAIL;
        }
        block_offset += bytes_written;
    }

    return ESP_OK;
}

static esp_err_t speaker_drain(i2s_chan_handle_t tx_channel)
{
    int32_t silence[SPEAKER_FRAMES_PER_WRITE * 2] = {0};
    size_t frames_remaining = SPEAKER_DRAIN_FRAME_COUNT;

    while (frames_remaining > 0) {
        size_t frame_count = frames_remaining;
        if (frame_count > SPEAKER_FRAMES_PER_WRITE) {
            frame_count = SPEAKER_FRAMES_PER_WRITE;
        }

        esp_err_t result = speaker_write_stereo(
            tx_channel,
            silence,
            frame_count
        );
        if (result != ESP_OK) {
            return result;
        }
        frames_remaining -= frame_count;
    }

    return ESP_OK;
}

typedef struct {
    i2s_chan_handle_t tx_channel;
    size_t phase;
} speaker_test_tone_t;

static esp_err_t speaker_test_tone_start(speaker_test_tone_t *tone)
{
    if (tone == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    tone->tx_channel = NULL;
    tone->phase = 0;
    esp_err_t result = speaker_start_i2s(&tone->tx_channel);
    if (result != ESP_OK) {
        tone->tx_channel = NULL;
    }
    return result;
}

static esp_err_t speaker_test_tone_write(
    speaker_test_tone_t *tone,
    uint16_t volume_percent
)
{
    static const int16_t sine_wave[16] = {
        0, 2679, 4949, 6467, 7000, 6467, 4949, 2679,
        0, -2679, -4949, -6467, -7000, -6467, -4949, -2679,
    };

    if (tone == NULL || tone->tx_channel == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    int32_t stereo_samples[SPEAKER_FRAMES_PER_WRITE * 2];
    for (size_t i = 0; i < SPEAKER_FRAMES_PER_WRITE; i++) {
        int32_t sample =
            (int32_t)sine_wave[tone->phase] * volume_percent / 100;
        int32_t expanded_sample = sample * 65536;
        stereo_samples[i * 2] = expanded_sample;
        stereo_samples[i * 2 + 1] = expanded_sample;
        tone->phase = (tone->phase + 1) % 16;
    }

    return speaker_write_stereo(
        tone->tx_channel,
        stereo_samples,
        SPEAKER_FRAMES_PER_WRITE
    );
}

static esp_err_t speaker_test_tone_stop(speaker_test_tone_t *tone)
{
    if (tone == NULL || tone->tx_channel == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t result = speaker_drain(tone->tx_channel);
    result = speaker_cleanup(tone->tx_channel, true, result);
    tone->tx_channel = NULL;
    tone->phase = 0;
    return result;
}

static esp_err_t speaker_play_welcome(uint16_t volume_percent)
{
    const uint8_t *wav = _binary_welcome_wav_start;
    size_t wav_size = (size_t)(_binary_welcome_wav_end - _binary_welcome_wav_start);
    const uint8_t *pcm = NULL;
    size_t pcm_size = 0;
    esp_err_t result = speaker_find_pcm(wav, wav_size, &pcm, &pcm_size);
    if (result != ESP_OK) {
        return result;
    }

    i2s_chan_handle_t tx_channel;
    result = speaker_start_i2s(&tx_channel);
    if (result != ESP_OK) {
        return result;
    }

    int32_t stereo_samples[SPEAKER_FRAMES_PER_WRITE * 2];
    size_t sample_offset = 0;
    while (sample_offset < pcm_size) {
        size_t frame_count = (pcm_size - sample_offset) / 2;
        if (frame_count > SPEAKER_FRAMES_PER_WRITE) {
            frame_count = SPEAKER_FRAMES_PER_WRITE;
        }

        for (size_t i = 0; i < frame_count; i++) {
            uint16_t raw_sample = speaker_read_le16(pcm + sample_offset);
            int16_t sample = speaker_compress_sample(
                (int16_t)raw_sample,
                volume_percent
            );
            int32_t expanded_sample = speaker_expand_sample(sample);
            stereo_samples[i * 2] = expanded_sample;
            stereo_samples[i * 2 + 1] = expanded_sample;
            sample_offset += 2;
        }

        result = speaker_write_stereo(tx_channel, stereo_samples, frame_count);
        if (result != ESP_OK) {
            break;
        }
    }

    if (result == ESP_OK) {
        result = speaker_drain(tx_channel);
    }
    return speaker_cleanup(tx_channel, true, result);
}

#endif
