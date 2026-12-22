# Bubo

[![ESP32-S3](https://img.shields.io/badge/ESP32--S3-Arduino-E7352C)](https://github.com/espressif/arduino-esp32) [![PlatformIO](https://img.shields.io/badge/Built_with-PlatformIO-F5822A)](https://platformio.org/) [![MakerWorld](https://img.shields.io/badge/Models-MakerWorld-00AE42)](https://makerworld.com/en/models/3817564-bubo-desk-companion-robot) [![GitHub Pages](https://img.shields.io/badge/Phone_app-GitHub_Pages-222222)](docs) [![License: MIT](https://img.shields.io/badge/License-MIT-yellow)](LICENSE)

Bubo is a desk companion robot built around an ESP32-S3 with a 2.8" display. It shows animated eyes, the time, the weather and a calendar, runs a pomodoro timer, displays the song playing on Spotify, and receives encrypted text and voice notes sent from a companion phone app.

Bubo is controlled through a capacitive touch pad inside the head, which recognises taps, caresses, long presses and a hand approaching. Between 23:30 and 09:00 it switches to a night mode and works as a steady warm white night light. The head also takes magnetically attached hats, which are currently being designed.

Bubo is still in active development, and more features are on the way.

<p>
  <img src="images/bubo.png" alt="Bubo render with the glowing base" height="420">
  <img src="images/exploded_parts.png" alt="Exploded view with the board, speaker and LED ring" height="420">
</p>

<p>
  <img src="images/screens/page_bubo.png" alt="Eyes" width="160">
  <img src="images/screens/page_clock.png" alt="Clock" width="160">
  <img src="images/screens/page_weather.png" alt="Weather" width="160">
  <img src="images/screens/page_calendar.png" alt="Calendar" width="160">
  <img src="images/screens/page_simple.png" alt="Simple" width="160">
</p>

Photos of the finished robot will be added to `images/photos/`. The 3D models are available on [MakerWorld](https://makerworld.com/en/models/3817564-bubo-desk-companion-robot).

## Features

### Pages

A single tap moves to the next page. The last page shown is restored after a restart.

| Page | Content |
|---|---|
| Bubo | Large animated eyes that blink, glance around and change expression |
| Clock | Large digits that tilt slowly in opposite pairs, with small eyes between them |
| Weather | Weather icon with eyes, current temperature and the daily minimum and maximum |
| Calendar | Weekday, a large date, month and year |
| Simple | Weather, eyes, time and date on one screen |

Weather data comes from [Open-Meteo](https://open-meteo.com/) and needs no API key.

### Colours through the day

Every hour has its own palette of four colours, one per digit of the time. Within the hour the colours blend slowly into the next hour's palette, so the change is never visible. The small time shown on the other pages uses the same colours, and the LED ring and pomodoro timer take the average colour of the current palette, so the whole robot shifts colour through the day.

The large digits for the time, date and temperature are never perfectly straight either. Neighbouring digits lean in opposite directions by up to 8°, and the angle slowly sways from side to side over a few hours, with every digit following its own rhythm. The motion is far too slow to notice while watching, but the clock looks a little different every time.

<p>
  <img src="images/palettes.png" alt="The 24 hourly clock palettes" width="520">
</p>

### Overlays

Some screens open on top of the current page and close back to it.

| Overlay | Behaviour |
|---|---|
| Pomodoro | 25 minute focus and 5 minute break timer. An alarm rings when either one ends, and nothing starts by itself. The LED ring empties during focus and refills in green during the break. |
| Spotify | Album cover, title, artist and progress bar of the song playing on the linked account. The LED ring takes the two main colours of the cover. |
| Notes | Text and voice notes from the phone app, shown with the sender's name. |
| Recording | Records a voice note of up to 30 seconds and sends it to the phone. |

While a pomodoro is running, touch input controls the timer instead of the music.

<p>
  <img src="images/screens/pomodoro.png" alt="Pomodoro" width="160">
  <img src="images/screens/spotify.png" alt="Spotify now playing" width="160">
  <img src="images/screens/note.png" alt="Note from the phone" width="160">
  <img src="images/screens/voice_note.png" alt="Voice note" width="160">
  <img src="images/screens/recording.png" alt="Recording a voice reply" width="160">
</p>

<p>
  <img src="images/screens/weather_clear.png" alt="Clear" width="130">
  <img src="images/screens/weather_cloudy.png" alt="Cloudy" width="130">
  <img src="images/screens/weather_rain.png" alt="Rain" width="130">
  <img src="images/screens/weather_snow.png" alt="Snow" width="130">
  <img src="images/screens/weather_storm.png" alt="Storm" width="130">
  <img src="images/screens/weather_night.png" alt="Clear night" width="130">
</p>

### Touch gestures

All gestures come from one touch pad and are distinguished by duration.

| Gesture | Detection |
|---|---|
| Tap | Contact shorter than 0.4 s. Double and triple taps are taps less than 0.45 s apart. |
| Caress | Contact between 0.4 and 2 s |
| Hold | Contact of 2 s or longer |
| Hover | A hand near the head without contact |

| Screen | Tap | Double tap | Triple tap | Caress | Hold |
|---|---|---|---|---|---|
| Any page | Next page | Start pomodoro | Record a voice note | Hearts | Sleep |
| Pomodoro | Pause or resume | Stop | | Hearts | Switch between focus and break |
| Timer alarm | Stop | Stop | Stop | Stop | Start the other timer |
| Spotify | Pause or play | Next song | Previous song | Hearts | Close Spotify |
| Note | Dismiss | Record a reply | Replay | Hearts | Sleep |
| Recording | Send | Send | Send | | Discard |
| Night mode | Cycle light and screen | | | | Wake up |

Every caress also sends a heart to the phone, at most one every 20 seconds. A heart sent from the phone fills Bubo's screen with hearts rising from the bottom.

On hover, the eyes widen and look up and the LED ring brightens slightly.

### Night mode

From 23:30 to 09:00 Bubo sleeps with closed eyes, a dimmed screen, a steady warm white night light and no sounds, and wakes at 09:00 with a gradual sunrise. Notes that arrive during the night are held until the morning, and the night light turns a soft pink to signal them.

Each tap during the night cycles through three states, and the last choice is kept for the following nights.

1. LED ring off, screen dimmed
2. LED ring and screen off
3. LED ring and screen on, dimmed

A hold wakes Bubo up. Woken before midnight, it stays awake until midnight. After midnight it goes back to sleep after 15 minutes without a touch, but waits for a running pomodoro or a recording to finish first.

### Light and sound

The 12 LED ring in the body shines down through a translucent cap into the base. During the day it follows the clock's hour colours and breathes slowly. On the Spotify page it shows the two main colours of the album cover, drifting slowly around the ring. It swells pink on a caress and is limited to about 28 % brightness to keep the enclosure cool. Screen and ring brightness follow the time of day.

Sounds are short notes from a C major pentatonic scale, rising for positive events and falling for endings. Sounds play whenever Bubo is awake, a little quieter before 09:00 and gradually quieter through the evening after 21:00. While Bubo sleeps it makes no sound.

## Bill of materials

| Part | Notes |
|---|---|
| Freenove ESP32-S3 Display 2.8" (FNK0104A) | Non-touch version. ILI9341 240x320 display, ES8311 codec, amplifier, microphone and speaker included. 16 MB flash, 8 MB PSRAM. |
| WS2812B LED ring, 12 LEDs | 50 mm outer diameter, 35 mm inner diameter, about 3 mm thick |
| 1N4007 diode | LED ring power |
| 220 Ω resistor | LED ring data line |
| 100 µF capacitor | LED ring power |
| Copper tape | Touch pad inside the hood |
| 4x M2.5 x 8 mm self-tapping screws | Board mounting |
| USB-C cable | Power |
| 9x 6 x 1 mm magnets | Three stacks of three in the dome, for the magnetic hats |
| PLA filament | See the printing table |

## Printing

The models are available on [MakerWorld](https://makerworld.com/en/models/3817564-bubo-desk-companion-robot). All parts were printed on a Bambu Lab A1 with a 0.4 mm Hardened Steel nozzle.

| Part | Material | Orientation | Supports |
|---|---|---|---|
| Hood | Dark blue PLA+ | Upright, seam on the bed | Tree supports inside the face recess only |
| Body | Matte white PLA | Upright, bottom on the bed | None |
| Bottom cap | Transparent PLA | Floor on the bed | None |
| Base | Marble PLA | Upright | None |

<p>
  <img src="images/hood.png" alt="Hood from four sides" width="260">
  <img src="images/body.png" alt="Body from four sides, with the inside" width="260">
  <img src="images/base.png" alt="Base from four sides" width="260">
</p>

The hood has a 2.15 mm wall, four screw posts for the board, a sealed channel from the microphone to a small hole above the face, three magnet pockets in the dome for the hats and a pry relief at the back. The display window is 1 mm smaller than the active area on each side and follows the 8° tilt of the screen.

The hood snaps onto the body with a 0.5 mm bead that locks into a groove on the body's collar. The collar runs along the sides and back, and a thin lip on the body covers the hood's lower edge. A notch at the back of the lip is used to open it.

The body has a 3 mm wall and four internal tabs that hold the LED ring. The bottom cap drops in from the top and is pushed into place under the tabs and glued from the inside, with a notch for the USB-C cable. The base is an oval dish of 88 x 82 x 15.5 mm. Bubo rests on three pads 5 mm above the floor, with a 2 mm gap to the dish wall that lets the light out all around. A groove in the base floor routes the cable to a slot at the back.

The touch pad works through the 2.2 mm hood wall.

## Wiring

| Connection | Board pin | Notes |
|---|---|---|
| Touch pad | GPIO14, IO connector | Native capacitive touch. GPIO2 can be used instead. |
| LED ring data | GPIO21, IO connector | Through the 220 Ω resistor |
| LED ring 5V | 5V, UART connector | Through the 1N4007, which lowers the supply to about 4.3 V so the ring accepts 3.3 V data |
| LED ring GND | GND | 100 µF capacitor across 5V and GND near the ring |
| Speaker | Speaker connector | Speaker from the board kit |

The remaining pin assignments are listed in [`firmware/src/pins.h`](firmware/src/pins.h).

## Assembly

<p>
  <img src="images/diagram.png" alt="See-through exploded diagram with every part labelled" width="760">
</p>

1. Apply the copper tape inside the top of the hood and connect it to GPIO14. Overlapping strips are fine, since only the covered area matters.
2. Glue the magnet stacks into the three pockets in the dome.
3. Fix the board to the four posts in the hood with the M2.5 screws, display facing the window and USB-C pointing down.
4. Pass the USB-C cable up through the bottom opening of the body.
5. Lay the cable in the notch of the bottom cap and drop the cap into the body from the top, then push it into place under the tabs and add a little glue around it from the inside.
6. Place the LED ring on the four tabs inside the body, LEDs facing down, and secure it with a drop of hot glue.
7. Glue the speaker by its magnet to the inside of the back wall.
8. Plug the USB-C cable into the board and snap the hood onto the body.
9. Place Bubo in the base and route the cable through the groove and out of the back slot.

## Hats

The dome holds three magnet stacks under a thin skin, so hats can be attached and swapped without tools. The hats are still being designed and will be added to the [MakerWorld page](https://makerworld.com/en/models/3817564-bubo-desk-companion-robot) when they are ready.

## Firmware

The firmware in [`firmware`](firmware) is built with [PlatformIO](https://platformio.org/) on Arduino-ESP32 3.3 (pioarduino platform, pinned in `platformio.ini`) and uses LovyanGFX, Adafruit NeoPixel and ArduinoJson.

Rendering runs at 30 fps and audio runs on a separate task, so sounds never interrupt the animation. All transitions are eased, with expressions morphing, pages sliding sideways and overlays rising from the bottom.

### Build and upload

```powershell
pip install platformio pyserial
cd firmware
python -m platformio run -t upload
```

Uploads run esptool through Python (`tools/esptool_via_python.py`), which also works on Windows systems where Smart App Control blocks the `esptool.exe` launcher. Add `--upload-port COMx` if the board is not detected automatically.

### Initial setup

Open the serial console at 115200 baud.

```powershell
python -m platformio device monitor
```

Connect to Wi-Fi with the command below, or use the [Wi-Fi setup page](https://memeepad.github.io/bubo-desk-companion/wifi.html) with Bubo connected over USB. The credentials are stored on the device.

```
wifi "Network name" password
```

The time is synchronised over NTP. The default time zone is Central European Time and can be changed with a [POSIX TZ string](https://github.com/nayarsystems/posix_tz_db/blob/master/zones.csv).

```
tz GMT0BST,M3.5.0/1,M10.5.0
```

The weather location is set in `setup()` in `firmware/src/main.cpp`, as latitude, longitude and city name.

```cpp
weather::begin(45.4642f, 9.19f, "Milan");
```

Touch is calibrated at boot, so the head should not be touched while Bubo starts.

### Serial commands

`help` prints the full list.

| Command | Description |
|---|---|
| `status` | Full status report |
| `page bubo\|clock\|weather\|calendar\|simple` | Change page |
| `sleep`, `wake` | Enter or leave night mode |
| `night 0\|1\|2` | Night mode lighting state |
| `bl 0-100` | Backlight level |
| `vol 0-100` | Speaker volume |
| `sfx 0-11` | Play one of the sounds at full volume |
| `rot 0-3` | Display rotation, default 2 |
| `face neutral\|happy\|sleep\|listen\|love\|curious\|focus` | Show an expression |
| `tap [1\|2\|3]`, `caress`, `hold`, `love` | Simulate a gesture |
| `rain` | Show the heart animation for a heart from the phone |
| `pomo`, `pomo start\|break\|stop\|pause` | Pomodoro control |
| `pomo <focus> <break>` | Timer lengths in minutes |
| `pomo fast` | 1 minute focus and 30 second break for testing |
| `weather` | Refresh the weather |
| `wx <code> [night]`, `wx off` | Preview a weather condition by [WMO code](https://open-meteo.com/en/docs) |
| `spotify`, `spotify forget`, `spotify demo [off]` | Spotify status, logout and demo song |
| `chat` | Pairing state, sender name and phone app address |
| `chat from <name>`, `chat app <url>` | Sender name, phone app address |
| `pair <code>`, `pair forget` | Connect or disconnect the private chat |
| `selftest` | Check the encryption, the chat and the update server |
| `version`, `update` | Firmware version, look for an update now |
| `chat note <text>`, `chat voice [text]` | Simulate a note from the phone |
| `rec`, `rec stop`, `rec cancel` | Record a voice note for the phone |
| `time`, `time HH:MM` | Show or set the time |
| `wifi`, `wifi "<name>" <password>`, `wifi forget "<name>"`, `wifi forget all` | Wi-Fi settings, remembers up to 5 networks |
| `tz <POSIX TZ>` | Time zone |
| `touch [s]` | Stream raw touch readings |
| `tsens <percent>` | Touch sensitivity, default 16 |
| `recal` | Recalibrate touch |
| `ring <r> <g> <b>`, `ring off`, `ring auto` | Manual LED ring colour |
| `ringraw <r> <g> <b>` | Raw LED values, without the brightness limit |
| `ringinfo` | Current ring colour, day level, brightness limit and peak LED values |
| `mood <r> <g> <b>`, `mood auto` | Ring colour, or the hourly colour |
| `breath on\|off` | Breathing light |
| `scan` | Scan for Wi-Fi networks |
| `reboot` | Restart |

Settings changed through these commands are saved on the device.

## Phone app

The phone app in [`docs`](docs) is a progressive web app for sending notes, hearts and voice notes and for receiving voice replies. Messages travel through a private [Firebase Realtime Database](https://firebase.google.com/docs/database) and are encrypted on the sending device with AES-256-GCM. Every builder needs their own Firebase project.

1. Publish the app with GitHub Pages under Settings → Pages, using branch `main` and folder `/docs`. HTTPS is required for microphone access.
2. Create a project in the [Firebase console](https://console.firebase.google.com/), add a Realtime Database in locked mode and turn on Email/Password under Authentication → Sign-in method.
3. Add a web app in the project settings, open `setup.html` on the published site and paste the `firebaseConfig` text. The page creates the encryption key and two accounts, shows the database rules to publish, tests them and then gives a phone code and a Bubo code.
4. Open the app on the phone, paste the phone code in the settings and enter the sender name shown on Bubo and the name of the recipient. Add it to the home screen afterwards.
5. Set the app address on Bubo, without a trailing slash, and connect it with the Bubo code. The update page also accepts the Bubo code.
   ```
   chat app https://<user>.github.io/<repo>
   pair <Bubo code>
   ```
6. Add the app to the phone's Home Screen, open it from there, and tap **Allow notifications** in the app settings. iPhones need iOS 16.4 or newer. Tapping a notification opens the Bubo app.

### Privacy

The text, voice notes and names in messages are encrypted, and only devices holding one of the two codes can read them. Both codes contain the encryption key and a login, so they should be handled like passwords and never be published.

Notifications go through the push service of the phone, for example Apple on an iPhone. Bubo sends it an empty, signed request, and the app shows "Bubo has something for you". Google, which runs Firebase, and the push service can still see IP addresses and when messages are sent. Google can also see the size of each message.

## Updates

The current release is **version 4**. Bubo only installs a version with a higher number than its own.

The private chat and the USB update page work on a finished robot. Wi-Fi updates, the new timer alarm and app notifications have not been tested on one yet.

### Update page

The [update page](https://memeepad.github.io/bubo-desk-companion/update.html) installs the firmware from Chrome or Edge on a computer, with Bubo connected over USB. It keeps the saved settings, asks for the Bubo code, runs a self-test and can also restore version 1. It is meant for a Bubo that already runs this firmware. A new board needs the full upload described under [Build and upload](#build-and-upload).

### Wi-Fi updates

While Bubo sleeps at night, it checks the app address for a new version every hour, installs it and restarts quietly. Only files signed with the matching private key are accepted. If a new version does not stay connected to Wi-Fi and running for a minute within the first 15 minutes, Bubo returns to the previous one. The next time it is awake, it shows "I learned something new!".

The public key in `firmware/src/update_key.h` and the files in `docs/fw` belong to this repository. Builders who want to publish their own updates need their own key pair, with the private key kept outside the repository.

1. Create the key pair with OpenSSL and put the key from `public.pem` into `update_key.h`, in the same format.
   ```powershell
   openssl ecparam -name prime256v1 -genkey -noout -out "$HOME\bubo-update-key.pem"
   openssl ec -in "$HOME\bubo-update-key.pem" -pubout -out "$HOME\public.pem"
   ```
2. Upload this firmware once over USB, so that Bubo knows the new key.
3. For each release, set a higher `FW_VERSION` in `firmware/src/version.h`, build, and sign the result from the `firmware` folder. The text is stored in `latest.json` as a short description.
   ```powershell
   python -m platformio run
   python tools/release.py "What is new"
   ```
4. Publish the new files in `docs/fw`.

## Spotify

Bubo follows the playback of one Spotify account. Spotify apps in development mode require a Premium account for the owner and support up to 5 manually added users.

1. Create an app on the [Spotify developer dashboard](https://developer.spotify.com/dashboard) with the Web API enabled.
2. Add `https://<user>.github.io/<repo>/spotify.html` as a redirect URI and add the account's email under User Management.
3. Make sure the app address is set on Bubo with `chat app`, since the redirect URI is derived from it.
4. From a phone on the same network, open http://bubo.local, or the IP address shown by `status`.
5. Enter the Client ID, select Connect Spotify and log in.

The token is stored only on the device and can be removed with `spotify forget`.

## Credits

- [Nunito](https://github.com/googlefonts/nunito), SIL Open Font License, see [`firmware/assets/fonts/Nunito-OFL.txt`](firmware/assets/fonts/Nunito-OFL.txt)
- ES8311 register sequence ported from Espressif's es8311 codec component (Apache-2.0)
- [LovyanGFX](https://github.com/lovyan03/LovyanGFX), [Adafruit NeoPixel](https://github.com/adafruit/Adafruit_NeoPixel), [ArduinoJson](https://arduinojson.org/), [Open-Meteo](https://open-meteo.com/)

## License

MIT
