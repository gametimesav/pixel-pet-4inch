# Pixel Pet V3.4 — 4-inch CYD
For the LCDWIKI E32R40T reference 480x320 ST7796/XPT2046 board.
This is ESPHome source, not the compiled 2.8-inch firmware.

## Included
- `pixel-pet-v3.4-4inch.yaml` — ESPHome source
- `pixel_sd_4inch.h` — SD question reader
- `pixel-pet-sd-pack-2.zip` — SD card files, grades K–5
- `secrets.example.yaml` — local credential template
- `room-preview.png` — illustrated room preview

![Illustrated rooms](room-preview.png)

## Install the firmware
1. Download or clone this repository. Keep the two firmware source files together.
2. Back up your existing 4-inch device YAML. Place pixel_sd_4inch.h in
   the same ESPHome configuration directory as your existing device YAML
   (usually /config/esphome/ in Home Assistant). Use File Editor,
   Studio Code Server or another existing file-access method.
3. Replace the CONTENTS of the existing Pixel Pet World device YAML with
   `pixel-pet-v3.4-4inch.yaml`. Retain your existing device filename/
   identity; do not create a second device. Add the entries from
   `secrets.example.yaml` to your local ESPHome `secrets.yaml`, preserving your
   existing Wi-Fi, API encryption key, OTA password and parent PIN values.
   Never upload real credentials. The example placeholders are not valid credentials.
4. Validate and Install Wirelessly in ESPHome. The .h file is required
   at compile time; it does NOT go on the microSD card.
   Do not install a 2.8-inch binary or change the V3.4 display/touch pins.

## Set up the questions
If your card already has the revised Pack 2 (12,869 records, grades K–5),
it is compatible as-is.
Otherwise:
1. Power off the board before removing/inserting the microSD card.
2. Back up any existing files. Use a compatible FAT32-formatted card.
   Do not reformat a working card simply to install the new pack.
3. Extract `pixel-pet-sd-pack-2.zip` and copy the PIXEL folder and PACKINFO.JSON onto the ROOT
   of the card. Replace the old PIXEL folder rather than merging old files.
   Do not copy the ZIP itself to the card.
4. Eject the card safely, insert it with power off, then power on.
5. Explore > Parent Controls > enter current PIN (default 2468) >
   SD Grade > select Kindergarten or Grade 1–5.
6. Select difficulty (Adaptive, Easy, Medium, Challenging).
7. Explore > Quiz Subjects > Math or another subject. The quiz source at
   the top right should read SD: Grade K, SD: Grade 2, etc.
   Color Match remains built-in. If the SD card is missing, unreadable,
   the requested bank is absent or the read doesn't finish in 5 seconds,
   built-in practice is used and explicitly labeled Built-in. Those
   built-in questions are not grade-specific.

## What changed
- Ported the V2.3.9 nonblocking SD worker, persistent read-only mount,
  matching-record priority, prefetch and missed-answer review.
- Dedicated SPI3 SD: CLK GPIO18, MOSI GPIO23, MISO GPIO19, CS GPIO5.
  The screen and touch remain on SPI2, GPIO14/13/12.
- Grade K–5 selected under PIN-protected parent controls, saved across reboot.
  Changing grade or difficulty clears the old review queue, not saved XP/coins.
- Offline play is preserved. Native ESPHome OTA pauses new SD worker starts.
- All V3.3 rooms, pet visuals, care, arcade, rewards and settings preserved.
  Screen rotation 270 (180 degrees relative to earlier landscape), 72% max
  volume, and no automatic scheduled night mode are retained.

## Validation
The exact SD reader passed all 324 supported mode/grade/difficulty requests
against the included bank; the merged UI passed SD priority, fallback,
delayed/missing/canceled loads, review, grade settings and 3,800 built-in
quiz simulations. Full ESPHome device compilation and physical SD/card tests
remain to be performed on the 4-inch board.

If the device consistently shows Built-in despite a correct card, collect
ESPHome logs filtered for pixel_sd. A card mount failure falls back for the
rest of that session; power off and reseat the card before retrying.
The reader defers under low internal heap; don't bypass its heap guards.
