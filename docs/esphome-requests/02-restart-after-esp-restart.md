# 02: Restart a module the ESP32 restarted under

Category: **Component enhancements**. Title: `[modem] Option to restart the module at its first answer after an ESP32 restart it stayed on through`

Before posting: run it on ESPHome 2026.12 or later without `modem_supervisor`'s `restart_on_boot`. esphome/esphome#22816 changed how a module left in CMUX or data mode by an ESP32 restart is brought back, so the problem below may be gone; post only if it isn't, with that log.

## Component name

modem

## Link to component documentation on our website

https://esphome.io/components/modem/

## Describe the enhancement

When the ESP32 restarts (an OTA update, a crash, a watchdog) the module usually keeps its power and its state: a PPP session, CMUX, registration. The component recovers what it can (it exits CMUX, ends the session with CFUN=0), but a module can come out of it unable to start PPP again ("Failed to enter PPP. Resetting modem", over and over) until it's restarted (`AT+CFUN=1,1` or a power cycle).

Proposal: an option, off by default, that restarts the module with `AT+CFUN=1,1` at its first answer after an ESP32 restart it may have stayed on through: the reset reason is anything but power-on or a wake from deep sleep. Never after a power-on: a module restarted while it was still reading its SIM (a few seconds after it switched on) reported the SIM missing until its next restart.

```yaml
modem:
  restart_after_esp_restart: true
```

## Use cases

An unattended device that takes OTA updates: each update restarts the ESP32 under a running module, and the device should be online again a minute later without anyone switching it off and on.

## Anything else?

- Seen on a SIM7070G (Freematics ONE+ Model B) on ESPHome 2026.11; an external component (`modem_supervisor` in raetha/esphome-freematics) does this today.
- The restart costs about 20 to 40 s of reconnection after each ESP32 restart, which is why it's an option.
