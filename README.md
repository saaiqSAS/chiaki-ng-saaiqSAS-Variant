# Chiaki-ng saaiqSAS Variant

**Play your PlayStation through Chiaki, then share that Remote Play session with browsers on your local network.**

This is a modified version of [chiaki-ng](https://github.com/chiaki-ng/chiaki-ng). Chiaki runs on a Windows PC and connects to your PS4 or PS5. A phone, tablet, laptop, or another PC on the same LAN can open the address shown in Chiaki to watch and play in a browser. No separate Chiaki installation is needed on the browser device.

The browser sharing idea was inspired by [PS4Upload](https://github.com/phantomptr/ps4upload). This is an independent chiaki-ng fork: it uses Chiaki's normal Remote Play connection and does **not** require a jailbroken console or the PS4Upload software.

## How this fork differs from chiaki-ng

The original chiaki-ng is a PlayStation Remote Play client. This variant adds a browser sharing layer around **one** Chiaki session:

| Feature | What it does |
| --- | --- |
| Browser video and audio | Watch the active Remote Play session from other devices on your LAN. |
| Multiple viewers | Several browsers can watch the same session while Chiaki keeps one connection to the PlayStation. |
| Shared control | One browser controls at a time. Another viewer can select **Take control**, and the previous controller keeps watching. |
| Named viewers | Enter a name when joining so everyone can see who currently has control. |
| Browser input | Use touch controls, keyboard, or a browser-supported Xbox, DualShock 4, or DualSense controller. |
| Chiaki controls in the browser | Connect to a paired console, disconnect, and manage the session from the **☰** menu. |
| Stream quality | Choose resolution up to 1080p, a frame rate cap up to 60 fps, video quality, and audio quality. Auto can adjust each setting independently. |
| Desktop improvements | Updated home and settings screens, a scrollable console list, quick profile switching, and a prominent LAN address. |

## Quick start: Windows and LAN

You need a PS4 or PS5 set up for Remote Play, a **Windows x86_64** PC to run Chiaki, and browser devices on the same local network. The PC must stay on while others are watching.

1. Download this fork's Windows ZIP from [Releases](https://github.com/saaiqSAS/chiaki-ng-saaiqSAS-Varient/releases) and extract the **whole ZIP** to a folder.
2. Run `chiaki.exe`. Allow local network access if Windows Firewall asks.
3. Register your PlayStation in Chiaki if you have not already, then connect to it as you normally would. The console must be registered in the **PC app**, not in each browser.
4. Find the **LAN browser address** on Chiaki's home screen. On another device connected to the same LAN, type that address into a browser. You can use **Copy link** if it is easier.
5. Enter a viewer name. The **☰** menu opens when you join. Select **Enable sound** if the browser blocks audio.
6. To play, open **☰** and select **Get control** or **Take control**. Everyone else can continue watching.

The displayed address is the one to use. Usually it looks like `http://192.168.1.100`; if port 80 is busy, Chiaki tries port 8080 and the address will include `:8080`. There is no pairing code. The address is the **PC's** LAN address, not the PlayStation's address.

### Playing and managing the session

- **Touch:** On-screen controls appear when you touch the stream. On a computer, hover the video with a mouse to show them.
- **Keyboard:** Arrow keys move the D-pad; WASD moves the left stick. Open **☰ → Input settings** to view or change the other bindings.
- **Gamepad:** Connect the controller to the **browser device**, open the page, and press a controller button. Browser gamepads on a LAN address generally need HTTPS; see [Enable HTTPS for browser gamepads](#enable-https-for-browser-gamepads).
- **Session actions:** Open **☰ → Chiaki controls** to view paired consoles and connect or disconnect. The viewer holding control can use these actions.
- **Stream quality:** Open **☰ → Stream quality** in the browser. Each viewer can choose and save their own settings.
- **Play in your browser:** Chiaki stays on the console list and shows when the PlayStation connects. Open the browser link to play, or select **Disconnect** in the desktop app to end the session.
- **Video passthrough:** In the browser menu, set **Video mode** to **Passthrough** to use the console’s original H.264 video. Each browser can switch back to **Transcoded** for per-viewer video settings or if its H.264 support does not match the console stream.

### Tune the stream

| Setting | Options |
| --- | --- |
| Resolution | Auto, 1080p, 720p, 540p, 360p, 240p, 144p |
| Maximum frame rate | Auto, 20, 25, 28, 30, 35, 40, 50, 60 fps |
| Video quality | Auto, Low, Standard, High, Ultra |
| Audio quality | Auto, Low (24 kbps), Medium (40 kbps), High (80 kbps) |
| Playback buffer | Auto, Fast, Smooth |

Fixed settings stay selected under poor network conditions. Settings on Auto can adjust independently for each viewer. Auto video starts at up to 720p and 30 fps. For a predictable lower-bandwidth starting point, try 540p, 30 fps, and Medium audio.

Higher values need more bandwidth and processing power. A frame rate cap depends on how many frames the PlayStation sends and the host can encode. For genuine 1080p or 60 fps, also choose a matching Remote Play source profile in Chiaki. A smaller source is scaled to the selected browser resolution.

For a sharper picture at the same resolution, raise **Video quality**. At 1080p and 30 fps, Standard targets 3.5 Mbps, High targets 7 Mbps, and Ultra targets 10.5 Mbps per viewer. At a 60 fps cap, those targets double. The menu shows the target alongside measured playback stats.

If playback pauses and jumps even at a low resolution, try **Playback buffer → Smooth** on a browser that supports the WebRTC buffer setting. It absorbs short arrivals out of order at the cost of a little more viewing delay. **Console frames lost** indicates missing frames on the PlayStation-to-PC connection. The browser's packet loss statistic measures the PC-to-browser connection.

## Enable HTTPS for browser gamepads

Browsers may not make gamepads available to a page opened over plain `http://` on another LAN device. Video, audio, keyboard, and touch can still work over HTTP. To use a gamepad, enable the included HTTPS option:

1. Install PowerShell **7.2 or newer** on the Chiaki PC.
2. In the extracted Chiaki folder, run the following command in PowerShell, replacing the example IP with the PC's LAN address shown in Chiaki:

   ```powershell
   pwsh -File .\enable-lan-https.ps1 -Address 192.168.1.100
   ```

3. Verify the SHA-256 certificate fingerprint printed by the script. Trust the generated **public** `lan-share-root.cer` on each browser device. Firefox may need it imported under **Authorities**.
4. Restart Chiaki and open its new `https://` address, normally on port **8443**. Press a gamepad button after opening the page.

Keep `lan-share-key.pem` private on the host PC. Share only the public certificate with browser devices. If the PC's LAN IP changes, generate and trust a new certificate for the new address.

## Troubleshooting

| Problem | Check |
| --- | --- |
| Browser cannot open the address | Confirm both devices are on the same LAN, use the exact address displayed in Chiaki, and allow Chiaki through the PC's local firewall. Guest Wi-Fi networks may isolate devices. |
| Page opens but there is no PlayStation video | Start a Remote Play session in Chiaki first. Try **☰ → Retry video** if offered. |
| No sound | Open **☰ → Enable sound**; browsers sometimes require a click before playing audio. |
| Gamepad does not appear | Use the HTTPS setup above, reconnect the controller to the browser device, and press a button after opening the page. Some browsers reserve the PS/Guide button. |
| Playback lags or freezes | Switch the affected settings to **Auto**, or try a lower resolution and frame rate. Check the stream stats in **☰**. |
| Someone else is playing | The name in **☰** shows who has control. Select **Take control** to take over, or watch as a viewer. |

## LAN access and privacy

**Browser sharing has no password or authentication.** Anyone who can reach the Chiaki sharing server can watch, request control, and use the available Chiaki session actions. Use it only on a trusted LAN. Do not forward its port to the public internet. Viewer names are display labels, not identities.

The Windows portable package keeps its settings and logs in `data/` beside `chiaki.exe` when `portable.txt` is present. Keep that folder private if you share a copy of the package.

## Build from source

Clone the repository and its submodules:

```sh
git clone --recursive https://github.com/saaiqSAS/chiaki-ng-saaiqSAS-Varient.git
cd chiaki-ng-saaiqSAS-Varient
```

Install the dependencies in the [upstream build guide](https://streetpea.github.io/chiaki-ng/setup/installation/) or use the [Windows MSYS2 workflow](.github/workflows/build-msys2.yml) as a reference. Enable browser sharing explicitly when configuring CMake:

```sh
cmake -S . -B build -DCHIAKI_ENABLE_LAN_SHARE=ON
cmake --build build --config Release --target chiaki
```

`CHIAKI_ENABLE_LAN_SHARE` is off by default for source builds. For protocol, encoder, and network details, see the [LAN sharing notes](docs/lan-sharing-mvp.md).

## Credits and license

This fork is built on [chiaki-ng](https://github.com/chiaki-ng/chiaki-ng) and its contributors, with browser sharing inspired by [PS4Upload](https://github.com/phantomptr/ps4upload). The original license and notices are in [COPYING](COPYING) and [LICENSES](LICENSES). This project is not affiliated with or endorsed by Sony Interactive Entertainment.
