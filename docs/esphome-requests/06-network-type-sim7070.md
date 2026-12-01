# 06: Network type shows HSPA on an LTE-M SIM7000/7070/7080

A bug report in esphome/esphome (form: "Report an issue with ESPHome"). Title: `[modem] network_type shows HSPA for LTE-M on SIM7000, SIM7070 and SIM7080`

Before posting: add the `network_type` text sensor to the dongle (a SIM7070G on LTE-M) and confirm it shows "HSPA" while connected; paste that log line below. The finding so far comes from reading the code and the module's AT manual.

## The problem

The modem's `network_type` text sensor reads `AT+CNSMOD?` and names the value with one table, the SIM7600's: 0 No service, 1 GSM, 2 GPRS, 3 EDGE, 4 WCDMA, 5 HSDPA, 6 HSUPA, 7 HSPA, 8 LTE. The SIM7000, SIM7070 and SIM7080 answer the same command with other values: 0 No service, 1 GSM, 3 EGPRS, 7 LTE M1, 9 LTE NB (SIM7080 Series AT Command Manual V1.02, AT+CNSMOD). So a SIM7070 on LTE-M shows "HSPA", and on NB-IoT "Unknown".

Expected: "LTE-M" (or "LTE M1") and "NB-IoT" on those models, by a table per model family.

## Which version of ESPHome has the issue?

2026.11.1 (and `dev` as of 2026-12-01)

## What type of installation are you using?

Home Assistant Add-on

## What platform are you using?

ESP32-IDF

## Component causing the issue

modem

## YAML Config

```yaml
modem:
  model: SIM7070
  apn: hologram
  rx_pin: GPIO35
  tx_pin: GPIO2

text_sensor:
  - platform: modem
    network_type:
      name: Network type
```

## Anything in the logs that might be useful for us?

(the dongle's log line with the sensor's state)

## Additional information

`modem_component.cpp` notes the table is the SIM7600 family's ("AT+CNSMOD values 0-8 on the SIM7600 family"). The SIM7000, SIM7070 and SIM7080 models are all LTE-M/NB-IoT modules with the same CNSMOD values.
