# Wii-TagV1

## Hardware pinout

![Schematic](Schematic.jpeg)

Firmware target: ESP32-C3 Super Mini. The OLED and MPU6050 share one I²C bus.

| Device | Device pin | ESP32-C3 pin | Notes |
|---|---|---|---|
| SSD1306 OLED | VCC | 3V3 | OLED I²C address `0x3C` |
| SSD1306 OLED | GND | GND | |
| SSD1306 OLED | SDA | GPIO4 | Shared I²C bus |
| SSD1306 OLED | SCL | GPIO5 | Shared I²C bus |
| MPU6050 | VCC | 3V3 | Check breakout voltage rating |
| MPU6050 | GND | GND | Common ground |
| MPU6050 | SDA | GPIO4 | Shared I²C bus |
| MPU6050 | SCL | GPIO5 | Shared I²C bus |
| Touch module | VCC | 3V3 | Use an active-high digital output |
| Touch module | GND | GND | |
| Touch module | OUT/SIG | GPIO3 | Internal pull-down; high means touched |
| Optional LED | Anode (+) | GPIO8 | Use a current-limiting resistor |
| Optional LED | Cathode (-) | GND | GPIO8 toggles every 500 ms |
| MAX98357A | BCLK | GPIO6 | I²S bit clock |
| MAX98357A | LRC/WS | GPIO7 | I²S word select |
| MAX98357A | DIN | GPIO10 | I²S audio data |
| MAX98357A | GND | GND | Common ground |
| MAX98357A | VIN | 5V | Use a supply supported by your breakout |
| MAX98357A | SD/EN | 3V3 | If exposed, hold high to enable the amplifier |
| Speaker | SPK+ / SPK- | MAX98357A outputs | Do not connect either speaker terminal to GND |
| Battery voltage divider midpoint | ADC input | GPIO1 | Use two 47 kΩ resistors; never connect the cell directly |

For a simple push button instead of a touch module, connect the button between
GPIO3 and 3V3. The firmware enables a pull-down, so pressing the button reads
high. Some ESP32-C3 Super Mini board variants have an onboard LED on GPIO8;
check your board before adding an external LED. Use common ground and ensure
the I²C bus has pull-ups on SDA and SCL (often present on breakout boards).

For 1S battery monitoring, connect cell B+ through a 47 kΩ resistor to GPIO1;
connect another 47 kΩ resistor from GPIO1 to GND/B-. Add a 100 nF capacitor
from GPIO1 to GND to stabilize the ADC reading. This halves the cell voltage
so a full 4.2 V battery produces about 2.1 V at GPIO1. The dashboard reports
voltage, not remaining battery percentage or runtime.
The serial monitor logs `BATTERY_LOG` with uptime and millivolts every
30 seconds, plus `BATTERY_LOW` at 3.50 V and `BATTERY_CRITICAL` at 3.30 V.
At critical voltage, the speaker plays three short beeps, repeating every five
minutes while the battery remains critical. The alert volume is capped at 90%.
These are warnings only; the firmware does not shut down the battery load.

The MPU6050 uses address `0x68` when AD0 is low and `0x69` when AD0 is high;
firmware checks both addresses.
At startup, the MAX98357A plays “Welcome, my name is WiiTag V1.”
To test the amplifier from a phone, open the device dashboard and select
**OTA & Info**. Set **Speaker Volume** (50–300%; saved on the ESP32), then tap
**Test Speaker** to start a continuous 1 kHz beep. Adjust the slider while it
plays and tap **Stop Test Beep** when finished; it also stops automatically
after 30 seconds.
The **OTA & Info** panel also shows uptime since the last boot; it is not a
battery-level estimate.

## Connect with a phone

1. Power the ESP32 and open the phone's Wi-Fi settings.
2. Join **`Wii-TagV1`** using password **`12345678`**.
3. If the phone warns that this Wi-Fi has no internet, choose **Stay connected**
   or the equivalent option.
4. Open **http://192.168.77.1** in the phone's browser.

The hotspot uses WPA2-PSK. This shared default password is intended for setup;
change it in firmware before distributing devices. The setup access point is
local and does not provide internet. Mobile data does not need to be disabled,
though a phone may automatically leave a Wi-Fi network without internet; disable
that auto-switch or choose to remain connected.

### Give the ESP32 internet through a phone hotspot

For the easiest setup, use two phones: one to provide the hotspot and another
to configure the ESP32.

1. Turn on the hotspot on the first phone.
2. Connect the second phone to **`Wii-TagV1`** and open
   **http://192.168.77.1**.
3. Open **Wi-Fi Setup**, scan for networks, select the hotspot name, enter its
   password, and choose **Save Wi-Fi & Connect**.
4. The ESP32 remains available at `192.168.77.1` and also joins the hotspot.
   The dashboard shows its router IP; the serial monitor reports
   `STA connected, IP=...`.

The phone providing the hotspot generally cannot join `Wii-TagV1` at the
same time. To open the ESP32 using its router IP, use a device connected to the
same hotspot. The setup address `192.168.77.1` remains available while the
ESP32's access point is running.

## Touch display

Hold the touch input on GPIO3 for 800 ms to show the clock, battery voltage,
uptime, and MPU6050 temperature. The clock shows seconds, synchronizes through
NTP when the ESP32 has internet access, uses UTC+7, and shows `--:--:--` until
synchronized. Battery voltage requires the GPIO1 divider described above.
Temperature is unavailable if the IMU is not detected. A short touch cycles
the eye theme.

## Build, flash, and serial monitor

Open the project in VS Code with PlatformIO and select the
`esp32-c3-devkitm-1` environment. PlatformIO commands are:

```text
pio run
pio run -t upload
pio device monitor
```

The serial monitor uses **115200 baud**.
