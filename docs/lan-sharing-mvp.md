# LAN sharing

Chiaki maintains one Remote Play connection to the console. Browsers connect to the host PC to receive H.264 video and send controller input over WebRTC. Multiple viewers can watch concurrently. One browser at a time holds controller access, and another viewer can take it over.

## Access

The server listens on IPv4 port 80, then tries 8080 if port 80 is unavailable. Open the address displayed in Chiaki. HTTP and WebSocket signaling share that port. WebRTC media also needs a working local network path. The server starts with the desktop application when built with `CHIAKI_ENABLE_LAN_SHARE=ON`.

**There is no authentication.** Any client that can reach the server can view the stream, request control, and access the available Chiaki controls. Keep it on a trusted network and do not forward the port to the internet. Use firewall rules to limit access where appropriate. The app does not send PSN credentials or registration keys to browsers.

## Build and portable data

```sh
cmake -S . -B build -DCHIAKI_ENABLE_LAN_SHARE=ON
cmake --build build --config Release --target chiaki
```

The optional feature fetches libdatachannel v0.25.0 during configuration. The Windows deployment script places `portable.txt` beside `chiaki.exe`. With this marker, settings, logs and the displayed URL are stored under `data/` beside the executable. Keep that directory private.

## Integration

- `LanShareServer` serves the browser page and coordinates WebRTC peers and control ownership.
- `StreamSession` forwards encoded video samples and merges browser input with local controller state.
- Control is released on browser disconnect, and input messages are bounded and rate-limited.
- Preserve upstream and dependency license notices when distributing builds.
