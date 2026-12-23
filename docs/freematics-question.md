# A question for Freematics: the co-processor's filter

An issue to open on [stanleyhuangyc/Freematics](https://github.com/stanleyhuangyc/Freematics/issues) if bench test 2 doesn't settle it. Fill in round 2 and 3's results first.

**Title:** ONE+ Model B: OBD answers only from modules 0x10 and 0x11 on a 29-bit CAN car

> On a 2023 Volvo XC60 (ISO 15765-4, 29-bit IDs, 500 kbit/s), a functional request such as `0101` or `03` is answered by at least eight modules: `18DAF110`, `11`, `14`, `18`, `2A`, `30`, `CA` and `CB`. I can see all of them with `ATM1` while another scan tool asks.
>
> When the ONE+ itself asks (`ATZ`, `ATE0`, `ATH1`, `ATSP7`, then `0101`), the co-processor returns only the answers from `18DAF110` and `18DAF111`. A fault code stored in `CB` is therefore never seen.
>
> - Does the co-processor filter the answers to a request, and to which IDs?
> - Do `ATCF` and `ATCM` apply to requests, or only to `ATM1`? (Tried: `<result of rounds 2 and 3>`)
> - Is there a list of the AT commands the co-processor supports, and of its firmware versions? Mine answers `<ATI's answer>`.
> - Can its firmware be updated by the user, or could you share its source?
> - Is there a listen-only (silent) mode for `ATM1`? `ATCSM1` answers `?`.
