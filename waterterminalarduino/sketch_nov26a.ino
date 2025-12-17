#include <driver/i2s.h>

#define I2S_WS 14       // LRCLK / WS
#define I2S_SD 32       // DOUT
#define I2S_SCK 15      // BCLK

#define I2S_PORT I2S_NUM_0

void setup() {
  Serial.begin(500000);        // HARUS 500000 untuk mode binary cepat
  delay(1000);

  i2s_install();
  i2s_setpin();
  i2s_start(I2S_PORT);
}

void loop() {
  int32_t sample32 = 0;
  size_t bytes_read = 0;

  // Baca data 32-bit dari mic
  i2s_read(I2S_PORT, &sample32, sizeof(sample32), &bytes_read, portMAX_DELAY);

  if (bytes_read > 0) {
    // Convert 32-bit I2S → 16-bit audio
    int16_t sample16 = sample32 >> 14;

    // Kirim RAW BINARY (2 byte per sample)
    Serial.write((uint8_t*)&sample16, sizeof(sample16));
  }
}

void i2s_install() {
  const i2s_config_t config = {
    .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
    .sample_rate = 16000,                   // SAMA dengan Python
    .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,   // WAJIB untuk INMP441
    .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,    // L/R mic → GND
    .communication_format = I2S_COMM_FORMAT_I2S_MSB,
    .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
    .dma_buf_count = 8,
    .dma_buf_len = 64,
    .use_apll = false
  };

  i2s_driver_install(I2S_PORT, &config, 0, NULL);
}

void i2s_setpin() {
  const i2s_pin_config_t pin_config = {
    .bck_io_num = I2S_SCK,
    .ws_io_num = I2S_WS,
    .data_out_num = -1,
    .data_in_num = I2S_SD
  };

  i2s_set_pin(I2S_PORT, &pin_config);
}
