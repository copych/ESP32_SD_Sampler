 /*
* ESP32-S3 SD Sampler is a polyphonic music synthesizer, which can play PCM WAV samples directly from an SD (microSD) 
* card connected to an ESP32-S3 or ESP32-P4. One directory = one sample set. Plain text "sampler.ini" manages how samples 
* to be spread over the keyboard. The main difference, comparing to the projects available on the net, is that this 
* sampler WON'T try to preload all the stuff into the RAM/PSRAM to play it on demand. So it's not limited in this way 
* by the size of the memory chip and can take really huge (per-note true sampled multi-velocity several gigabytes) 
* sample sets. It only requires that the card is freshly formatted FAT32 and has no or very few bad blocks (actually 
* it requires that the WAV files are written with little or no fragmentation at all). On start it analyzes existing 
* file allocation table (FAT) and forms it's own sample lookup table to be able to access data immediately, using 
* SDMMC with a 4-bit wide bus.
*
*
* Libraries used:
* Fixed string library https://github.com/fatlab101/FixedString
* Arduino MIDI library https://github.com/FortySevenEffects/arduino_midi_library
* If you want to use RGB LEDs, then also FastLED library is needed https://github.com/FastLED/FastLED
*
* (c) Copych 2024, License: MIT https://github.com/copych/ESP32_S3_Sampler?tab=MIT-1-ov-file#readme
* 
* More info:
* https://github.com/copych/ESP32_S3_Sampler
*/

#pragma packed(64)
#pragma GCC optimize ("O2")

// Keep ESP_LOGx on the SDK console (including secondary USB Serial/JTAG).
// Arduino's alternate formatter allocates for long messages and can retain
// its UART mutex if that allocation fails, defeating low-memory diagnostics.
#ifndef USE_ESP_IDF_LOG
#define USE_ESP_IDF_LOG
#endif
#include <Arduino.h>
#include "config.h"
#include "misc.h"
#include "sdmmc.h"
#include <vector>
#include "sampler.h"
#include "patch_level.h"
#include "memory_diagnostics.h"
#include "src/usb_midi/UsbMidiHost.h"
#include "fx_rdx.h"
#include <MIDI.h>
#if SAMPLER_GUI
#include "gui/gui_core.h"
#endif


#ifdef RGB_LED
  #include "FastLED.h"
  CRGB leds[1];
#endif

//SET_LOOP_TASK_STACK_SIZE(80000);

// =============================================================== MIDI interfaces ===============================================================
#ifdef MIDI_USB_DEVICE
  #include "src/usbmidi/src/USB-MIDI.h"
  USBMIDI_CREATE_INSTANCE(0, MIDI_usbDev);
#endif

#ifdef MIDI_VIA_SERIAL

  struct CustomBaudRateSettings : public MIDI_NAMESPACE::DefaultSettings {
    static const long BaudRate = 115200;
    static const bool Use1ByteParsing = false;
  };

  MIDI_NAMESPACE::SerialMIDI<MIDI_PORT_TYPE, CustomBaudRateSettings> serialMIDI(MIDI_PORT);
  MIDI_NAMESPACE::MidiInterface<MIDI_NAMESPACE::SerialMIDI<MIDI_PORT_TYPE, CustomBaudRateSettings>> MIDI((MIDI_NAMESPACE::SerialMIDI<MIDI_PORT_TYPE, CustomBaudRateSettings>&)serialMIDI);

#endif

#ifdef MIDI_VIA_SERIAL2
// MIDI port on UART2,   pins 16 (RX) and 17 (TX) prohibited on ESP32, as they are used for PSRAM
struct Serial2MIDISettings : public midi::DefaultSettings {
  static const long BaudRate = 31250;
  static const int8_t RxPin  = MIDIRX_PIN;
  static const int8_t TxPin  = MIDITX_PIN;
  static const bool Use1ByteParsing = false;
};
MIDI_NAMESPACE::SerialMIDI<HardwareSerial> Serial2MIDI2(Serial2);
MIDI_NAMESPACE::MidiInterface<MIDI_NAMESPACE::SerialMIDI<HardwareSerial, Serial2MIDISettings>> MIDI2((MIDI_NAMESPACE::SerialMIDI<HardwareSerial, Serial2MIDISettings>&)Serial2MIDI2);
#endif


// =============================================================== MAIN oobjects ===============================================================
SDMMC_FAT32     Card;
SamplerEngine   Sampler;
RdxFxHost       Effects;

// =============================================================== GLOBALS ===============================================================
TaskHandle_t SynthTask = nullptr;
TaskHandle_t ControlTask = nullptr;
static volatile int DRAM_ATTR WORD_ALIGNED_ATTR out_buf_id = 0;
static volatile int DRAM_ATTR WORD_ALIGNED_ATTR gen_buf_id = 1;
static float DRAM_ATTR WORD_ALIGNED_ATTR sampler_l[DMA_BUF_LEN];     // sampler L buffer
static float DRAM_ATTR WORD_ALIGNED_ATTR sampler_r[DMA_BUF_LEN];     // sampler R buffer
static float DRAM_ATTR WORD_ALIGNED_ATTR mix_buf_l[DMA_BUF_LEN];     // mix L channel
static float DRAM_ATTR WORD_ALIGNED_ATTR mix_buf_r[DMA_BUF_LEN];     // mix R channel
static int16_t DRAM_ATTR WORD_ALIGNED_ATTR out_buf[DMA_BUF_LEN * 2];        // i2s L+R output buffer


// =============================================================== forward declarations ===============================================================
static  void mixer() ;
static  void IRAM_ATTR i2s_output();
static  void IRAM_ATTR sampler_generate_buf();

// =============================================================== PER CORE TASKS ===============================================================
static void IRAM_ATTR audio_task(void *userData) { // core 0 task
  // The stacks are allocated before loading a sampleset, while internal RAM is
  // still contiguous. Do not touch the sampler until setup has finished.
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  vTaskDelay(10);
  ESP_LOGI("","core 0 audio task run");
  vTaskDelay(20);
  volatile uint32_t WORD_ALIGNED_ATTR t1,t2,t3,t4;
  
  while (true) {
    PatchAudio.beginBlock();
    const uint32_t computeBegan = micros();
#ifdef DEBUG_CORE_TIME 
    t1=micros();
#endif

    sampler_generate_buf();
    
#ifdef DEBUG_CORE_TIME 
    t2=micros();
#endif

    mixer(); 
    const uint32_t computeUs = micros() - computeBegan;
    constexpr uint32_t blockBudgetUs = uint32_t(1000000ULL * DMA_BUF_LEN / SAMPLE_RATE);
    // Act before the deadline is actually missed; conversion and I2S service
    // still need part of the block period after synthesis and effects.
    if (computeUs * 100 >= blockBudgetUs * 95) Sampler.noteCpuPressure();
#if DEBUG_AUDIO_DIAGNOSTICS
    audio_debug::audio.mark(audio_debug::COMPUTE_US, computeUs);
    if (computeUs > blockBudgetUs)
      audio_debug::audio.mark(audio_debug::SLOW_BLOCK, computeUs);
#endif
    
#ifdef DEBUG_CORE_TIME 
    t3=micros();
#endif

    i2s_output();
    PatchAudio.endBlock(DMA_BUF_LEN);
    
#ifdef DEBUG_CORE_TIME 
    t4=micros();
    ESP_LOGI("","gen=%d, mix=%d, output=%d, total=%d", t2-t1, t3-t2, t4-t3, t4-t1);
#endif

  }
}
 
static void  IRAM_ATTR control_task(void *userData) { // core 1 task
#if SAMPLER_USB_HOST
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY); // setup reserved both task stacks
  // Register and service the USB client from this same task. Reserve its
  // internal buffers before sample metadata fragments the heap.
  if (!SamplerUsbHost::begin()) ESP_LOGE("USBHOST", "Host unavailable; sampler continues offline");
  xTaskNotifyGive(static_cast<TaskHandle_t>(userData));
#endif
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  byte hue=0;
  vTaskDelay(20);
  ESP_LOGI("","core 1 control task run");
  vTaskDelay(20);
  uint32_t WORD_ALIGNED_ATTR passby = 0;

  guiBegin(); // display, controls and state are owned exclusively by Core1

  while (true) { 
#if DEBUG_AUDIO_DIAGNOSTICS
    static uint32_t previousPass = micros();
    const uint32_t currentPass = micros(), gap = currentPass - previousPass;
    previousPass = currentPass;
    if (gap > 4000 && Sampler.getActiveVoices() > 0) {
      audio_debug::control.mark(audio_debug::CONTROL_GAP_US, gap);
      audio_debug::control.event(audio_debug::CONTROL_GAP_US, currentPass / 1000, 0, gap);
    }
#endif

    if (!patchLevelBusy()) {
      Sampler.updateAdaptivePolyphony();
      Sampler.freeSomeVoices();
    }
    
    patchLevelPoll();
    // Error/freeze handling takes priority over another SD transaction.
    // A held calibration must not wait on I/O while trying to stop its voices.
    if(patchLevelCanRefill()) Sampler.fillBuffer();

    #ifdef MIDI_VIA_SERIAL
      MIDI.read();
    #endif

    #ifdef MIDI_VIA_SERIAL2
      MIDI2.read();
    #endif
    
    #ifdef MIDI_USB_DEVICE
      MIDI_usbDev.read();
    #endif
    #if SAMPLER_USB_HOST
      pollUsbMidiHost();
    #endif
    
    passby++;

    guiPoll(); // inputs stay live; refill precedes throttled OLED tile transfers

    if (passby%256 == 0 ) { 
    
      processButtons();
      #ifdef DEBUG_STREAM_STATS
      static uint32_t lastStats = 0;
      // Serial logging can block longer than a voice buffer lasts on S3.
      // Keep cumulative counters, but print only during silence.
      if (!patchLevelBusy() && millis() - lastStats >= 5000 && Sampler.getActiveVoices() == 0) {
        Sampler.printStreamStats(); lastStats = millis();
        guiPrintStats();
        #if SAMPLER_USB_HOST
        SamplerUsbHost::report();
        #endif
      }
      #endif
      taskYIELD();
      
      #ifdef RGB_LED
      hue++;
      leds[0].setHue(hue); 
      FastLED.show(1);
      #endif
      
    //  ESP_LOGI("","Active voices %d of %d ", Sampler.getActiveVoices(), MAX_POLYPHONY);
    //  ESP_LOGI("","ControlTask unused stack size = %d bytes", uxTaskGetStackHighWaterMark(ControlTask));
    //  ESP_LOGI("","SynthTask unused stack size = %d bytes", uxTaskGetStackHighWaterMark(SynthTask));
    }
  }
}

// =============================================================== SETUP() ===============================================================
void setup() {
#if defined(CONFIG_IDF_TARGET_ESP32P4) && SAMPLER_USB_HOST && ARDUINO_USB_MODE && ARDUINO_USB_CDC_ON_BOOT
  // Independent Serial/JTAG PHY: initialize diagnostics on Core 1 before USB host.
  Serial.begin(115200);
  Serial.setDebugOutput(true);
#endif

#ifdef DEBUG_ON
  DEBUG_PORT.begin(115200);
#endif


#ifdef RGB_LED
  FastLED.addLeds<WS2812, RGB_LED, RGB>(leds, 1);
  FastLED.setBrightness(1);
  leds[0].setHue(HUE_RED); //green
  FastLED.show(1);
#endif
delay(800);

ESP_LOGI("","MIDI: INIT");
  MidiInit();
  samplerMemoryBegin();

#ifdef RGB_LED
  leds[0].setHue(HUE_PURPLE); //green
  FastLED.show(1);
#endif



ESP_LOGI("","CARD: BEGIN");
  Card.begin();

//Card.testReadSpeed(READ_BUF_SECTORS,2);

delay(100);

ESP_LOGI("","I2S: INIT");
  i2sInit();

ESP_LOGI("","FX: INIT");
  // Effects are optional: a PSRAM allocation failure leaves the sampler dry
  // instead of consuming internal RAM needed by the stream buffers.
  Effects.init();

  // Sample metadata and WAV parsing fragment the small internal-RAM heap. A
  // late 9 kB ControlTask allocation can then fail even when total free RAM is
  // sufficient. Reserve both task stacks now and keep the tasks asleep until
  // sampler setup is complete.
  const BaseType_t controlCreated = xTaskCreatePinnedToCore(
    control_task, "ControlTask", 9000, xTaskGetCurrentTaskHandle(), 5, &ControlTask, 1);
  const BaseType_t audioCreated = xTaskCreatePinnedToCore(
    audio_task, "SynthTask", 4000, NULL, 8, &SynthTask, 0);
  if (controlCreated != pdPASS || audioCreated != pdPASS) {
    ESP_LOGE("", "Task allocation failed: control=%ld audio=%ld free=%u largest=%u",
      long(controlCreated), long(audioCreated),
      unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
      unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    while (true) vTaskDelay(pdMS_TO_TICKS(1000));
  }


#if SAMPLER_USB_HOST
  xTaskNotifyGive(ControlTask); // host allocation starts after both stacks exist
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY); // ControlTask finished host allocation
#endif
//heap_caps_print_heap_info(MALLOC_CAP_8BIT || MALLOC_CAP_INTERNAL);
ESP_LOGI("","SAMPLER: INIT");
  Sampler.init(&Card);
  samplerMemoryReport("buffers_ready");
  
  // Unsupported/broken presets must not strand startup on a silent instrument.
  // Discovery is bounded to 64 entries; try each at most once, then keep UI live.
  bool instrumentLoaded = false;
  for (int id = 0; id < Sampler.getFolderCount(); ++id) {
    if (Sampler.setCurrentFolder(id)) { instrumentLoaded = true; break; }
  }
  if (!instrumentLoaded)
    ESP_LOGW("SAMPLER", "No playable preset; use the controls to select/retry");

  initButtons();
  samplerMemoryReport("setup_done"); // tasks still asleep; no logging over live notes

  xTaskNotifyGive(ControlTask);
  xTaskNotifyGive(SynthTask);
 
  c_major();

  vTaskDelay(100);

  ESP_LOGI("","Setup() DONE");
 // heap_caps_print_heap_info(MALLOC_CAP_8BIT );
 
#ifdef RGB_LED
  leds[0].setHue(HUE_GREEN); //green
  FastLED.show(1);
#endif
}


void loop() {
  // vTaskList has no output capacity argument; the former 800-byte array
  // could overflow as SDK/USB task counts changed. Setup already reported
  // bounded diagnostics before allowing either task to start playback.
  vTaskDelete(NULL);
}
