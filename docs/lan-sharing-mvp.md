# LAN sharing

Chiaki maintains one Remote Play connection to the console. Browsers connect to the host PC to receive H.264 video and Opus audio and send controller input over WebRTC. Multiple viewers can watch concurrently. One browser at a time holds controller access, and another viewer can take it over. Each viewer enters a short display name, and everyone can see who holds control.

## Access

The server listens on IPv4 port 80, then tries 8080 if port 80 is unavailable. Open the address displayed in Chiaki. HTTP and WebSocket signaling share that port. WebRTC media also needs a working local network path. The server starts with the desktop application when built with `CHIAKI_ENABLE_LAN_SHARE=ON`.

For browser gamepads over LAN, run `enable-lan-https.ps1` with the host IPv4 address using PowerShell 7. Restart Chiaki to enable HTTPS on port 8443. Trust the generated public root certificate on each client after verifying its fingerprint. Keep the private key on the host. See the README for setup details.

Browser input supports configurable keyboard bindings and standard or manually mapped gamepads. Browser video targets 30 fps with a shared 720p, 540p, 360p, 240p and 144p resolution ladder. Visible browsers report playback and network statistics. Sustained poor reports lower the shared resolution and sustained good reports allow recovery. The host uses FFmpeg `libx264` or `libopenh264` for H.264, `libvpx` for VP8 and `swscale`. VP8 supports browsers without H.264 WebRTC. Without a working encoder, the server can forward the console stream to a compatible browser.

Audio is encoded once as 20 ms Opus packets and sent to each viewer at approximately 20–48 kbps per viewer, plus network overhead. Its bitrate follows the shared quality level. Bounded queues discard stale media to keep latency low. If a browser blocks autoplay, select **Enable sound** in the browser menu. Touch controls appear on touch or mouse hover and hide when using a keyboard or gamepad.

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
