# 🖥️ Headless Ubuntu TTY Hardware Monitor 
*(Powered by ESP32-C3 Super Mini & SSD1306 OLED)*

A lightweight, zero-software-overhead hardware monitoring dashboard for Linux (Ubuntu/Debian) servers and home lab nodes. It logs into your system via a serial TTY connection, executes raw POSIX shell telemetry queries, and renders real-time system metrics on a crisp 128x64 OLED display—**without installing a single monitoring agent (like Prometheus/Telegraf/Netdata) on the target host!**

---

## ✨ Features

- **Zero Host Footprint:** No extra daemons, Docker containers, or heavy monitoring agents running on your precious Ubuntu host.
- **Automated Serial Login & TTY State Machine:** Automatically handles login prompts, password submission, and sets up a clean, non-echoing shell session (`stty -echo` & `unset HISTFILE` to keep your `zsh` history completely pristine).
- **Dual-Page Crisp OLED Dashboard:**
  - **Page 1 (System):** CPU core temperature, real-time calculated CPU usage percentage, RAM usage percentage with a live visual progress bar, and system uptime.
  - **Page 2 (I/O & Network):** Real-time disk read/write throughput and network download/upload speeds.
- **Smart & Robust Telemetry Engine:** Employs bulletproof POSIX `sh` loops and `awk` scripts that gracefully handle various Linux hardware sensors (`hwmon` & `thermal_zone`) without breaking under `zsh` or Bash environments.
- **Big & Readable Fonts:** Designed specifically for quick glances from across your desk or rack.

---

## 🛠️ Hardware Requirements

1. **ESP32-C3 Super Mini** (or standard ESP32 development board)
2. **0.96-inch OLED Display (SSD1306, 128x64 pixels, I2C interface)**
3. Connecting wires / Breadboard

---

## 📌 Pinout & Wiring

<center><img src="docs/Wiring.png" alt="Wiring Diagram" width="500  "></center>

| ESP32-C3 Pin | SSD1306 OLED Pin | Description |
| :--- | :--- | :--- |
| **GPIO 8** | SDA | I2C Data |
| **GPIO 9** | SCL | I2C Clock |
| **3.3V** | VCC | Power Supply |
| **GND** | GND | Ground |

> *Note:* Make sure to connect the target host's UART/Serial TX/RX (or a USB-to-Serial adapter connected to the host) to the appropriate RX/TX pins of your ESP32 if you're using hardware UART routing, or configure it accordingly.

---

## 📦 Dependencies & Libraries

Make sure you have the following libraries installed in your **Arduino IDE**:
- [Adafruit GFX Library](https://github.com/adafruit/Adafruit-GFX-Library)
- [Adafruit SSD1306](https://github.com/adafruit/Adafruit_SSD1306)

---

## 🐧 Ubuntu / Debian Host Setup

This hardware monitor does **not** require any additional monitoring agent on the Ubuntu or Debian host. However, the host must expose a serial login prompt through a TTY device that is physically connected to the ESP32-C3.

### 1. Identify available serial devices

Run:

```sh
ls -l /dev/ttyS* /dev/ttyUSB* /dev/ttyACM* 2>/dev/null
```

Look for the port that is physically connected to the ESP32 over UART or a USB-to-UART adapter. Common examples are:

- `/dev/ttyS0` for a built-in host UART
- `/dev/ttyUSB0` or `/dev/ttyACM0` for a USB-to-serial adapter

Confirm the host-side serial settings match the ESP32 sketch configuration, including the same baud rate. Use compatible **3.3 V TTL serial levels**, cross TX/RX (host TX → ESP RX, host RX → ESP TX), and connect a shared GND.

> ⚠️ **Warning:** Do not connect a standard RS-232 voltage-level port directly to the ESP32. RS-232 voltage levels can damage the ESP32; use a 3.3 V TTL UART or a proper level-shifting USB-UART adapter.

### 2. Enable a serial login prompt

For a host whose serial port is `/dev/ttyS0`, start and persist the login prompt with:

```sh
sudo systemctl enable --now serial-getty@ttyS0.service
```

Replace `ttyS0` with the actual device basename if you are using a different adapter. For example, if the host device is `/dev/ttyUSB0`, use:

```sh
sudo systemctl enable --now serial-getty@ttyUSB0.service
```

Do not include the `/dev/` prefix in the systemd unit name. Other getty instance names adapt status commands accordingly.

### 3. Verify the serial login service

Check the service status:

```sh
systemctl status serial-getty@ttyS0.service
```

And inspect recent logs for the current boot:

```sh
journalctl -u serial-getty@ttyS0.service -b --no-pager
```

If you enabled `serial-getty@ttyUSB0.service`, replace `ttyS0` with `ttyUSB0` in those commands.

### 4. Find host interface identifiers and CPU temperature

To identify block devices and network interfaces on the host:

```sh
lsblk -d -o NAME,TYPE,SIZE
ip -br link
```

For a quick CPU temperature check that works in both zsh and bash, you can use:

```sh
sh -c 'for f in /sys/class/hwmon/hwmon*/temp*_input /sys/class/thermal/thermal_zone*/temp; do [ -r "$f" ] || continue; IFS= read -r v < "$f" || continue; case "$v" in ""|*[!0-9]*) continue;; esac; [ "$v" -gt 0 ] && { printf "%s\n" "$v"; exit; }; done; printf "0\n"'
```

Note: the first readable numeric sensor may not always be the CPU sensor. On some systems, you may need to select the correct CPU temperature sensor explicitly.

### Important notes

- Enabling `serial-getty` on the host **does not** configure the ESP32 firmware.
- On `/dev/ttyUSB*` adapters, device nodes may change after unplugging/rebooting, so the host port name can differ.
- A USB-to-serial converter can serve as the host-side physical bridge to the ESP32 UART.

---

## ⚙️ Configuration

Before flashing, update the credentials and hardware identifiers at the top of the `main.cpp` / `.ino` file to match your target host. The following variable names are illustrative; match actual sketch definitions:

```cpp
// Linux Credentials (illustrative names)
const char* LINUX_USER = "your_username";
const char* LINUX_PASS = "your_password";

// Target Storage & Network Interfaces (illustrative names)
const char* DISK_DEV  = "nvme0n1";  // e.g., nvme0n1, sda
const char* NET_IFACE = "wlan0";    // e.g., eth0, wlan0
```

---

## 🚀 How It Works (The Magic)

1. **The Handshake:** ESP32 listens to the serial stream. When it detects `login:`, it sends the username; upon seeing `Password:`, it sends the password.
2. **Shell Session:** Once a shell prompt (e.g. `$ ` or `# `) is detected, it may mute terminal echo (`stty -echo`) and attempt to clear history persistence (`unset HISTFILE`). *Note: `unset HISTFILE` behavior varies by shell and options; unsetting it may disable history file writes while in-memory history could remain.*
3. **Polling & Math:** Every 1.5 seconds, it fires a silent shell command to read `/proc/stat`, `/proc/meminfo`, `/proc/diskstats`, `/proc/net/dev`, and thermal sensors.
4. **Differential Calculation:** The ESP32 calculates delta values for CPU ticks, disk sectors, and network bytes to derive precise, real-time rates and percentages right on the microcontroller.

---

## 🖼️ Gallery

<center><img src="docs/Final.jpg" alt="a" width="500"></center>


## 📜 License

This project is licensed under the GNU General Public License v3.0 (GPL-3.0).
For more information, see the LICENSE file in this repository.

---
*Made with ❤️ for Home Lab & Linux enthusiasts.*
