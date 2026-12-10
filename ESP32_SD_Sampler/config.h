#pragma once

//******************************************************* DEBUG **********************************************

//#define DEBUG_CORE_TIME
//#define C_MAJOR_ON_START                // play C major chord on startup (testing) and on folder change

//******************************************************* SYSTEM **********************************************
//#define BOARD_HAS_UART_CHIP
#define SAMPLE_RATE           44100       // audio output sampling rate

//#define MIDI_VIA_SERIAL                   // use this option to enable Hairless MIDI on Serial port @115200 baud (USB connector), THIS WILL BLOCK SERIAL DEBUGGING
//#define MIDI_VIA_SERIAL2                  // use this option if you want to operate by standard MIDI @31250baud, UART2 (Serial2), 
// S3 and P4 default to a directly attached MIDI controller.
// Set SAMPLER_USB_HOST=0 for the previous computer-connected MIDI device.
#ifndef SAMPLER_USB_HOST
  #if defined(CONFIG_IDF_TARGET_ESP32S3) || defined(CONFIG_IDF_TARGET_ESP32P4)
    #define SAMPLER_USB_HOST 1
  #else
    #define SAMPLER_USB_HOST 0
  #endif
#endif

// P4 SDK controller indices: 0 = dedicated HS PHY, 1 = FS OTG (normally GPIO26/27).
// Choose the controller wired to your board's host connector; no VBUS switch is guessed.
enum eSamplerUsbHostPort {
  SAMPLER_USB_HOST_HIGH_SPEED,
  SAMPLER_USB_HOST_FULL_SPEED,
  SAMPLER_USB_HOST_PORTS_COUNT
};
#ifndef SAMPLER_P4_USB_HOST_PORT
  #define SAMPLER_P4_USB_HOST_PORT SAMPLER_USB_HOST_HIGH_SPEED
#endif
#if !SAMPLER_USB_HOST
  #define MIDI_USB_DEVICE
#endif

#if SAMPLER_USB_HOST
  #if !defined(CONFIG_IDF_TARGET_ESP32S3) && !defined(CONFIG_IDF_TARGET_ESP32P4)
    #error "USB MIDI host requires ESP32-S3 or ESP32-P4"
  #endif
  #if ESP_ARDUINO_VERSION_MAJOR < 3
    #error "USB host requires Arduino ESP32 Core 3; verified with 3.3.12"
  #endif
  #if ARDUINO_RUNNING_CORE != 1 || ARDUINO_EVENT_RUNNING_CORE != 1
    #error "USB host requires Arduino and Events on Core 1"
  #endif
  #if defined(CONFIG_IDF_TARGET_ESP32S3)
    #if ARDUINO_USB_MODE != 0 || ARDUINO_USB_CDC_ON_BOOT || ARDUINO_USB_MSC_ON_BOOT || ARDUINO_USB_DFU_ON_BOOT
      #error "S3 USB host requires USB-OTG mode with CDC/MSC/DFU On Boot disabled"
    #endif
  #else
    static_assert(SAMPLER_P4_USB_HOST_PORT >= SAMPLER_USB_HOST_HIGH_SPEED &&
                  SAMPLER_P4_USB_HOST_PORT < SAMPLER_USB_HOST_PORTS_COUNT,
                  "Select a valid P4 USB host controller");
    #if ARDUINO_USB_MSC_ON_BOOT || ARDUINO_USB_DFU_ON_BOOT || (ARDUINO_USB_MODE == 0 && ARDUINO_USB_CDC_ON_BOOT)
      #error "P4 host: disable TinyUSB CDC/MSC/DFU On Boot; Hardware CDC/JTAG is allowed"
    #endif
  #endif
  #ifdef MIDI_USB_DEVICE
    #error "Native USB cannot run host and device modes together"
  #endif
#endif

#define RECEIVE_MIDI_CHAN     0
#if RECEIVE_MIDI_CHAN < 0 || RECEIVE_MIDI_CHAN > 16
  #error "RECEIVE_MIDI_CHAN must be 0 (omni) or 1..16"
#endif

// SH1106 128x64 GUI, serviced on Core1. Enable P4 GUI explicitly for its SPI OLED.
#ifndef SAMPLER_GUI
  #if defined(CONFIG_IDF_TARGET_ESP32S3)
    #define SAMPLER_GUI 1
  #else
    #define SAMPLER_GUI 0
  #endif
#endif
#if SAMPLER_GUI
  #ifndef GUI_OLED_SPI
    #if defined(CONFIG_IDF_TARGET_ESP32P4)
      #define GUI_OLED_SPI 1
    #else
      #define GUI_OLED_SPI 0
    #endif
  #endif
  #if defined(CONFIG_IDF_TARGET_ESP32P4)
    #if !GUI_OLED_SPI
      #error "The P4 GUI profile requires the seven-pin SPI SH1106"
    #endif
    #define GUI_SPI_SCK 18
    #define GUI_SPI_MOSI 19
    #define GUI_SPI_CS 4
    #define GUI_SPI_DC 5
    #define GUI_SPI_RESET 3
    #define GUI_SPI_HZ 4000000
    #define GUI_ENC_A 23
    #define GUI_ENC_B 22
    #define GUI_ENC_BUTTON 6
    #define GUI_PREV_BUTTON 9
    #define GUI_NEXT_BUTTON 10
    #define GUI_BACK_BUTTON 11
    #define GUI_PANIC_BUTTON -1 // hold Back for Panic; no fifth button on this board
    #define GUI_BACK_HOLD_PANIC 1
  #else
    #if GUI_OLED_SPI
      #error "Select a SPI OLED pin profile before enabling it on this target"
    #endif
    #if defined(MIDI_VIA_SERIAL2)
      #error "Default GUI SCL (9) conflicts with MIDI UART TX; select separate pins first"
    #endif
    #define GUI_SDA 8
    #define GUI_SCL 9
    #define GUI_OLED_ADDRESS 0x3C
    #define GUI_PREV_BUTTON 41
    #define GUI_NEXT_BUTTON 42
    #define GUI_BACK_BUTTON 2
    #define GUI_PANIC_BUTTON 1
    #define GUI_ENC_A 15
    #define GUI_ENC_B 16
    #define GUI_ENC_BUTTON 14
    #define GUI_BACK_HOLD_PANIC 0
  #endif
  #define GUI_ENCODER_DIRECTION 1 // change to -1 to reverse rotation
#endif

//******************************************************* FILESYSTEM **********************************************
#define INI_FILE              "sampler.ini"
#define ROOT_FOLDER           "/"         // only </> is supported yet

#ifdef CONFIG_IDF_TARGET_ESP32S3
  // The compact sample map recovered enough internal RAM for the same streaming
  // profile as P4: two 8-sector PCM buffers for each of 20 voices.
  #define READ_BUF_SECTORS      8
#elif defined CONFIG_IDF_TARGET_ESP32P4
  #define READ_BUF_SECTORS      8
#endif

//******************************************************* SAMPLER **********************************************
#ifdef CONFIG_IDF_TARGET_ESP32S3
  #define MAX_POLYPHONY         17
#elif defined CONFIG_IDF_TARGET_ESP32P4
  #define MAX_POLYPHONY         20
#endif
#define SACRIFY_VOICES        1           // voices used for smooth transisions to avoid clicks
#define MAX_SAME_NOTES        2           // number of voices allowed playing the same note
#ifndef SFZ_MAX_SAME_NOTES
#define SFZ_MAX_SAME_NOTES    MAX_SAME_NOTES // strict SFZ slot budget per key, including every tail/layer
#endif
#define MAX_PLAYBACK_SPEED   8.0f        // maximum source frames per output frame
#define DEBUG_STREAM_STATS                // Core1 refill latency, underruns and voice-steal counters
#define DEBUG_AUDIO_DIAGNOSTICS 1         // counters/events only; printed during silence
#define MAX_VELOCITY_LAYERS   16
#define MAX_NOTES_PER_GROUP   3           // exclusive groups: e.g. Closed hat, Pedal hat and Open hat -- only one of them can play at a time
#define MAX_GROUPS_CROSSES    1           // max possible exclusive groups interleaving (common is 1, meaning no interleavings)
#define MAX_DISTANCE_STRETCH  2           // max distance in semitones to search for an absent sample by changing speed of neighbour files
//#define ADSR_LIVE_UPDATE                  // if you set this param, the notes being played will get the updates along with CC changes (may produce some hisses)

//******************************************************* PINS **********************************************
#if defined(CONFIG_IDF_TARGET_ESP32S3)
  #define BUTTON1_GPIO 0
// ESP32 S3
 // #define RGB_LED         38      // RGB LED as a vital sign
  #define MIDIRX_PIN      4       // this pin is used for input when MIDI_VIA_SERIAL2 defined (note that default pin 17 won't work with PSRAM)
  #define MIDITX_PIN      9       // this pin will be used for output (not implemented yet) when MIDI_VIA_SERIAL2 defined
  #define I2S_BCLK_PIN    5       // I2S BIT CLOCK pin (BCL BCK CLK)
  #define I2S_DOUT_PIN    6       // to I2S DATA IN pin (DIN D DAT) 
  #define I2S_WCLK_PIN    7       // I2S WORD CLOCK pin (WCK WCL LCK)

  // ESP32-S3 allows using SD_MMC.setPins(SDMMC_CLK, SDMMC_CMD, SDMMC_D0, SDMMC_D1, SDMMC_D2, SDMMC_D3)
  /*
  // default SDMMC GPIOs for S3:
  #define SDMMC_CMD 35
  #define SDMMC_CLK 36
  #define SDMMC_D0  37
  #define SDMMC_D1  38
  #define SDMMC_D2  33
  #define SDMMC_D3  34
  */

  // TYPICAL dev board with two usb type-c connectors doesn't have GPIO 33 and 34
  /*
  #define SDMMC_CMD 3
  #define SDMMC_CLK 46 
  #define SDMMC_D0  9
  #define SDMMC_D1  10
  #define SDMMC_D2  11
  #define SDMMC_D3  12
  */

  // LOLIN S3 PRO for example has a microSD socket, but D1 and D2 are not connected,
  // so if you dare you may solder these ones to GPIOs of your choice (please, refer 
  // to the docs choosing GPIOs, as they may have been used by some device already)
  // https://www.wemos.cc/en/latest/_static/files/sch_s3_pro_v1.0.0.pdf
  // LOLIN S3 PRO version (S3 allows configuring these ones):
  // 
  // DON'T YOU set LOLIN S3 PRO as a target board in Arduino IDE, or you may have problems with MIDI. 
  // SET generic ESP32S3 Dev Module as your target
/*
  #define SDMMC_CMD 11  // LOLIN PCB hardlink
  #define SDMMC_CLK 12  // PCB hardlink
  #define SDMMC_D0  13  // PCB hardlink
  #define SDMMC_D1  18   // my choice //was 8 before
  #define SDMMC_D2  10  // my choice
  #define SDMMC_D3  46  // PCB hardlink
*/

// ESP32S3 allows almost any GPIOs for any particular needs
#define SDMMC_CMD 38
#define SDMMC_CLK 39
#define SDMMC_D0  10
#define SDMMC_D1  11
#define SDMMC_D2  12
#define SDMMC_D3  13


#elif defined(CONFIG_IDF_TARGET_ESP32P4)
  #define BUTTON1_GPIO -1 // P4 BOOT/GPIO35 is reserved; not an instrument control
  #define MIDIRX_PIN      15      // if USE_MIDI_STANDARD is selected as MIDI_IN, this pin receives MIDI messages
  #define MIDITX_PIN      14

  // ===================== I2S PINS ===================================================================================
  #define I2S_BCLK_PIN    48       // I2S BIT CLOCK pin (BCL BCK CLK)
  #define I2S_DOUT_PIN    47       // MCU Data Out: connect to periph. DATA IN (DIN D DAT)
  #define I2S_WCLK_PIN    46       // I2S WORD CLOCK pin (WCK WCL LCK)
  #define I2S_DIN_PIN     -1      // MCU Data In: connect to periph. DATA OUT (DOUT D SD)
  
  // ===================== SD MMC PINS ================================================================================
  // ESP32P4 SPI slot 0 is LOCKED to hardware pins, DON't change it unless you switch to SLOT 1
  // slot 0 defaults:
  #define SDMMC_D0  39
  #define SDMMC_D1  40
  #define SDMMC_D2  41
  #define SDMMC_D3  42
  #define SDMMC_CLK 43
  #define SDMMC_CMD 44
  

#elif defined(CONFIG_IDF_TARGET_ESP32)
// ESP32
  #define MIDIRX_PIN      22      // this pin is used for input when MIDI_VIA_SERIAL2 defined (note that default pin 17 won't work with PSRAM)
  #define MIDITX_PIN      23      // this pin will be used for output (not implemented yet) when MIDI_VIA_SERIAL2 defined
  #define I2S_BCLK_PIN    5       // I2S BIT CLOCK pin (BCL BCK CLK)
  #define I2S_DOUT_PIN    18      // to I2S DATA IN pin (DIN D DAT) 
  #define I2S_WCLK_PIN    19      // I2S WORD CLOCK pin (WCK WCL LCK)  

  // these pins require 10K pull-up, but if GPIO12 is pulled up on boot, we get a bootloop.
  // try using gpio_pullup_en(GPIO_NUM_12) or leave D2 as is 
  // GPIO2 pulled up probably won't let you switch to download mode, so disconnect it 
  // while uploading your sketch

  // General ESP32 (changing these pins is NOT possible)
  #define SDMMC_D0  2
  #define SDMMC_D1  4
  #define SDMMC_D2  12
  #define SDMMC_D3  13
  #define SDMMC_CLK 14
  #define SDMMC_CMD 15
#endif


#if ESP_ARDUINO_VERSION_MAJOR < 3
  #define BYTE_ALIGN 
#else
  #define BYTE_ALIGN 4,
#endif
