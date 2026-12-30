<div align="center">
  <img src="web/public/icon.svg" width="96" alt="AirKeys logo">
  <h1>AirKeys</h1>
  <p><strong>Turn your phone into a keyboard, touchpad, presenter and gamepad.</strong></p>
  <p>One browser interface for controlling your computer over USB.</p>
  <p>
    <a href="https://rsh-y.github.io/AirKeys/">Website &amp; installer</a> ·
    <a href="#features">Features</a> ·
    <a href="#screenshots">Screenshots</a> ·
    <a href="#getting-started">Getting started</a> ·
    <a href="#build-from-source">Build</a> ·
    <a href="LICENSE">License</a>
  </p>
  <p>
    <a href="https://github.com/Rsh-y/AirKeys/releases/latest"><img src="https://img.shields.io/badge/release-v0.1.0-66845b" alt="Release 0.1.0"></a>
    <img src="https://img.shields.io/badge/board-XIAO%20ESP32--S3-52734d" alt="XIAO ESP32-S3">
    <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue" alt="MIT license"></a>
  </p>
</div>

## Screenshots

| Remote | Navigation |
| --- | --- |
| <img src="docs/screenshots/remote.jpg" alt="AirKeys Remote controls" width="340"> | <img src="docs/screenshots/menu.jpg" alt="AirKeys grouped navigation menu" width="340"> |
| **Presenter** | **Gamepad** |
| <img src="docs/screenshots/presenter.jpg" alt="AirKeys Presenter counter and controls" width="340"> | <img src="docs/screenshots/gamepad.jpg" alt="AirKeys gamepad controls" width="340"> |

Screenshots show the interface in a local preview. The connection indicator reflects the offline preview.

## Features

### Keyboard and pointer

- **Remote.** Type with your phone keyboard, switch to an on-screen keyboard, paste text and adjust media controls.
- **Pad.** Move the pointer, click, drag and scroll with touch gestures.

### Modes

- **Gamepad.** Use two sticks, a directional pad, face buttons, bumpers and triggers in an Xbox-style layout.
- **TV.** Navigate menus, control playback and enter numbers.
- **Presenter.** Move between slides, keep track of the slide number and run a presentation timer. Reset the local counter to 01 whenever needed.

### Tools

- **Macros.** Create repeatable input sequences in the browser and save a script to the board.
- **Vault.** Access the device's vault from the Tools section.

## Hardware and compatibility

**The prebuilt release supports only the Seeed Studio XIAO ESP32-S3 with 8 MB flash.** Other ESP32 boards may have different USB wiring, flash sizes or pin assignments.

The host needs standard USB HID support. Connect through the board's native USB OTG interface for controls. The USB serial/JTAG interface used for flashing is separate.

The gamepad uses generic USB HID. Games may need manual button mapping, and XInput-only games may not recognize it. Keyboard behavior also depends on the host's layout and settings.

## Getting started

1. Open the [AirKeys web installer](https://rsh-y.github.io/AirKeys/#install) in desktop Chrome or Edge, or download the [latest release](https://github.com/Rsh-y/AirKeys/releases/latest) and extract the archive.
2. In the web installer, connect via Web Serial, select the firmware profile and confirm the board before installing. The page shows progress and an expandable installation log. Alternatively, follow the instructions in the release archive. The combined factory image overwrites NVS and removes existing settings. Use the separate app and LittleFS images to update an existing AirKeys installation with the same partition table.
3. Connect to the AirKeys Wi-Fi network and open the setup page. If the captive page does not open, try http://10.0.0.1.
4. Complete the setup prompts and pair the browser with the board.
5. Connect the native USB OTG interface to the host and choose a control from the menu.

A fresh board may need initial device provisioning before Wi-Fi is available. The release contains no device-specific provisioning data.

## Build from source

You need ESP-IDF 5.5 with ESP32-S3 support, Node.js 18 or newer, npm and Python 3. The first build needs internet access to download dependencies.

Build the web interface from the repository root.

    cd web
    npm ci
    npm run build
    cd ../firmware

Activate your ESP-IDF environment, then build the firmware.

    idf.py -DIDF_TARGET=esp32s3 build

The build produces the app and LittleFS images in firmware/build. Rebuild the web interface and firmware after changing web source files.

## Flash from source

Put the board in its ROM bootloader using its BOOT and RESET buttons. From the firmware directory, replace PORT with the board's serial port.

    idf.py -p PORT flash

For an existing installation with the same partition table, the app and LittleFS images can be updated together. The release archive includes the individual image offsets and SHA256 checksums.

## Troubleshooting

- If the page looks out of date, reload it after reconnecting to the board's Wi-Fi.
- If controls do not reach the host, check the native USB OTG connection and whether the host recognizes the HID device.
- If a game ignores a button, check its generic gamepad mapping.
- If flashing cannot open the port, close other serial tools and re-enter the board's bootloader.

## Project layout

- firmware/ contains the ESP-IDF application, components and partition table.
- web/ contains the Preact and TypeScript interface and its build configuration.
- tests/ contains firmware host test sources. Web test sources are alongside the web code.
- docs/ contains the GitHub Pages website, browser installer and screenshots.

## License

AirKeys is released under the [MIT License](LICENSE). Third-party dependencies retain their own licenses.
