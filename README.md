# Low-cost self-healing smart grid demonstration

A bench model of a three-line distribution grid. It trips a faulty line, tries to close it again, and sends an alert.
The paper in this repository describes the design and the Random Forest classifier. The sketches here use fixed current thresholds; the classifier code is not in this repository.

| Sketch | Board | Job |
| --- | --- | --- |
| `Ang_proj_ESP_SLAV_121125.ino` | ESP32 | reads three current sensors, drives three relays, trips on overcurrent |
| `Ang_proj_ESP_MAS_181125.ino` | ESP8266 (ESP-12E) | links the ESP32 (ESP-NOW) and the STM32 (UART), uploads to ThingSpeak, sends WhatsApp alerts |
| `Ang_proj_STM_031125.ino` | STM32, Arduino core | decides when to trip and reclose, takes commands from the serial monitor |

## Set up

1. In the master sketch, fill in `ssid`, `pass`, `tsWriteKey`, `phone` and `apikey` on your own computer. Do not commit them.
2. Put the MAC address of the ESP32 in `slaveMAC` and that of the ESP8266 in `masterMAC`.
3. Set `ESPNOW_CHANNEL` in the slave sketch to your router's Wi-Fi channel. ESP-NOW fails if the two differ.
4. Set `limit1` to `limit3` (raw ADC counts) and `FAULT_THRESHOLD` for your sensors.

Pins: sensors 34, 35, 32; relays 25, 26, 27; fault switches 23 (line to ground) and 22 (line to line) on the ESP32. The STM32 uses PC10/PC11 at 9600 baud, wired to D1/D2 on the ESP8266.

## Serial commands (STM32, 115200 baud)

| Command | Effect |
| --- | --- |
| `1`, `2`, `3` | trip that line |
| `1R`, `2R`, `3R` | restore that line and clear its lockout |
| `4`, `4R` | trip or restore all lines |

## Reclosing

A tripped line stays open for 10 seconds, then closes. After three recloses without 60 fault-free seconds the line stays open until it is restored by hand.

## Limits

- This is a low-voltage teaching model. Do not connect it to mains.
- The ESP32 sketch needs Arduino core 3.3 or later. The ESP32 and ESP8266 sketches compile with the real board compilers; the STM32 sketch was checked against a stub of the Arduino API. This version has not been run on the boards yet.
