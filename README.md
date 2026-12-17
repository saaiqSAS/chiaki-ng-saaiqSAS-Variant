# chiaki-ng saaiqSAS Variant

A modified [chiaki-ng](https://github.com/chiaki-ng/chiaki-ng) client for PlayStation Remote Play. This variant adds LAN browser streaming and shared controls, along with a refreshed desktop interface and portable Windows support.

## What's included

### Browser streaming

- Stream an active Chiaki Remote Play session to browsers on the local network using WebRTC.
- Hear shared game audio through an Opus stream. Use **Enable sound** in the browser menu if autoplay is blocked.
- Let multiple browsers watch the same session without opening additional Remote Play connections to the console.
- Transfer control between viewers with **Get control**. The previous controller becomes a spectator and can keep watching.
- Enter a short name when joining. Every viewer sees who currently holds control.
- Play with touch controls, a keyboard, or an Xbox, DualShock 4 or DualSense controller connected to the browser device. The responsive layout adapts to smaller screens.
- On-screen controls appear when touching the screen or hovering the video with a mouse. Keyboard and gamepad input keep them hidden.
- Rebind keyboard keys and configure nonstandard gamepads under **Input settings** in the browser menu.
- Target 30 fps for browser video. Each viewer adapts independently from 720p down to 144p. Choose a lower **Video limit** in the menu to save bandwidth.
- Reduce video and audio bitrates together when connections weaken. Audio uses 20 ms Opus packets, and stale media is dropped to limit latency.
- Open the browser menu for fullscreen, console selection, connection and disconnection controls.
- Connect using the host PC's IP address without a pairing code.

### Desktop improvements

- A refreshed home screen with a compact toolbar and **saaiqSAS Variant** wordmark.
- Updated console cards and a scrollable console list.
- Quick profile switching from the home screen.
- Improved LAN address display and a copy-link button.
- Fixes for the stale stream image appearing behind settings after disconnecting.

### Windows portable mode

The portable package includes `portable.txt` beside `chiaki.exe`. When the marker is present, settings, logs and the LAN address are stored in the adjacent `data/` directory. Keep this directory private when sharing the package.

## Getting started

1. Extract the Windows portable package to a folder.
2. Launch `chiaki.exe`.
3. Register your PlayStation and start Remote Play as usual.
4. Open the LAN address shown in Chiaki on a browser connected to the same network.
5. Enter a display name and select **Get control** to play. Other viewers can continue watching.

### Playing over Tailscale

Use a trusted tailnet and restrict access to the intended players. Run `tailscale ip -4` on the host and open that address in the browser with the same scheme and port as the LAN link. For HTTPS, the certificate must cover the Tailscale address. Check [Tailscale connection types](https://tailscale.com/docs/reference/connection-types) with `tailscale ping <host-address>` from each viewer. A direct route usually gives the lowest delay. Never expose the sharing port to the public internet.

Start with **Auto**. The browser menu shows frame rate, media bitrate, round-trip time (RTT), video jitter buffer delay, packet loss and the host's latest processing time. These numbers describe different parts of playback. A steady high RTT mostly reflects the route. If the buffer or packet loss rises, try a 540p or 360p limit. Muting sound in the menu stops outgoing audio to that viewer. If a network interruption leaves playback behind, **Resync stream** briefly reconnects just that browser to clear its buffers.

### Keyboard and gamepads

Keyboard defaults use Space, E, Q and R for Cross, Circle, Square and Triangle. Arrow keys control the D-pad, WASD the left stick, and I/J/K/L the right stick. Keys 1/2 are L1/R1, 3/4 are L2/R2, Shift keys click the sticks, Enter is Options, Backspace is Share, Tab is the touchpad click and P is PS. Change these under **Input settings**.

Browsers generally expose gamepads only in a secure context. For LAN devices, set up HTTPS on the host with PowerShell 7.2 or newer. From the portable folder, run `pwsh -File .\enable-lan-https.ps1 -Address 192.168.1.100` using the host address displayed in Chiaki. Restart Chiaki and open its new `https://` address on port 8443. Trust the generated `lan-share-root.cer` on each client using that device or browser's certificate settings. Verify the SHA-256 fingerprint printed by the script before trusting it. Firefox may require importing the root under Authorities. Keep `lan-share-key.pem` private and copy only the public root certificate to clients. Regenerate and trust a new root if the host IP changes.

Press a controller button after opening the page to make it visible to the browser. Some browser or operating-system shortcuts reserve the PS/Guide button. Use the keyboard binding or the on-screen PS button if it is unavailable.

The HTTP server tries port 80 first and falls back to 8080. For example, open `http://192.168.1.100` or `http://192.168.1.100:8080` using your host PC's address. Plain HTTP works for viewing and keyboard input but may not expose gamepads. If both ports are occupied, the server cannot start. Windows Firewall may ask for local network access.

Adaptive video tries Intel Quick Sync at 540p and above for H.264, with FFmpeg's `libx264` or `libopenh264` as the CPU fallback. Set `CHIAKI_LAN_ENCODER=software` before launching Chiaki to force CPU encoding. VP8 uses `libvpx`. Browsers without H.264 WebRTC support can use VP8. If a compatible encoder is unavailable, Chiaki can forward the console's encoded stream to a browser that supports it. The 30 fps target is best effort and depends on the console link, host CPU and viewer devices. The host decodes the source once for browser streaming and shares each active codec and resolution across viewers.

Browser audio is shared with every viewer and uses approximately 20–40 kbps per viewer, plus network overhead. Browsers may require a click to enable sound. Viewer names are display labels and are not authenticated.

## Network security

**LAN sharing has no authentication.** Anyone who can reach the server can view gameplay, request control and use the available Chiaki controls. Use a trusted network, restrict access with firewall rules where appropriate, and never forward the sharing port to the internet.

## Build from source

Clone the repository with its submodules:

```sh
git clone --recursive https://github.com/saaiqSAS/chiaki-ng-saaiqSAS-Varient.git
cd chiaki-ng-saaiqSAS-Varient
```

Install the platform dependencies described in the upstream build documentation. The [Windows MSYS2 workflow](.github/workflows/build-msys2.yml) lists the Windows dependencies and deployment steps.

Enable LAN sharing when configuring CMake:

```sh
cmake -S . -B build -DCHIAKI_ENABLE_LAN_SHARE=ON
cmake --build build --config Release --target chiaki
```

LAN sharing is optional and disabled by default in CMake. The enabled build fetches libdatachannel v0.25.0. Existing upstream workflows may build without LAN sharing unless the option is set explicitly.

See [LAN sharing notes](docs/lan-sharing-mvp.md) for implementation details.

## Credits and license

This project builds on [chiaki-ng](https://github.com/chiaki-ng/chiaki-ng) and its contributors. The original license and notices are in [COPYING](COPYING) and [LICENSES](LICENSES). Modified distributions must comply with the applicable license terms.

This project is not affiliated with or endorsed by Sony Interactive Entertainment.
