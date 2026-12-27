# Adding a car

Any car from 2008 on that answers standard OBD-II requests works with `packages/obd-read.yaml` as it is: the dongle asks for the fuel level, odometer, fault codes and the rest. Some cars also broadcast much of that on the OBD port by themselves. With a file that says where (`packages/cars/`), the dongle listens for those, asks far less, and knows when the car is on.

One drive is enough to find out what your car does, and to write that file. No programming, and nothing to work out yourself.

## What you need

- A Freematics ONE+ Model B with an SD card in it, running this firmware (or ready to be installed).
- A drive of 15 minutes or more, some of it above 60 km/h (40 mph).
- A route and a destination you don't mind others seeing (below).

## Steps

1. **Install the capture at home.** Paste [examples/car-capture.yaml](../examples/car-capture.yaml) into your dongle's device in ESPHome Device Builder and install it. Keep a copy of your usual configuration: this one tracks nothing and reports nowhere.
2. **Before you set off,** let the dongle get a GPS fix near home: a minute or two outside. For a plug-in or electric car, note the big battery's charge on the dashboard, in percent.
3. **Drive.** It starts by itself more than 3 km from home, once the car has been on for 3 minutes.
4. **At your destination, stay parked with the car on for 4 minutes** (in P, ignition on). After a minute standing still it asks the car for its standard values, which takes about 80 seconds. Note the odometer and the battery's charge.
5. **Switch the car off and leave the dongle in for 5 minutes.** What goes quiet tells it how to know that the car is off.
6. **Take the SD card out** (or see below) and open a [Car support issue](https://github.com/raetha/esphome-freematics/issues/new?template=car.yml) with `car-capture.log` from it.
7. Install your usual configuration again.

A few minutes later a comment on the issue says what was found. When there's enough for a file, the comment has it, ready to paste into your configuration, and it comes with the next release for everyone else. If something is missing, it says what: change `capture_run` to a higher number, install, drive again, and edit the issue to attach the new file.

## What's in the file

It's a text file; read it before you post it. It has what the car broadcasts, which modules answer, the car's standard values, stored fault codes, and the GPS speed. It leaves out:

- the VIN's serial number and check digit (the maker, model and year stay)
- GPS positions, and everything heard within 2 km of where the dongle got its first fix after you installed the capture
- your Wi-Fi's name, and everything else in the usual log

**Some cars broadcast their own position,** in a form only its maker documents, and the capture can't always recognise it. So choose a route that says nothing about you: a store on the far side of town, rather than work. **GitHub doesn't delete an attached file:** once the car's file is in, the link is taken out of the issue, but anyone who kept it can still open it.

## Is it safe for the car?

It sends what any scan tool sends: standard, read-only requests, and only while the car stands still, about 20 of them. It writes nothing and clears no codes. On a Volvo plug-in hybrid from 2022, any request can bring up an "ESC" warning for a second or two ([vehicle-data.md](vehicle-data.md)). If a warning shows, note the time and put it in the issue.

## With your own configuration

Instead of the whole example, add `packages/car-capture.yaml` under `packages:`, after `sd-logs.yaml`, and `obd_bench` to the `components:` under `external_components:`. While it runs, that drive isn't recorded as a trip. With `sd-logs-upload.yaml`, `sd_upload_log: capture_log` under `substitutions:` makes Home Assistant's "Request log upload" fetch the capture rather than the log, so the card can stay in.

## How the file is written

[scripts/car_file.py](../scripts/car_file.py) does it, run by the [Car support workflow](../.github/workflows/car-support.yml), with no AI and nothing to configure. It tries each broadcast's bytes against what the same log says from elsewhere, and uses only what follows closely:

| Value | Held against | How sure |
| --- | --- | --- |
| Speed | The GPS speed, over the whole drive | Sure: hundreds of readings |
| Odometer | The car's own answer or the dashboard, and the distance driven | Sure |
| The VIN | The car's own answer | Certain |
| On or off | Heard all through the drive, and silent once it's off | Fairly sure: one switching off |
| Battery charge | The dashboard, before and after | Less sure: two points |

Tested on the drive of 2026-12-23 in the 2023 Volvo XC60 Recharge, it found the same bytes and scales as were worked out by hand. It only knows numbers with their highest byte first, on the two common 500 kbit/s buses, and a VIN broadcast laid out as Volvo does. Other cars may need a look by hand: `python3 scripts/car_file.py car-capture.log --issue issue.md --out result` runs it locally.
