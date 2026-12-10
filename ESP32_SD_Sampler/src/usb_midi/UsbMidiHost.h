#pragma once
#include "MidiHostProtocol.h"

namespace SamplerUsbHost {
#if SAMPLER_USB_HOST
bool begin(); // ControlTask/Core1 only; before loading sample metadata
void service(bool allowMaintenance); // all SDK calls stay in this same task
bool next(Message& message);
bool takePanic();
bool connected();
void report(); // caller prints only during sampler silence
#endif
}
