#include "memory_diagnostics.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_system.h"

namespace {
std::atomic<uint32_t> memoryFailedAllocations{0},memoryLastRequest{0},memoryLastCaps{0};
void IRAM_ATTR memoryAllocationFailed(size_t bytes,uint32_t caps,const char*) {
  // The SDK may invoke this from an ISR. Record only; no allocation, logging,
  // locks, formatting or task calls inside the callback.
  memoryLastRequest.store(uint32_t(bytes),std::memory_order_relaxed);
  memoryLastCaps.store(caps,std::memory_order_relaxed);
  memoryFailedAllocations.fetch_add(1,std::memory_order_relaxed);
}
const char* memoryResetName(esp_reset_reason_t reason) {
  switch(reason) {
    case ESP_RST_POWERON:return "power_on";
    case ESP_RST_SW:return "software";
    case ESP_RST_PANIC:return "panic";
    case ESP_RST_INT_WDT:return "interrupt_watchdog";
    case ESP_RST_TASK_WDT:return "task_watchdog";
    case ESP_RST_WDT:return "watchdog";
    case ESP_RST_BROWNOUT:return "brownout";
    default:return "other";
  }
}
}
const char* samplerMemoryRegion(const void* pointer) {
  return !pointer?"none":esp_ptr_external_ram(pointer)?"PSRAM":esp_ptr_internal(pointer)?"internal":"other";
}
void samplerMemoryBegin() {
  esp_log_level_set("*",ESP_LOG_INFO); // project Info calls require Core Debug Level=Info in the build
  const esp_err_t status=heap_caps_register_failed_alloc_callback(memoryAllocationFailed);
  const auto reset=esp_reset_reason();
  ESP_LOGI("MEM","build=memory-stability-1 %s %s reset=%u (%s) allocation_hook=%s",
      __DATE__,__TIME__,unsigned(reset),memoryResetName(reset),esp_err_to_name(status));
  samplerMemoryReport("boot");
}
void samplerMemoryReport(const char* stage) {
  constexpr uint32_t internal=MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  constexpr uint32_t external=MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  ESP_LOGI("MEM","%s internal: total=%u free=%u minimum=%u largest=%u",stage,
      unsigned(heap_caps_get_total_size(internal)),unsigned(heap_caps_get_free_size(internal)),
      unsigned(heap_caps_get_minimum_free_size(internal)),unsigned(heap_caps_get_largest_free_block(internal)));
  ESP_LOGI("MEM","%s PSRAM: total=%u free=%u minimum=%u largest=%u; DMA_largest=%u",stage,
      unsigned(heap_caps_get_total_size(external)),unsigned(heap_caps_get_free_size(external)),
      unsigned(heap_caps_get_minimum_free_size(external)),unsigned(heap_caps_get_largest_free_block(external)),
      unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)));
  ESP_LOGI("MEM","stack_spare_bytes: audio=%u control=%u; failed_allocs=%lu last_bytes=%lu last_caps=0x%lx",
      SynthTask?unsigned(uxTaskGetStackHighWaterMark(SynthTask)):0,
      ControlTask?unsigned(uxTaskGetStackHighWaterMark(ControlTask)):0,
      (unsigned long)memoryFailedAllocations.load(std::memory_order_relaxed),
      (unsigned long)memoryLastRequest.load(std::memory_order_relaxed),
      (unsigned long)memoryLastCaps.load(std::memory_order_relaxed));
}
