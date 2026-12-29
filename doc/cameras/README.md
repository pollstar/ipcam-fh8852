**English** | [Русский](README.ru.md)

# ST426 and ST515 cameras

Two SHIWOJIA outdoor PTZ cameras from AliExpress. The housings differ, inside is one platform:
`product=WS03T`, Fullhan FH8852V201 SoC, stock Tuya firmware. Bootloader, kernel and appfs of both
match byte for byte.

| | Camera 1: with side floodlights | Camera 2: dome |
|---|---|---|
| Photo | <img src="img/cam1-floodlight.jpg" width="260" alt="Camera 1"> | <img src="img/cam2-dome.jpg" width="300" alt="Camera 2"> |
| Model | 426-5M-TY-AG | ST-515-5M-TY-AG |
| Name in the project | `st426` | `st515` |
| Store | [1005009733837347](https://www.aliexpress.com/item/1005009733837347.html) | [1005009514618988](https://www.aliexpress.com/item/1005009514618988.html) |
| Claimed | "8MP" | "5MP" |
| **Actually** | **2 MP (1920×1080)** | **2 MP (1920×1080)** |

## Actual specifications

Obtained from the cameras themselves: U-Boot console, flash dumps, registers, the operation of our application.

| What | Value | Source |
|---|---|---|
| SoC | Fullhan FH8852V201, Cortex-A7 | `chipinfo` in U-Boot |
| RAM | 64 MB, 38400 KB given to the kernel | `chipinfo`, bootargs |
| Flash | SPI NOR BY25Q64AS, 8 MB | U-Boot, dump |
| Sensor | cv2003, MIPI 1 lane, **1920×1080** | ID `0x2004` read over I2C on one camera; on the other — from its settings |
| Video in stock | 2560×1440 + 640×480; 1440p is an **upscale** from 1080p | `ipcam.conf`, ISP registers, frame spectrum |
| Video in our application | H.264, 1920×1080, 25 fps | `ffprobe` |
| Encoder | H.264 and H.265 | `enc.ko` driver |
| Neural network | Fullhan accelerator, one class "person", input 512×288 | model analysis, run on the camera |
| Wi-Fi | AltoBeam atbm603x (USB), 2.4 and 5 GHz | a scan sees 2412 and 5180 MHz |
| Bluetooth | BLE 5.0 (same chip) | HCI response |
| Wired network | present, `eth0` | operation on the camera |
| Pan/tilt | stepper motors without a position sensor | `motor.ko`, `ptzprobe` |
| Light | IR and white, IR-cut, photoresistor | verified on the camera, except the sensor in darkness |
| Audio | microphone and speaker | verified in `vrec` |
| Memory card | microSD, verified with 125 GB, FAT32 for booting | U-Boot |

### How the cameras differ

Travel and directions are recorded in the factory `hw.conf`; `start.local.sh` itself takes the travel from there at startup.

| `hw.conf` key | `st426` (with floodlights) | `st515` (dome) |
|---|---|---|
| `max_ptz_horizontal_step` | 8000 | 2770 |
| `max_ptz_vertical_step` | 1200 | 1200 |
| `ptz_vertical_convert` | 0 | 1 |
| `hardware_change_lamp_mode` | 0 | 1 |

## Claimed and actual

| Claimed in the store | Actually |
|---|---|
| 8 MP / 5 MP | 2 MP sensor. It has no mode larger than 1080p, and an 8 MP frame would not fit into memory with the buffers |
| Wi-Fi 2.4 GHz only | The chip sees 5 GHz networks too |
| Human detection | Confirmed: the network runs on the camera itself |
| Two-way talk, colour and IR night shooting | Microphone, speaker, white light and IR are present |
| 4X digital zoom | Digital only, there is no optical one. Our application has no zoom |
| Card up to 128 GB | A 125 GB card (according to U-Boot) works |
| Pan 355°, tilt 90° | Not measured in degrees, the travel in steps is known |
| IP65 / IP66, 3.6 mm lens, 6 lamps each | Not checked. The seller themselves states the protection rating inconsistently |

## Store description

These are the seller's words, not verified data.

### Camera 1: 1005009733837347

**SHIWOJIA 8MP Tuya Smart Life: camera with a floodlight, AI motion detection, colour night
shooting, two-way audio, IP65.** Seller SecTec Official Store. Options: 3, 5 and 8 MP,
EU/UK/US/AU plug. Translated from the German version of the page, abridged:

- **Motion detection, light and sound.** The camera notices and follows a moving object, in the dark it
  switches on the floodlights and the sound alarm by itself and sends a notification to the phone.
- **Three night shooting modes:** IR, colour and "smart" (when a person appears the siren and the
  floodlight switch on). 6 floodlight and 6 IR lamps are hidden behind black glass and in the side projections.
- **Two-way audio:** built-in microphone and speaker, talk through the app.
- **IP66:** protection from water and dust, for a door, a passage, a garage.
- **Storage:** card up to 128 GB (not included) with continuous recording, or a cloud subscription.
- **Network:** the seller asks for at least 4 Mbit/s, for the cloud another 2 Mbit/s upload.

| Specification | Value in the listing |
|---|---|
| Model | 426-5M-TY-AG |
| Brand | SecTec |
| Resolution | 5 MP (8MP in the title) |
| Compression | H.264 |
| Lens | one, 3.6 mm |
| Zoom | digital, 4X |
| Connectivity | Wi-Fi 2.4 GHz |
| Protection | IP66 (IP65 in the title) |
| Memory card | 128 GB |
| Power | mains |
| Housing, mounting | plastic, wall-mounted, outdoor |
| App | Tuya / Smart Life, Alexa, Google Home |
| Features | human and motion detection, colour night shooting, floodlight |

<img src="img/cam1-ptz.jpg" width="380" alt="Camera 1: pan/tilt"> <img src="img/cam1-night.jpg" width="380" alt="Camera 1: night shooting">

### Camera 2: 1005009514618988

**SHIWOJIA Tuya Smart Life: 5 MP outdoor Wi-Fi camera, motion detection, two-way audio,
colour night shooting, works with Alexa, IP65.** Seller SecTec Official Store. Options: camera only
or with a 32/64/128 GB card, EU/UK/US/AU plug. Translated from the English version of the page, abridged:

- **Picture and night shooting:** "2K" and 5 MP, black-and-white mode (6 IR lamps) and colour mode (the
  floodlight switches on). Sees up to 5 m at night.
- **Motion detection:** when a person moves the Tuya app immediately sends a notification.
- **Audio and alarm:** two-way talk through the app, light and sound signalling.
- **Pan/tilt:** 355° horizontally and 90° vertically, controlled from the app.
- **IP66:** protection from water and dust. Several mounting methods.
- **Storage:** card up to 128 GB with round-the-clock recording, or cloud.
- **Network:** Wi-Fi 2.4 GHz only, 5 GHz is not supported.

| Specification | Value in the listing |
|---|---|
| Model | ST-515-5M-TY-AG |
| Resolution | 5 MP, "2K" |
| Lens | one, 3.6 mm |
| Zoom | digital, 4X |
| AI features | motion detection |
| Connectivity | Wi-Fi 2.4 GHz |
| Protection | IP66 (IP65 in the title) |
| Memory card | up to 128 GB |
| App | Tuya / Smart Life, Alexa, Google Home |

The table is assembled from the specifications, options and description: in the saved page the specification list
is not fully expanded.

<img src="img/cam2-ptz.jpg" width="380" alt="Camera 2: pan/tilt"> <img src="img/cam2-night.jpg" width="380" alt="Camera 2: night shooting">

The photos belong to the seller. The top two pictures are cropped, the advertising captions are removed from them.
