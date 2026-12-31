# Nord Modular G2 Raspberry Pi Bridge (`g2bridge`)

Turns a Raspberry Pi Zero 2 W (or Pi 3/4/5) into a plug-and-play wireless/LAN bridge for any **iPad (iPadOS 15+)** or **Android** tablet running the G2 companion app.

## Security & Pairing

- TCP listeners require a pairing PIN by default (`--pin <PIN>`, or an auto-generated 6-digit PIN logged on startup via `journalctl -u g2bridge`).
- Destructive operations over TCP (`StoreToFlash`, `DeleteFromFlash`, `DeleteFlashBank`, `SetSynthSettings`) are **disabled by default**. To enable them on a trusted studio LAN, set `G2BRIDGE_ARGS="--pin 123456 --allow-remote-write"` in `/etc/g2bridge.env` (`chmod 600 /etc/g2bridge.env`).
- Bare `--listen` defaults to loopback (`127.0.0.1:17620`); `g2bridge.service` explicitly binds `0.0.0.0:17620` for LAN tablet access.
- Desktop `G2-extended` connects to its own local `g2bridge` Unix socket directly (it does not act as a remote TCP client); the Raspberry Pi TCP bridge is specifically for tablet companions such as `G2Tablet`.

## Quick Setup (Raspberry Pi OS Lite 64-bit)

1. **Install build dependencies & Avahi (Bonjour):**
   ```sh
   sudo apt update
   sudo apt install -y cmake ninja-build g++ libudev-dev avahi-daemon
   ```

2. **Build `g2bridge` only (headless, no JUCE / no emulator):**
   ```sh
   cmake -S . -B build-pi -G Ninja -DCMAKE_BUILD_TYPE=Release \
     -DG2_BUILD_PLUGIN=OFF -DG2_BUILD_TESTS=OFF -DG2_BUILD_EMU=OFF -DG2_WITH_USB=ON
   cmake --build build-pi --target g2bridge
   sudo install -m 0755 build-pi/bridge/g2bridge /usr/local/bin/g2bridge
   ```

3. **Create service user, install udev rule, Avahi service, and systemd unit:**
   ```sh
   sudo useradd -r -s /usr/sbin/nologin -G plugdev g2bridge || true
   sudo cp tools/bridge-pi/50-nord-g2.rules /etc/udev/rules.d/
   sudo udevadm control --reload-rules && sudo udevadm trigger
   sudo cp tools/bridge-pi/g2bridge.avahi.service /etc/avahi/services/g2bridge.service
   sudo cp tools/bridge-pi/g2bridge.service /etc/systemd/system/
   sudo systemctl daemon-reload
   sudo systemctl enable --now g2bridge avahi-daemon
   ```

4. **Connect the Nord G2:**
   Plug a USB-B to Micro-USB OTG cable (or USB-A on Pi 3/4/5) between the G2 and the Pi. The Pi advertises `_g2bridge._tcp` on port `17620` via Bonjour/mDNS and automatically reconnects whenever the G2 is powered on or reboots.
