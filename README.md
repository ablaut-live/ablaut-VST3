# ablaut for vMix (VST3)

A VST3 plugin for vMix on Windows x64 that connects a vMix audio input to [ablaut](https://github.com/silvansan/ablaut-Studio):

- **Send:** the audio of the vMix input the plugin sits on is published to an ablaut channel, exactly like the speaker page does.
- **Return:** the audio of another ablaut channel (for example the interpreter's language) comes back out of the plugin into vMix.

It is a plain LiveKit client. It asks the ablaut server for tokens through the same public endpoints the speaker page and the app use, so the server needs no changes.

## Download

Get `Ablaut-vMix-Setup.exe` from the [latest release](../../releases/latest). There is also `Ablaut-vMix-windows-x64.zip` for a manual install.

## Install

Run `Ablaut-vMix-Setup.exe`. It puts the plugin in `C:\Program Files\Common Files\VST3\` and, if you want, the standalone app in `C:\Program Files\Ablaut`. If vMix is open, Setup offers to close it. Uninstall it from Windows Settings, Apps.

Manual install from the zip:

1. Unzip.
2. Copy the whole `Ablaut.vst3` folder to `C:\Program Files\Common Files\VST3\`. Keep the folder as it is: the plugin loads `ablaut_bridge.dll`, `livekit.dll` and `livekit_ffi.dll` from inside it.
3. Restart vMix.
4. On the input you want to send, open the audio settings, add a VST3 plugin and choose **Ablaut**.

`Standalone\Ablaut.exe` is the same plugin as a small app with its own audio device picker, handy for testing without vMix.

## Use

Each plugin instance has a **Mode** and a **Languages** layout.

| Mode | What it does | The vMix audio |
| --- | --- | --- |
| Send | Publishes the audio to ablaut channels | passes through unchanged |
| Receive | Plays ablaut channels into vMix | received audio replaces the input on the channels it goes to |
| Send + Receive | Both | as in Receive |

| Languages | Channels |
| --- | --- |
| 1 language | One speaker link and one listener link. **Send from** picks the L+R mix, Left or Right; **Receive to** picks Both, Left or Right. The side not received to passes through unchanged. |
| 2 languages (L / R) | Left and right each get their own speaker link and listener link: Left is sent to the left channel's speaker link and the left listener link plays on Left, the same for Right. |

So a bus that carries one language on each side (for example to two VB-Cables) can send both languages to two ablaut channels with one instance, and another instance can bring two languages back, one per side. Use as many instances as you need.

**Event link**: paste any link of the event (for example `https://<server>/listen/<event>`) and press **Load channels**. Each speaker and listener link then gets a channel list next to it: picking a channel fills in the link. You can still paste or edit links by hand.

Links are the ones ablaut shares: speaker links `https://<server>/speak/<event>/<channel>`, listener links `https://<server>/listen/<event>/<channel>`. The password field next to each link is only needed when that channel has one.

| Control | Default | Meaning |
| --- | --- | --- |
| Receive level | 0 dB | Gain on the received audio |
| Keep input | off (-60 dB) | How much of the original audio stays under the received audio on the channels it goes to |
| Buffer | 80 ms | Jitter cushion for received audio. Raise it if the dropout counter climbs |

Press **Connect**. Each link shows its own status and meter. Tick **Connect when vMix starts** and save the vMix preset: the instance then connects by itself whenever vMix opens that preset (set vMix to open the last preset at startup for a hands-free start). Passwords are stored in the vMix preset.

A link without a speaker session can play public channels, or password channels with the listener password. In Send + Receive mode the speaker session also lets it play non-public channels of the same event.

## Ablaut Companion

A small Windows tray app with the same engine and window as the plugin, for when you don't want ablaut inside vMix (it can be updated or restarted while vMix keeps running).

- **Audio in**: a microphone, a cable (for example `CABLE-C Output`, carrying a vMix bus), or under *What a playback device plays* any playback device. That last option records what vMix (or anything else) sends to that device, so a vMix bus routed to an output device can be sent without an extra cable.
- **Driver: ASIO** instead of Windows audio: pick an ASIO driver (for example `VB-Matrix VASIO-8`) and a channel pair for audio in and for audio out. Driver, pairs and sample rate come from the ASIO driver, so it runs on the same clock as the rest of your ASIO routing.
- **Audio out**: where received audio plays, for example a VB-Cable input that vMix uses as an audio input. *None* sends only.
- Mode, Languages, links, channel lists and controls work as in the plugin. In 2-language mode, the left and right of the audio in are the two languages, and so are the left and right of the audio out.
- **Start with Windows** starts it hidden in the tray. **Connect when the app starts** reconnects by itself. Closing the window keeps it running in the tray; quit from the tray icon's right-click menu.

In Send mode the app plays nothing, so a device can't hear itself.

Settings are saved in `%APPDATA%\Ablaut\Companion.xml`.

## How it works

- `plugin/` is the JUCE plugin. Each language is an `AblautLane` with its own thread and LiveKit rooms. The audio thread only writes to and reads from lock-free FIFOs. A background thread fetches tokens over HTTPS, cuts the send audio into 10 ms frames and hands them to LiveKit.
- `bridge/` is a small DLL with a C API around the [LiveKit C++ SDK](https://github.com/livekit/client-sdk-cpp). The plugin loads it from its own bundle folder at runtime, so the LiveKit DLLs are found whatever folder vMix runs from.
- Send: `POST /api/speaker/verify-password` (if a password is set, keeping the session cookie), then `POST /api/livekit/speaker-token`, then one microphone track published mono at the vMix sample rate, DTX off and RED on like the speaker page.
- Receive: `POST /api/listener/verify-password` if a listener password is set, then `POST /api/livekit/listener-token` (in Send + Receive mode with `speakerPublishChannelSlug`, so a speaker can monitor other channels of the same event). The newest audio track in the room is played.
- Both links retry every 5 seconds after a failure; LiveKit handles short network drops itself.

## Build

Needs Visual Studio 2022 (or its Build Tools) with the C++ workload, CMake 3.25+ and git.

```powershell
.\scripts\fetch-deps.ps1
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

The bundle lands in `build\Ablaut_artefacts\Release\VST3\Ablaut.vst3`. `build\Release\bridge_smoke.exe <bundle\Contents\x86_64-win>` checks that the bridge and LiveKit load from the bundle.

Pushing a `v*` tag builds a release zip through GitHub Actions.

## License

AGPL-3.0-or-later, like ablaut itself. JUCE is used under its AGPLv3 option; the LiveKit SDK is Apache-2.0. ASIO support uses the Steinberg ASIO SDK header bundled with JUCE, under the SDK's GPLv3 option. ASIO is a trademark of Steinberg Media Technologies GmbH.
