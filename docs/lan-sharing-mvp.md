# LAN sharing

Chiaki maintains one Remote Play connection to the console. Browsers connect to the host PC to receive H.264 or VP8 video and Opus audio and send controller input over WebRTC. Multiple viewers can watch concurrently. One browser at a time holds controller access, and another viewer can take it over. Each viewer enters a short display name, and everyone can see who holds control.

## Access

The server listens on IPv4 port 80, then tries 8080 if port 80 is unavailable. Open the address displayed in Chiaki. HTTP and WebSocket signaling share that port. WebRTC media also needs a working local network path. The server starts with the desktop application when built with `CHIAKI_ENABLE_LAN_SHARE=ON`.

For browser gamepads over LAN, run `enable-lan-https.ps1` with the host IPv4 address using PowerShell 7. Restart Chiaki to enable HTTPS on port 8443. Trust the generated public root certificate on each client after verifying its fingerprint. Keep the private key on the host. See the README for setup details.

## Streaming and controls

Each browser negotiates one WebRTC peer connection for video, Opus audio and controller data. The WebSocket carries signaling, app commands and quality feedback. Keyboard and touch edges send immediately. Gamepads are sampled every 12 ms. The unordered data channel sends full controller snapshots with zero retransmissions. The sender repeats changed states, refreshes held inputs and slows down while idle. A host watchdog releases stale input after roughly half a second.

Each binary snapshot is 20 bytes, little endian. It contains the ownership generation and packet sequence (two unsigned 32-bit fields), the button mask (unsigned 16-bit), four signed 16-bit stick axes and two unsigned 8-bit triggers. Old generations and sequence numbers are discarded. Reload the viewer page after upgrading the host.

The browser video pipeline decodes the console stream once and feeds one latest-frame slot per codec. Each active combination of codec, resolution, frame rate, and video quality is encoded once and delivered to all matching viewers. The host tries Intel Quick Sync for H.264 at 540p and above, falls back to libx264 or libopenh264, and uses libvpx for VP8. Software mode can be selected with the environment variable `CHIAKI_LAN_ENCODER=software`. The negotiated codec and a sample of host processing time are shown in the menu.

| Resolution | Standard video bitrate target per viewer at 30 fps |
| --- | ---: |
| 1080p | 3,500 kbps |
| 720p | 1,600 kbps |
| 540p | 900 kbps |
| 360p | 400 kbps |
| 240p | 220 kbps |
| 144p | 96 kbps |

Low uses 60% of the Standard target, High uses twice the Standard target, and Ultra uses three times the Standard target. Caps higher than 30 fps scale the target in proportion to the cap. The encoder sends available source frames up to the selected frame rate. Resolution is the encoded output size even if the console sends a smaller source.

Each visible browser reports decoded frames, loss, jitter, receive bitrate, buffer delay and RTT. Auto starts at up to 720p and 30 fps with Standard video quality and can reduce resolution, frame rate, video quality, or audio quality independently of any fixed options. Congestion detection considers RTT increases relative to that route's baseline. A 9 Mbps planning budget can lower the Auto tier as viewer count grows. Fixed settings can exceed that budget. Keyframes, audio, control, retransmissions and transport overhead affect actual upload.

Opus uses 20 ms packets at a target of 24, 40, or 80 kbps per listening viewer. The encoder for each quality tier is shared across viewers who use it. Low audio uses mono encoding for stereo sources. Muting via the menu stops audio packets for that browser. If autoplay is blocked, select **Enable sound**.

## Access control

**There is no authentication.** Any client that can reach the server can view the stream, request control, and access the available Chiaki controls. Keep it on a trusted network and do not forward the port to the internet. Use firewall rules to limit access where appropriate. The app does not send PSN credentials or registration keys to browsers.

## Build and portable data

```sh
cmake -S . -B build -DCHIAKI_ENABLE_LAN_SHARE=ON
cmake --build build --config Release --target chiaki
```

The optional feature fetches libdatachannel v0.25.0 during configuration. The Windows deployment script places `portable.txt` beside `chiaki.exe`. With this marker, settings, logs and the displayed URL are stored under `data/` beside the executable. Keep that directory private.

## Integration

- `LanShareServer` serves the browser page and coordinates WebRTC peers and control ownership.
- `StreamSession` forwards video samples and decoded audio and merges browser input with local controller state.
- Control is released on browser disconnect, and input messages are bounded and rate-limited.
- Preserve upstream and dependency license notices when distributing builds.
