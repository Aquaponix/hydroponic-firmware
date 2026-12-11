#pragma once
#include "setting.h"
#include <stdint.h>

namespace pins {
// Nomor fisik mengikuti soket DevKit 38 pin U2 pada PCB 100x100.
// Fisik | GPIO / nama | sambungan / fungsi
//  1   | VIN         | +5 V teregulasi LM2596
//  2   | 11 CMD      | SPI FLASH INTERNAL: jangan pinMode/digitalWrite
//  3   | 10 SD3      | SPI FLASH INTERNAL: jangan digunakan
//  4   |  9 SD2      | SPI FLASH INTERNAL: jangan digunakan
//  5   | 13          | R8, J11.5, output cadangan selalu OFF
//  6   | GND         | ground
//  7   | 12 MTDI     | NC / strapping: jangan konfigurasi
//  8   | 14          | NC
//  9   | 27          | R7, J11.4, output cadangan selalu OFF
// 10   | 26          | R6, J11.3, output cadangan selalu OFF
// 11   | 25          | R5, J11.2, sirkulasi utama
// 12   | 33          | NC
// 13   | 32 ADC1_CH4 | ANALOG1 J8.1, input cadangan tidak dibaca
// 14   | 35 ADC1_CH7 | Net TDS J3 juga ke ADS1115 A1; GPIO tidak dibaca firmware utama
// 15   | 34 ADC1_CH6 | Net pH J2 juga ke ADS1115 A0; GPIO tidak dibaca firmware utama
// 16   | 39 ADC1_CH3 | ANALOG3 J8.3, input only cadangan
// 17   | 36 ADC1_CH0 | ANALOG2 J8.2, input only cadangan
// 18   | EN          | reset/enable internal, tidak dikontrol firmware
// 19   | 3V3         | suplai J3/J4/U3 LV/C7/C8/J9
// 20   | GND         | ground
// 21   | 23          | NC / MOSI
// 22   | 22          | SCL J7 melalui level shifter U3
// 23   |  1 TX0      | Serial debug/flashing
// 24   |  3 RX0      | Serial debug/flashing
// 25   | 21          | SDA J7 melalui level shifter U3
// 26   | GND         | ground
// 27   | 19          | R4 nutrisi B, J5.5
// 28   | 18          | R3 nutrisi A, J5.4
// 29   |  5          | NC / strapping
// 30   | 17          | R2 pH Down, J5.3
// 31   | 16          | R1 pH Up, J5.2
// 32   |  4          | DHT22 J4, pull-up eksternal R3=4.7k ke 3.3 V
// 33   |  0          | NC / boot strapping
// 34   |  2          | NC / LED onboard / strapping
// 35   | 15          | NC / strapping
// 36   |  8 SD1      | SPI FLASH INTERNAL: jangan digunakan
// 37   |  7 SD0      | SPI FLASH INTERNAL: jangan digunakan
// 38   |  6 CLK      | SPI FLASH INTERNAL: jangan digunakan
// J5 : +5V, R1, R2, R3, R4, GND (pin 1..6).
// J11: +5V, R5, R6, R7, R8, GND (pin 1..6).
constexpr uint8_t ANALOG_SPARE[3] = {32, 36, 39};
constexpr uint8_t NC[8] = {12, 14, 33, 23, 5, 0, 2, 15};
constexpr uint8_t FLASH_RESERVED[6] = {11, 10, 9, 8, 7, 6};
constexpr uint8_t UART_TX = 1, UART_RX = 3;
}
