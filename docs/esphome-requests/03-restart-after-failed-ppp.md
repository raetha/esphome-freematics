# 03: Restart a module that keeps failing to start PPP

Category: **Component enhancements**. Title: `[modem] Restart the module after several failed attempts to start PPP`

Before posting: drive logs on ESPHome 2026.12 or later without `modem_supervisor`'s `restart_after_syncs`, showing the loop below and that a restart ends it. The loop was seen on 2026.11.0, before esphome/esphome#22816 reworked the recovery from CMUX and data mode.

## Component name

modem

## Link to component documentation on our website

https://esphome.io/components/modem/

## Describe the enhancement

After a dropped connection ("PPP error 9"), a SIM7070G answered every AT command but refused PPP: the component logged "Failed to enter PPP. Resetting modem", resynced, and failed the same way, until the device's next boot restarted the module. Each "Resetting modem" is a resync, not a restart of the module, so nothing in the loop changes the module's state.

Proposal: after a few failed PPP starts in a row (3, say), restart the module with `AT+CFUN=1,1`, with the same doubling wait between restarts as the restart for a SIM that never gets ready (esphome/esphome#23166). A successful connection resets the count.

## Use cases

An unattended device on cellular only: today it stays offline until `reboot_timeout` reboots the whole device, which doesn't restart a module that kept its power, or until someone switches it off and on.

## Anything else?

- Seen on a SIM7070G (Freematics ONE+ Model B), log of 2026-11-20 in raetha/esphome-freematics `docs/plan.md`.
- An external component (`modem_supervisor`'s `restart_after_syncs`) does this today.
