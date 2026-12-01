# 05: The reply to `modem.send_at` in an automation

Category: **Component enhancements**. Title: `[modem] Make the reply to modem.send_at available to automations`

## Component name

modem

## Link to component documentation on our website

https://esphome.io/components/modem/

## Describe the enhancement

`modem.send_at` sends a command between the component's own steps and logs the reply, but an automation never sees the reply or whether it was OK. Reading anything from the module (a setting, its firmware, a SIM file, a cell's details) means parsing log lines, which isn't possible on the device.

Proposal: an `on_reply` automation on the action, with the reply text and the result:

```yaml
- modem.send_at:
    command: "AT+CNMP?"
    on_reply:
      - lambda: |-
          if (ok) ESP_LOGI("main", "Network mode: %s", reply.c_str());
```

The component already collects the reply into a buffer for the log, so this is handing it to the main loop the way the sensor readings are.

## Use cases

Checking a module's settings before changing them, reading the SIM's ICCID or the module's firmware version into a text sensor, diagnostics a sensor platform doesn't cover.

## Anything else?

Low priority for us: our bench configurations read the replies from the log for now.
