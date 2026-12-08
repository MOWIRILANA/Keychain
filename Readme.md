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

For a simple push button instead of a touch module, connect the button between
GPIO3 and 3V3. The firmware enables a pull-down, so pressing the button reads
high. Some ESP32-C3 Super Mini board variants have an onboard LED on GPIO8;
check your board before adding an external LED. Use common ground and ensure
the I²C bus has pull-ups on SDA and SCL (often present on breakout boards).

The MPU6050 uses address `0x68` when AD0 is low and `0x69` when AD0 is high;
firmware checks both addresses.

## Connect with a phone

1. Power the ESP32 and open the phone's Wi-Fi settings.
2. Join **`Wii-TagV1`** (open network by default).
3. If the phone warns that this Wi-Fi has no internet, choose **Stay connected**
   or the equivalent option.
4. Open **http://192.168.4.1** in the phone's browser.

The setup access point is local and does not provide internet. Mobile data does
not need to be disabled, though a phone may automatically leave a Wi-Fi network
without internet; disable that auto-switch or choose to remain connected.

### Give the ESP32 internet through a phone hotspot

For the easiest setup, use two phones: one to provide the hotspot and another
to configure the ESP32.

1. Turn on the hotspot on the first phone.
2. Connect the second phone to **`Wii-TagV1`** and open
   **http://192.168.4.1**.
3. Open **Wi-Fi Setup**, scan for networks, select the hotspot name, enter its
   password, and choose **Save Wi-Fi & Connect**.
4. The ESP32 remains available at `192.168.4.1` and also joins the hotspot.
   The dashboard shows its router IP; the serial monitor reports
   `STA connected, IP=...`.

The phone providing the hotspot generally cannot join `Wii-TagV1` at the
same time. To open the ESP32 using its router IP, use a device connected to the
same hotspot. The setup address `192.168.4.1` remains available while the
ESP32's access point is running.

## Touch display

Hold the touch input on GPIO3 for 800 ms to show the clock and MPU6050
temperature. A short touch cycles the eye theme. The clock synchronizes through
NTP when the ESP32 has internet access, uses UTC+7, and shows `--:--` until
synchronized. Temperature is unavailable if the IMU is not detected.

## Build, flash, and serial monitor

Open the project in VS Code with PlatformIO and select the
`esp32-c3-devkitm-1` environment. PlatformIO commands are:

```text
pio run
pio run -t upload
pio device monitor
```

The serial monitor uses **115200 baud**.
