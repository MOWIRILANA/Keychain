## Wiring schematic

Generic reference for an I²C display and a push button. Confirm the actual
board pin names and component voltage ratings before wiring.

```text
Microcontroller                 I²C display
3V3 (or rated VCC)  ──────────── VCC
GND                 ──────────── GND
I²C SDA             ──────────── SDA
I²C SCL             ──────────── SCL

Microcontroller                 Push button
GPIO input          ─────┬────── one terminal
						 └────── configure input pull-up
GND                 ──────────── other terminal
```

Use the board's documented I²C pins. Ensure the display is compatible with
the selected supply voltage.