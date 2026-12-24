# A question for Freematics: the co-processor's filter

Posted by the owner on 2026-12-23 as [stanleyhuangyc/Freematics#223](https://github.com/stanleyhuangyc/Freematics/issues/223); waiting for an answer.

**Title:** ONE+ Model B: requests on a 29-bit CAN car bring up an ESC warning, and only modules 0x10 and 0x11 are returned

> Car: 2023 Volvo XC60 Recharge (plug-in hybrid), ISO 15765-4, 29-bit IDs, 500 kbit/s. The co-processor answers `ATI` with `OBD2USART V1.4` and `ATZ` with `ELM327 v1.5`. I run my own firmware on the ESP32 and talk to the co-processor over its UART.
>
> **1. Dash warnings.** Three times, while the ONE+ was sending standard read-only requests (`0101`, `03` and the like, one at a time, 2 to 3 s apart), the car showed an ESC warning, and twice it left its electric mode by itself. Once it was parked. A BlueDriver sending the same requests has never done this. Volvo describes these symptoms with third-party devices on this model (TJ 36559).
>
> - What does the co-processor put on the bus at `ATZ`, `ATSP7` and with each request? Are requests padded to 8 bytes, and with what?
> - Which bit timing (sample point) does it use at 500 kbit/s?
> - Does it stay on the bus between requests, acknowledging frames? Is there a listen-only (silent) mode? `ATCSM1` answers `?`.
>
> **2. Missing answers.** At least eight modules answer a functional request: `18DAF110`, `11`, `14`, `18`, `2A`, `30`, `CA` and `CB` (seen with `ATM1` while the BlueDriver asked). When the ONE+ asks, it returns only `18DAF110` and `18DAF111`. `ATCF 18DAF100` with `ATCM 1FFFFF00`, and both set to 0, are accepted but change nothing.
>
> - Does the co-processor filter the answers, and can that be changed?
>
> **3. It stops answering.** After `ATCF 0` and `ATCM 0`, the second request got no reply at all, not even `NO DATA`, until `ATZ`. The same after a two-frame answer (`019A`).
>
> Is there a list of the commands it supports and of its firmware versions, and can its firmware be updated, or its source shared?

## A follow-up to post there (2026-12-24)

> I put a second ONE+ on the same port, only listening (`ATM1`), and found something that may matter for the first question. After the first OBD request, the co-processor sends `0100` to the functional address (`18DB33F1`) by itself whenever about 1.5 s pass without a request, and it goes on until I reset it: about 490 of them in 13 minutes, against about 80 of mine. Every module on the bus answers each one.
>
> - Is this a keep-alive in the co-processor's firmware? Can it be switched off, or is there a command that ends it without a reset?
> - A listening co-processor sometimes prints a byte as `27` or `34` in its `$MON` lines (about 130 of 22,000). Is that known?
