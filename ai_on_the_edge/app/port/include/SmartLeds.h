// WS281x LED strips need ESP32 hardware. Same interface as the original SmartLeds, without output.
#pragma once
#include "esp_port.h"
#include <vector>
struct Rgb { uint8_t r = 0, g = 0, b = 0; };
enum LedType { LED_WS2812, LED_WS2812B, LED_SK6812, LED_WS2813 };
enum BufferType { SingleBuffer, DoubleBuffer };
class SmartLed {
public:
    SmartLed(LedType, int count, gpio_num_t, int = 0, BufferType = SingleBuffer) : leds(count) {}
    Rgb &operator[](int i) { return leds[i]; }
    void show() {}
    void wait() {}
private:
    std::vector<Rgb> leds;
};
