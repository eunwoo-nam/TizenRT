# UART-Wi-Fi Virtual COM Bridge User Guide

This tool connects a virtual serial port on a host PC to a real UART on a TizenRT station over Wi-Fi. You can access the remote UART with your usual serial application without a separate USB-UART adapter or host echo process.

## 1. Overview

### Connection architecture

The bridge uses one host PC and two TizenRT boards. The **server board** connects to the host PC over USB, and the **station board** connects to the remote UART.

```text
Host PC
  Serial application
        ↕
  /dev/pts/N (virtual COM port)
        ↕
  host_bridge_tty
        ↕ USB CDC ACM

Server board (TizenRT)
  Bridge server + SoftAP
        ↕ Wi-Fi

Station board (TizenRT)
  Bridge station
        ↕ Configured UART

External UART device
```

### Components

| Component | Runs on | Purpose |
|---|---|---|
| `host_bridge_tty` | Host PC | Creates virtual COM ports and relays serial data to the server board over USB |
| TizenRT Server | Server board | Relays data between USB and Wi-Fi and provides the SoftAP |
| TizenRT Station | Station board | Relays data between Wi-Fi and the physical UART |

Every time the host starts, it reads the station list and current settings from the server. You do not need host-side configuration files or board-specific symlinks.

The application and host tools are board-independent. A target board needs the required Wi-Fi and UART support, USB CDC ACM support for the server role, and a matching TizenRT board configuration.

### RTL8730E UART operating limits

The RTL8730E Station uses UART1 (`/dev/ttyS2`, `PA_5` TX, `PA_4` RX) in 8N1 format. The default baud rate is **115200**, and the maximum supported baud rate is **576000**. Baud rates above 576000 are not supported for reliable operation.

## 2. Quick Start

Quick Start covers initial setup, the **required SSID change**, and basic virtual COM use with the default UART settings. Advanced configuration procedures are covered later in this guide.

### 2.1 Prepare the boards

Use the image that matches each board's role. For example, use these configurations on RTL8730E boards:

| Board | Example TizenRT configuration for RTL8730E |
|---|---|
| Server | `rtl8730e/flat_uart_wifi_bridge_server` |
| Station | `rtl8730e/flat_uart_wifi_bridge_station` |

These are concrete examples for RTL8730E. On another board, use equivalent configurations from that board's configuration directory. Both role configurations start the bridge automatically at boot, so no TASH startup command is required.

After the server starts its SoftAP and the station joins the default AP, the server console shows messages such as:

**Server board console output:**

```text
[UWB] SoftAP started: SSID=TIZENRT_UART_BRIDGE channel=6
[UWB] Server ready on TCP port 5000
[UWB] Client registered: board_id=1 MAC=aa:bb:cc:dd:ee:02
```

### 2.2 Build the host tools

Run from the TizenRT repository root:

```sh
$ make -C tools/uart_wifi_bridge
```

Linux, `gcc`, `make`, and Python 3 are required. Creating a PTY normally requires no elevated privileges, but you need permission to open the server USB device.

### 2.3 Connect the host bridge

Specify the server board's **USB CDC ACM device**:

```sh
$ tools/uart_wifi_bridge/host_bridge_tty --usb /dev/ttyACM2
```

`/dev/ttyACM2` is only an example. Select the server device whose USB descriptor is `TizenRT UART WiFi Bridge`, not the CH347 download console.

**The server USB CDC ACM device appears only after the server board is connected to the host PC over USB and has finished booting.** If the device is not listed, check the USB connection and wait for the server board to boot:

```sh
$ ls -l /dev/serial/by-id/ | grep TizenRT_UART_WiFi_Bridge
```

A successful connection looks like this:

**Host PC output (`host_bridge_tty`):**

```text
USB bridge: /dev/ttyACM2
server_mac=aa:bb:cc:dd:ee:01 ssid=TIZENRT_UART_BRIDGE
WARNING: default SSID 'TIZENRT_UART_BRIDGE' is in use.
Change it at the uwb) prompt: wifi <new-ssid> <new-password>
Or restart with: --ssid <new-ssid> --password <new-password>
Use a unique SSID and a strong password of 8-64 characters.
All connected stations and the server will reconnect using the new settings.
board_id=1 wifi_mac=aa:bb:cc:dd:ee:02 baud=115200 virtual_com=/dev/pts/64 status=connected
```

> One server supports up to three station boards at the same time. Assign each station a unique non-zero board ID. No host MAC filter is required: by default, the host allows every station and reports a separate `virtual_com` path for each one.

### 2.4 Change the default SSID

**Always change the default SSID before using the virtual COM port. This step is required, not optional.** Do not continue with `TIZENRT_UART_BRIDGE` as the operating SSID.

While `host_bridge_tty` is running, enter a unique SSID and a strong password at the `uwb)` prompt:

**Host PC input (`host_bridge_tty`):**

```text
uwb) wifi my-bridge-ap my-strong-password
```

Wait for the coordinated update and station reconnection:

**Host PC output (`host_bridge_tty`):**

```text
wifi_set ssid=my-bridge-ap status=queued
wifi_status=0
board_id=1 wifi_mac=aa:bb:cc:dd:ee:02 baud=115200 virtual_com=/dev/pts/64 status=connected
```

Confirm that the server reports the new SSID:

**Host PC input (`host_bridge_tty`):**

```text
uwb) show
```

Confirm that `wifi_status=0`, the station is connected again, and `show` reports your new SSID. The new settings are saved on the server and station, so they survive reboots.

### 2.5 Use a virtual COM port

After the SSID change, use the `virtual_com` path reported by `host_bridge_tty` with your serial application. The station's UART baud automatically follows the baud configured by the serial application that opens the virtual COM port:

```sh
$ minicom -b 115200 -D /dev/pts/64
```

Or use it from Python:

```python
import serial

port = serial.Serial("/dev/pts/64", 115200, timeout=1)
port.write(b"hello")
print(port.read(5))
port.close()
```

Stopping `host_bridge_tty` removes its virtual COM ports. PTY numbers may differ on the next run, so do not treat a reported path as a permanent device name. A station reuses its existing PTY when it reconnects while the host daemon remains running.

At this point, initial setup and basic virtual COM use with the default UART settings are complete.

## 3. Advanced Configuration Guide

Complete Quick Start before using these procedures. Each section is independent unless it refers to an earlier one.

### 3.1 Change the Wi-Fi settings again

You can change the SSID and password again at any time. The change applies to the server and every connected station.

With multiple stations, this is a global Wi-Fi change: every station must use the same SSID and password to reconnect to that server. The Host `wifi` command cannot assign a different SSID or password to each station. To select an AP or target server on one station only, use that station's TASH commands in Section 3.2.

From the running host:

**Host PC input (`host_bridge_tty`):**

```text
uwb) wifi another-bridge-ap another-strong-password
```

Or when starting the host:

```sh
$ tools/uart_wifi_bridge/host_bridge_tty \
  --usb /dev/ttyACM2 \
  --ssid another-bridge-ap \
  --password another-strong-password
```

`--ssid` and `--password` must be specified together. The password must contain 8 to 64 characters.

Verify the result:

**Host PC input (`host_bridge_tty`):**

```text
uwb) show
```

A successful change returns `wifi_status=0`, reports the new SSID, and shows the stations connected again. The boards coordinate the change as follows:

1. The server sends the new settings to every connected station.
2. Each station saves a pending configuration and acknowledges that it is ready.
3. After every station is ready, the server saves its configuration and restarts the SoftAP.
4. Each station applies its pending configuration and reconnects.

If any station fails to prepare, the server aborts the change. If the SoftAP restart fails, the server attempts to restore its previous settings.

### 3.2 Manage boards from TASH

You can query status and change settings from TASH even when using an autostart role image. Commands shown with `TASH>>` are entered at the TASH prompt; the prompt itself is not part of the command.

Check status on either board:

**Server or station TASH input:**

```text
TASH>> uart_wifi_bridge show
```

**Server board TASH output:**

```text
Server: MAC=aa:bb:cc:dd:ee:01 SSID=my-bridge-ap channel=6
Station: board_id=1 MAC=aa:bb:cc:dd:ee:02 baud=115200
```

Change the SoftAP together with every connected station from the server:

**Server board TASH input:**

```text
TASH>> uart_wifi_bridge wifi my-bridge-ap my-strong-password
```

TASH queues the Wi-Fi request, and the server task performs the coordinated station update and SoftAP control.

Select an AP by SSID from a station:

**Station board TASH input:**

```text
TASH>> uart_wifi_bridge wifi ssid my-bridge-ap my-strong-password
```

Select a server by MAC address:

**Station board TASH input:**

```text
TASH>> uart_wifi_bridge wifi server-mac aa:bb:cc:dd:ee:01 my-strong-password
```

### 3.3 Preserve settings and recover from missing configuration

The boards, not the host, own persistent Wi-Fi settings. UART baud is runtime state controlled by each serial application. See **Appendix C. Configuration Storage Locations** for the exact board files and runtime-only values.

If a Wi-Fi configuration file is missing or invalid, the corresponding board falls back to the default SSID, password, and channel. Confirm `wifi_status=0` after a change and verify that SmartFS is mounted correctly at `/mnt` if a board unexpectedly returns to defaults. A station starts its UART at 115200 after reboot regardless of the Wi-Fi configuration file.

The boards retain Wi-Fi settings across reboots. Baud is not restored from storage; the host applies the current serial application's setting when the station connects. Filters and other startup options must be supplied again on the next host run when needed.


## 4. Troubleshooting

### The default SSID warning appears

This is intentional. The server is using the development SSID `TIZENRT_UART_BRIDGE`. Change it with:

**Host PC input (`host_bridge_tty`):**

```text
uwb) wifi my-bridge-ap my-strong-password
```

### No stations appear

Check the following:

1. The server and station use the same SSID and password.
2. The server console shows a station join and `Client registered`.
3. Each station has a unique non-zero board ID.
4. The host opened the server CDC ACM device, not the CH347 console.
5. After a Wi-Fi change, allow time for the station to reconnect.

Use `show` to inspect the number of discovered stations:

**Host PC input (`host_bridge_tty`):**

```text
uwb) show
```

### Multiple stations appear and I do not know which virtual COM to use

By default, every station is allowed and has its own `virtual_com` path. Run `show` and identify each station by its `wifi_mac`, `board_id`, and `virtual_com` values. To expose only one station while the host is running:

**Host PC input (`host_bridge_tty`):**

```text
uwb) show
uwb) filter aa:bb:cc:dd:ee:02
```

Only that station will have a `virtual_com` path. Other stations remain visible but show `status=filtered`:

**Host PC output (`host_bridge_tty`):**

```text
board_id=2 wifi_mac=aa:bb:cc:dd:ee:03 baud=115200 status=filtered
```

To allow only selected stations at startup, repeat `--station-mac`:

```sh
$ tools/uart_wifi_bridge/host_bridge_tty \
  --usb /dev/ttyACM2 \
  --station-mac aa:bb:cc:dd:ee:02 \
  --station-mac aa:bb:cc:dd:ee:03
```

To allow every station again:

**Host PC input (`host_bridge_tty`):**

```text
uwb) filter all
```

Filter and PTY behavior:

- With no `--station-mac` option, every station is allowed.
- PTYs for newly filtered stations are closed.
- PTYs for newly allowed stations are created automatically.
- Stations that remain allowed keep their existing PTYs.
- A reconnecting station reuses its PTY while it remains allowed.
- Filters are not saved on the host; specify them again on the next run if needed.
- Wi-Fi changes are global and are not limited by the station MAC filter.

### `status=filtered` appears instead of `virtual_com`

The station is not in the MAC allowlist. Allow every station:

**Host PC input (`host_bridge_tty`):**

```text
uwb) filter all
```

Or allow its MAC address:

**Host PC input (`host_bridge_tty`):**

```text
uwb) filter aa:bb:cc:dd:ee:02
```

### `wifi_status=1` appears

This can indicate a station preparation failure, preparation timeout, SoftAP restart failure, or frame loss on the existing transport path. Check the current state and retry:

**Host PC input (`host_bridge_tty`):**

```text
uwb) show
```

Also inspect station registration and `[UWB] Wi-Fi update` messages on the server console. Intermittent payload/frame loss remains in the current implementation, so retry a failed configuration command only after confirming the connection state.


### `baud_ack ... status=1` appears

The baud may be unsupported by the physical UART or the station may be disconnected. Check the application-selected baud and the station status reported by `show`. Change the baud in the serial application to retry, or reconnect the station so the host reapplies the current application setting.

### The board returns to the default SSID after reboot

A missing or invalid board configuration file causes fallback to defaults. Confirm that the Wi-Fi change returned `wifi_status=0` and that SmartFS is mounted correctly at `/mnt`.

### The host cannot open `/dev/ttyACM*`

- Confirm that the server board is connected over USB and has finished booting. The server CDC ACM device does not exist before the server boots.
- Check the server USB connection and assigned device number.
- Check device permissions.
- Confirm that the device is the `TizenRT UART WiFi Bridge` CDC ACM interface, not the CH347 download console.
- Check whether another `host_bridge_tty` process is already using the device.

### Some payload data is lost

Intermittent payload/frame loss is a known issue in the existing transport path, separate from virtual COM and Wi-Fi configuration features. Test one-byte round trips and your actual payload sizes separately. Do not assume that a failed Wi-Fi configuration command and UART payload loss have the same root cause.

## 5. Related Files

| File | Purpose |
|---|---|
| `host_bridge_tty.c` | Host daemon, PTY management, CLI, and interactive control |
| `README.md` | This user guide |
| `../../apps/examples/uart_wifi_bridge/` | Server/station firmware and board-side persistent configuration |

## Appendix A. Default Network Settings

| Item | Default |
|---|---|
| SSID | `TIZENRT_UART_BRIDGE` |
| Channel | 6 |
| Server address | `192.168.47.1:5000` |
| Station UART | Configured UART device, default `/dev/ttyS2`; initial baud 115200 8N1 until the serial application selects a rate |

> **The default SSID and password are development values intended only for initial onboarding. Always change the SSID before using the bridge.**
>
> The literal default SSID is shown exactly as implemented for compatibility. It does not restrict the tool to a particular board.

## Appendix B. Host Command Reference

### Startup syntax

```sh
$ tools/uart_wifi_bridge/host_bridge_tty \
  --usb <Server-CDC-ACM> \
  [--station-mac <MAC>]... \
  [--ssid <SSID> --password <PASS>]
```

| Option | Description |
|---|---|
| `--usb <device>` | Server USB CDC ACM device. Required |
| `--station-mac <MAC>` | Allow a station MAC address. May be repeated |
| `--ssid <SSID>` | Set a new server SoftAP SSID |
| `--password <PASS>` | Set a new Wi-Fi password of 8 to 64 characters |
| `--help` | Print a summary of startup options and interactive commands |

### Interactive commands

The following commands are entered on standard input while `host_bridge_tty` is running. When standard input is a terminal, the program prints the `uwb) ` prompt before each command. Examples include that prompt explicitly. Piped standard input does not print a prompt, which keeps scripted output and automated tests unchanged.

| Command | Description |
|---|---|
| `show` | Show server, station, baud, PTY, and filter status |
| `wifi <ssid> <password>` | Change Wi-Fi settings on every station and the server |
| `filter <station-mac>` | Allow only the specified station |
| `filter all` | Allow every station |
| `quit` | Stop the daemon and remove its virtual COM ports |

Example input session:

**Host PC input (`host_bridge_tty`):**

```text
uwb) show
uwb) filter aa:bb:cc:dd:ee:02
uwb) filter all
uwb) wifi my-bridge-ap my-strong-password
uwb) quit
```

## Appendix C. Configuration Storage Locations

### Board storage

| Location | Stored by | Contents |
|---|---|---|
| `/mnt/uwb_server.cfg` | Server board | SoftAP SSID, password, and channel |
| `/mnt/uwb_station.cfg` | Station board | AP SSID and password, and optional server MAC |
| `/mnt/uwb_station.pending` | Station board | Pending Wi-Fi settings that have not yet been applied |

The first two files contain persistent settings. The pending file is temporary coordination state used during a Wi-Fi change.

### Host storage

`host_bridge_tty` does not create a host-side configuration file. The following values are not saved on the host:

- Wi-Fi SSID or password
- Station MAC filters
- Board ID to PTY path mappings

Wi-Fi settings are read from the boards. UART baud is runtime-only on both the host and station and follows each serial application's PTY setting. Supply filters and other startup options again on the next host run when needed.
