#include <Arduino.h>
#include "../../config.h"
#include "UsbMidiHost.h"
#if SAMPLER_USB_HOST
#include "MidiHostDescriptors.h"
#include "usb/usb_host.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"

// Based on ESP32 Audio Sugar's UsbMidiHost.cpp (2026-12-08), adapted to
// SD refill priority and the sampler's control-side MIDI handlers.
namespace SamplerUsbHost {
enum eState { STATE_WAITING, STATE_RECEIVING, STATE_CLOSING, STATES_COUNT };
static eState state=STATE_WAITING;
static usb_host_client_handle_t client=nullptr;
static usb_device_handle_t device=nullptr;
static usb_transfer_t* input=nullptr;
static TaskHandle_t owner=nullptr;
static InputEndpoint endpoint;
static PacketBatch batch;
static uint8_t pendingAddress=0;
static bool claimed=false, inFlight=false, installed=false, panicPending=false;
static uint32_t packets=0, decoded=0, ignored=0, errors=0, connections=0;
static uint32_t maxServiceUs=0, deferred=0;

static void closeSoon() { state=STATE_CLOSING; batch.clear(); panicPending=true; }
static void clientEvent(const usb_host_client_event_msg_t* event, void*) {
    if (event->event==USB_HOST_CLIENT_EVENT_NEW_DEV) {
        if (!pendingAddress) pendingAddress=event->new_dev.address;
    } else if (event->event==USB_HOST_CLIENT_EVENT_DEV_GONE && event->dev_gone.dev_hdl==device) closeSoon();
}
static void received(usb_transfer_t* transfer) {
    inFlight=false;
    if (state!=STATE_RECEIVING) return;
    const int count=transfer->actual_num_bytes;
    if (transfer->status!=USB_TRANSFER_STATUS_COMPLETED || count<0 || count>endpoint.packetSize ||
        !batch.accept(transfer->data_buffer,count)) { ++errors; closeSoon(); return; }
    packets+=uint32_t(count/4);
}
static void openDevice(uint8_t address) {
    usb_device_handle_t opened=nullptr;
    if (usb_host_device_open(client,address,&opened)!=ESP_OK) { ++errors; return; }
    device=opened;
    const usb_config_desc_t* config=nullptr;
    if (usb_host_get_active_config_descriptor(device,&config)!=ESP_OK || !config ||
        !findInput(reinterpret_cast<const uint8_t*>(config),config->wTotalLength,endpoint)) {
        ++ignored; state=STATE_CLOSING; return;
    }
    if (usb_host_interface_claim(client,device,endpoint.interfaceNumber,0)!=ESP_OK) {
        ++errors; state=STATE_CLOSING; return;
    }
    claimed=true;
    input->device_handle=device; input->bEndpointAddress=endpoint.address;
    input->num_bytes=endpoint.packetSize;
    state=STATE_RECEIVING; ++connections;
}
bool begin() {
    if (xPortGetCoreID()!=1) return false;
    if (installed) return client && owner==xTaskGetCurrentTaskHandle();
    usb_host_config_t config{}; config.intr_flags=ESP_INTR_FLAG_LEVEL1;
#if defined(CONFIG_IDF_TARGET_ESP32P4)
    // P4 has two independent OTG controllers; never rely on the S3's single-PHY default.
    config.peripheral_map=1u << SAMPLER_P4_USB_HOST_PORT;
#endif
    esp_err_t result=usb_host_install(&config);
    if (result!=ESP_OK) { ESP_LOGE("USBHOST","Install failed: %s",esp_err_to_name(result)); return false; }
    installed=true;
    usb_host_client_config_t clientConfig{};
    clientConfig.max_num_event_msg=5; clientConfig.async.client_event_callback=clientEvent;
    result=usb_host_client_register(&clientConfig,&client);
    if (result==ESP_OK) result=usb_host_transfer_alloc(64,0,&input);
    if (result!=ESP_OK) {
        ESP_LOGE("USBHOST","Client/buffer failed: %s",esp_err_to_name(result));
        if (client) { usb_host_client_deregister(client); client=nullptr; }
        usb_host_uninstall(); installed=false; return false;
    }
    owner=xTaskGetCurrentTaskHandle(); input->callback=received;
    ESP_LOGI("USBHOST","MIDI host ready on ControlTask/Core1; external 5V VBUS required");
#if defined(CONFIG_IDF_TARGET_ESP32P4)
    ESP_LOGI("USBHOST","P4 controller=%s (peripheral_map=%u)",
        SAMPLER_P4_USB_HOST_PORT==SAMPLER_USB_HOST_HIGH_SPEED ? "HS" : "FS",config.peripheral_map);
#endif
    return true;
}
void service(bool allowMaintenance) {
    if (!client || owner!=xTaskGetCurrentTaskHandle()) return;
    const uint32_t began=micros();
    uint32_t flags=0;
    esp_err_t result=usb_host_lib_handle_events(0,&flags);
    if (result!=ESP_OK && result!=ESP_ERR_TIMEOUT) ++errors;
    result=usb_host_client_handle_events(client,0);
    if (result!=ESP_OK && result!=ESP_ERR_TIMEOUT) ++errors;
    // Close/claim may block inside the stack. Defer while decoded slots need
    // service; panic itself is consumed immediately by the caller.
    if (!allowMaintenance) {
        if ((state==STATE_CLOSING && device) || (state==STATE_WAITING && pendingAddress && !panicPending)) ++deferred;
    } else {
        if (state==STATE_CLOSING && device) {
            if (inFlight) {
                if (usb_host_endpoint_halt(device,endpoint.address)!=ESP_OK) ++errors;
                if (usb_host_endpoint_flush(device,endpoint.address)!=ESP_OK) ++errors;
            } else {
                if (claimed) {
                    result=usb_host_interface_release(client,device,endpoint.interfaceNumber);
                    if (result==ESP_OK) claimed=false; else ++errors;
                }
                if (!claimed) {
                    result=usb_host_device_close(client,device);
                    if (result==ESP_OK) { device=nullptr; state=STATE_WAITING; } else ++errors;
                }
            }
        }
        if (state==STATE_WAITING && pendingAddress && !panicPending) {
            const uint8_t address=pendingAddress; pendingAddress=0; openDevice(address);
        }
    }
    if (state==STATE_RECEIVING && !inFlight && batch.empty() && !panicPending) {
        if (usb_host_transfer_submit(input)==ESP_OK) inFlight=true;
        else { ++errors; closeSoon(); }
    }
    const uint32_t elapsed=micros()-began;
    if (elapsed>maxServiceUs) maxServiceUs=elapsed;
}
bool next(Message& message) {
    if (state!=STATE_RECEIVING || panicPending || owner!=xTaskGetCurrentTaskHandle()) return false;
    if (!batch.next(message,RECEIVE_MIDI_CHAN,ignored)) return false;
    ++decoded; return true;
}
bool takePanic() { const bool result=panicPending; panicPending=false; return result; }
bool connected() { return state==STATE_RECEIVING; }
void report() {
    ESP_LOGI("USBHOST","state=%u connections=%lu packets=%lu decoded=%lu ignored=%lu errors=%lu max_service_us=%lu deferred=%lu",
        unsigned(state),(unsigned long)connections,(unsigned long)packets,(unsigned long)decoded,
        (unsigned long)ignored,(unsigned long)errors,(unsigned long)maxServiceUs,(unsigned long)deferred);
}
}
#endif
