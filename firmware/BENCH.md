# Tommy firmware bench checklist

This checklist separates firmware checks from tests that need the two physical boards. A green PlatformIO build does not verify the wiring, display, touch sensor, lights, speaker or thermal response.

## Before powering the boards

1. Create local credential files from the examples. Keep the real Wi-Fi and EMQX credentials in these ignored files only:

   ```powershell
   Copy-Item firmware/include/secrets.example.h firmware/include/secrets.h
   Copy-Item firmware/io-board/include/secrets.example.h firmware/io-board/include/secrets.h
   ```

   Use the device MQTT login, port `8883`, and the same `DEVICE_ID` on both boards. The certificate is checked against the committed DigiCert roots; do not disable TLS verification.
2. Power the Waveshare tablet from its USB-C supply (at least 1 A). Power the I/O board and LED panel from a separate regulated 5 V, 3 A supply. Do not power the 8×8 panel from the tablet or the DevKit 3.3 V regulator.
3. Connect I/O board ground to the tablet ground. Keep the I/O panel's 5 V path protected by the 1.35 A PTC and its 1000 µF capacitor, as shown in the engineer's wiring reference.
4. For the three EXIO backup wires, connect tablet EXIO8 → I/O GPIO34, EXIO9 → GPIO36 and EXIO10 → GPIO12. GPIO34/36 are input-only and need external 10 kΩ pull-ups to 3.3 V. GPIO12 uses its internal pull-up; do not add an external pull-up because it is a boot strap pin. The board-to-board signal inputs are active low.

## Build and flash

Install PlatformIO on the development host separately; this repository does not install tools on the machine. From the repository root:

```powershell
pio test -d firmware -e native
pio run -d firmware -e esp32s3
pio run -d firmware/io-board -e esp32dev
pio run -d firmware -e esp32s3 -t upload
pio run -d firmware/io-board -e esp32dev -t upload
```

The equivalent upload commands from each project directory are `pio run -e esp32s3 -t upload` and `pio run -e esp32dev -t upload`. Open a 115200 baud serial monitor for diagnostics. On the I/O board, enter `status` to check the selected link, signal, GPIO34/36 and heartbeat edge. Enter `test` to run its nonblocking panel, relay and tone check.

On the tablet, startup prints the display/expander, touch address, TF-card and LittleFS status. Tap the screen to operate the timer. For the cable plan, send the same programme JSON over USB serial, one complete JSON object per line; Tommy replies with the protocol event. The serial commands `status` and `io` report connectivity and the latest I/O line. Enter `wifi` to open the `Tommy-Setup` access point, then join it and visit `http://192.168.4.1/` to save a network.

## Physical checks

Perform these checks with both boards powered and no speaker being timed:

1. **Tablet display:** confirm the 800×480 image fills the panel, is upright, has stable colours and is not shifted or flickering. The RGB panel clock is sourced from the engineer's 7C configuration; if the image is shifted or flickers, check the noted `pclk_idle_high` alternative and sync polarities in `board_config.h`.
2. **Touch:** tap each corner and each on-screen button. Confirm the target matches the finger and a held tap does not fire repeatedly. Record whether the GT911 was found at `0x5D` or `0x14`.
3. **TF card:** insert a known-good FAT-formatted card and confirm the firmware's startup diagnostic reports it. Meeting, action-log and result-queue storage uses the tablet's LittleFS partition; the TF card is a separate removable-card check.
4. **Tablet ↔ I/O link:** confirm the status shows ESP-NOW when both boards are on the same channel. Disable or move them off the shared Wi-Fi channel and confirm MQTT fallback when the broker is reachable. Confirm the tablet output uses the EXIO wire fallback if both radio paths are unavailable.
5. **EXIO backup:** with radios unavailable, verify heartbeat edges at GPIO12 and colour bits at GPIO34/GPIO36. Check `0` = dark, `1` = green, `2` = amber, `3` = red. Confirm overtime flashes red and loss of heartbeat goes dark. This is the sourced v0.3 mapping; an older tablet comment listed GPIO26/14/4 and is incorrect.
6. **Panel and lamps:** trigger the green, amber, red, overtime and disqualified signals. Check that green fills three rows, amber six, red the full panel, overtime pulses, and disqualified uses the red X pattern. Verify the room-light relay colours and that connection blue/white states do not switch a room-light relay. Signals must remain distinguishable without relying on colour.
7. **Buzzer and speaker:** run the self-test and one threshold transition. Check the short Timer reminder beep, speaker chime, and the screen's Sound setting. Confirm sound off suppresses reminders while the visual signal continues.
8. **Thermal protection:** read the DHT22 at room temperature; gently warm the sensor and confirm fan start near 35 °C, HOT limiting panel brightness to 50% near 45 °C, and CRITICAL turning the panel off near 55 °C. Confirm hysteresis, minimum fan run time, sensor-loss fail-safe and alarm relay. Do not bypass the thermal controller during testing.
9. **Offline timing and persistence:** load a programme, disconnect Wi-Fi and MQTT, then start a speech. Let it cross each threshold, pause/resume it, and stop it. Confirm the I/O panel keeps following the tablet clock, reboot recovery restores the exact action log, and the result remains queued until the site returns and acknowledges it.
10. **Reconnect without signal interruption:** while a speech runs, drop and restore Wi-Fi and broker access. Confirm the local clock, screen and I/O signal continue while reconnect attempts run, and the queued result is resent after reconnection.

## Still needs a real bench result

No physical result is recorded by a CI build. Record the board revision, card used, test date, pass/fail for each numbered item, and any observed pin, colour, touch, timing, storage or thermal issue here after testing. In particular, verify the three-wire EXIO polarity and 34/36/12 mapping on the actual wiring before relying on that fallback in a meeting.
