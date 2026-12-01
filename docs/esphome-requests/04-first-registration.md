# 04: Patience for a new SIM's first registration

Category: **Component enhancements**. Title: `[modem] Hold restarts and reboot_timeout while a new SIM registers for the first time`

Before posting: bench test 2 in raetha/esphome-freematics (`docs/bench-tests.md`), the first registration of a SIM made to look new, with the time it took.

## Component name

modem

## Link to component documentation on our website

https://esphome.io/components/modem/

## Describe the enhancement

A SIM's first registration can take far longer than later ones: with no network stored on the SIM, the module searches every band it's allowed, and a roaming SIM may be refused by several networks before one accepts it. Hologram, for one, says a new SIM's first registration can take up to an hour. Anything that restarts the module or the device in that time starts the search over:

- `reboot_timeout` (10 minutes by default) reboots the ESP32, and a module that kept its power through that loses nothing, but the board may power it down;
- a restart of the module (the SIM restart in #23166 doesn't apply, since a searching SIM is ready, but an external component's or a future one's would) starts the search afresh.

Proposal: the component notices a new SIM by its ICCID (`AT+CCID`), stored in flash after the first connection with it, and while a SIM it hasn't connected with is registering, holds `reboot_timeout` and its own restarts for up to a configurable time:

```yaml
modem:
  first_registration_timeout: 30min   # 0s: no hold
```

It would also expose the state (a condition, `modem.registering_new_sim`, say) so automations that sleep or switch the modem off can wait too.

## Use cases

A device shipped with a new SIM, or a SIM replaced in the field: it must stay on and searching until the network has accepted it once, which no automation can tell today.

## Anything else?

- Two new Hologram SIMs (roaming in the US) never registered in 50-minute drives while the module was restarted every 15 minutes by a watchdog; with the restarts held and the search limited to LTE-M, both registered in about a minute (raetha/esphome-freematics `docs/plan.md`, 2026-11-28 to 11-30).
- An external component (`modem_supervisor`'s `first_registration_wait`) does this today, keyed on a power-on instead of the ICCID.
