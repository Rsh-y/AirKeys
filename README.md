# AirKeys

**Release compatibility:** The prebuilt images are exclusively for the Seeed Studio XIAO ESP32-S3 with 8 MB flash. Do not flash them to other ESP32 boards.

**Put your favorite controls in your pocket.** AirKeys turns your phone into a versatile remote for your computer. Type with your phone keyboard, move the pointer with a touchpad, control media, or pick up a familiar gamepad layout all from one web interface.

Present slides from across the room with a timer and slide counter, navigate a TV interface, or save repeatable actions as macros. Connect to AirKeys over Wi-Fi, open the page in your browser, and get straight to the controls.

AirKeys runs on a Seeed Studio XIAO ESP32-S3 and sends input over USB. The computer you control needs no companion app.

## Controls

- **Remote** offers phone typing, an on-screen keyboard, paste and media controls.
- **Pad** provides pointer movement, clicking, dragging and scrolling.
- **Gamepad** provides sticks, a directional pad, face buttons, shoulders and triggers.
- **TV** provides navigation, playback and number controls.
- **Presenter** sends slide commands and includes a local slide counter and timer. Reset returns the counter to 01.
- **Vault** and **Macros** are available under Tools. Macro drafts can be edited in the browser and saved to the device.

The menu groups controls, modes and tools. Settings remains available at the bottom of the menu.

## Screenshots

The screenshots show the web interface in a local preview. The connection indicator reflects the offline preview.

| Remote | Navigation |
| --- | --- |
| <img src="docs/screenshots/remote.jpg" alt="AirKeys Remote controls" width="340"> | <img src="docs/screenshots/menu.jpg" alt="AirKeys grouped navigation menu" width="340"> |
| **Presenter** | **Gamepad** |
| <img src="docs/screenshots/presenter.jpg" alt="AirKeys Presenter counter and controls" width="340"> | <img src="docs/screenshots/gamepad.jpg" alt="AirKeys gamepad controls" width="340"> |

## Hardware and compatibility

- Target board: Seeed Studio XIAO ESP32-S3 with 8 MB flash. The supplied partition layout requires 8 MB.
- Use the ESP32-S3 native USB OTG connection for the computer you want to control. The USB serial/JTAG connection used for flashing is a separate interface.
- The host needs standard USB HID support. Keyboard and mouse behavior depends on the host's keyboard layout and settings.
- The gamepad is a generic USB HID gamepad with an Xbox-style layout. It is not an XInput device. Some games require manual button mapping or do not support generic HID gamepads.
- Use a current phone or desktop browser with Wi-Fi access to the board. The local network does not need internet access.
- Other ESP32 variants and boards may have different USB wiring, flash sizes or pin assignments. They are not covered by these images.

## Getting started

1. Flash the app and web filesystem as described below.
2. Connect to the AirKeys Wi-Fi network and open the setup page. If the captive page does not open, try http://10.0.0.1.
3. Complete the setup prompts and pair the browser with the board.
4. Connect the board's native USB OTG interface to the host. Open a control from the menu and use it to send input.

A fresh board may need initial device provisioning before its Wi-Fi interface is available. No device-specific provisioning data is included in this repository or the release images.

## Build from source

Requirements are ESP-IDF 5.5 with ESP32-S3 support, Node.js 18 or newer, npm and Python 3. Install the ESP-IDF tools for the target before building. The first build needs internet access to download dependencies.

From the repository root, build the web interface first. The build generates the compressed files used by LittleFS.

    cd web
    npm ci
    npm run build
    cd ../firmware

Activate your ESP-IDF environment, then build the firmware.

    idf.py -DIDF_TARGET=esp32s3 build

The build produces the application and LittleFS images in firmware/build. Rebuild the web interface and firmware after changing web source files.

## Flashing

The release archive contains a combined factory image, separate images and checksums. The factory image overwrites NVS and removes existing device settings. Use the separate app and LittleFS images for an update to an existing installation.

Put the board in its ROM bootloader using its BOOT and RESET buttons according to the board's instructions. Use the serial port shown by your operating system in place of PORT.

For a fresh installation, use ESP-IDF from the firmware directory:

    idf.py -p PORT flash

This writes the bootloader, partition table, OTA metadata, app and web filesystem. Existing device settings may remain in NVS. Make sure you have selected the intended board.

For a release containing the individual images, use the matching release files and these offsets:

    0x0000    bootloader.bin
    0x8000    partition-table.bin
    0xF000    ota_data_initial.bin
    0x20000   airkeys.bin
    0x500000  littlefs.bin

For an existing installation with the same partition table, updating the app and LittleFS images is sufficient. Both images should come from the same release.

## Repository layout

- firmware/ contains the ESP-IDF application, components and partition table.
- web/ contains the Preact and TypeScript interface and its build configuration.
- tests/ contains firmware host test sources. Web test sources are alongside the web code.

Generated build directories, device provisioning files and local configuration are excluded from version control.

## Troubleshooting

- If the page looks out of date, reload it after reconnecting to the board's Wi-Fi.
- If controls do not reach the host, check the native USB OTG connection and whether the host recognizes the HID device.
- If a game ignores a button, check its generic gamepad mapping.
- If flashing cannot open the port, close other serial tools and re-enter the board's bootloader.
