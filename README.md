# chiaki-ng saaiqSAS Variant

A modified [chiaki-ng](https://github.com/chiaki-ng/chiaki-ng) client for PlayStation Remote Play. This variant adds LAN browser streaming and shared controls, along with a refreshed desktop interface and portable Windows support.

## What's included

### Browser streaming

- Stream an active Chiaki Remote Play session to browsers on the local network using WebRTC.
- Let multiple browsers watch the same session without opening additional Remote Play connections to the console.
- Transfer control between viewers with **Get control**. The previous controller becomes a spectator and can keep watching.
- Use touch controls or a browser-connected gamepad. The responsive layout adapts to smaller screens.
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
5. Select **Get control** to play from the browser. Other viewers can continue watching.

The server tries port 80 first and falls back to 8080. For example, open `http://192.168.1.100` or `http://192.168.1.100:8080` using your host PC's address. If both ports are occupied, the server cannot start. Windows Firewall may ask for local network access.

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
