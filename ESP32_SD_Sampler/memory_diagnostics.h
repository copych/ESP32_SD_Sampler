#pragma once
// Control/setup only. Call while silent, never from rendering or refilling.
void samplerMemoryBegin();
void samplerMemoryReport(const char* stage);
const char* samplerMemoryRegion(const void* pointer);
