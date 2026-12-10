# ablaut for vMix (VST3)

A VST3 plugin for vMix on Windows x64 that connects a vMix audio input to [ablaut](https://github.com/silvansan/ablaut-Studio):

- **Send:** the audio of the vMix input the plugin sits on is published to an ablaut channel, exactly like the speaker page does.
- **Return:** the audio of another ablaut channel (for example the interpreter's language) comes back out of the plugin into vMix.

It is a plain LiveKit client. It asks the ablaut server for tokens through the same public endpoints the speaker page and the app use, so the server needs no changes.

## Download

Get `Ablaut-vMix-windows-x64.zip` from the [Releases](../../releases) page (or from the latest successful run under **Actions**).

## Install

1. Unzip.
2. Copy the whole `Ablaut.vst3` folder to `C:\Program Files\Common Files\VST3\`. Keep the folder as it is: the plugin loads `ablaut_bridge.dll`, `livekit.dll` and `livekit_ffi.dll` from inside it.
3. Restart vMix.
4. On the input you want to send, open the audio settings, add a VST3 plugin and choose **Ablaut**.

`Standalone\Ablaut.exe` is the same plugin as a small app with its own audio device picker, handy for testing without vMix.

## Use

Each plugin instance does one job, chosen with **Mode**:

| Mode | What it does | The vMix audio |
| --- | --- | --- |
| Send | Publishes this input's (or bus's) audio to an ablaut channel | passes through unchanged |
| Receive | Plays an ablaut channel into vMix | the received audio replaces the input on the channels picked in "Receive to" |
| Send + Receive | Both at once on one input | as in Receive |

Use as many instances as you need, for example one Send instance on the floor mic and one Receive instance per language on separate inputs or buses.

**Send** fields: the channel's speaker link `https://<server>/speak/<event>/<channel>`, the speaker password if it has one, and **Send from**: the L+R mix, or only the left or right channel (for a bus that carries a different language on each side).

**Receive** fields: the channel's listener link `https://<server>/listen/<event>/<channel>`, the listener password if it has one, and **Receive to**: both channels, or only left or only right (the other side passes through unchanged, so two Receive instances can put two languages on one bus, one per side).

| Control | Default | Meaning |
| --- | --- | --- |
| Receive level | 0 dB | Gain on the received audio |
| Keep input | off (-60 dB) | How much of the original audio stays under the received audio on the channels it goes to |
| Buffer | 80 ms | Jitter cushion for received audio. Raise it if the dropout counter climbs |

Press **Connect**. Each section shows its own status and meter. Tick **Connect when vMix starts** and save the vMix preset: the instance then connects by itself whenever vMix opens that preset (set vMix to open the last preset at startup for a hands-free start). Passwords are stored in the vMix preset.

A Receive-only instance can play public channels, or password channels with the listener password. In Send + Receive mode the speaker session also lets it play non-public channels of the same event.

## How it works

- `plugin/` is the JUCE plugin. The audio thread only writes to and reads from lock-free FIFOs. A background thread fetches tokens over HTTPS, cuts the send audio into 10 ms frames and hands them to LiveKit.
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

AGPL-3.0-or-later, like ablaut itself. JUCE is used under its AGPLv3 option; the LiveKit SDK is Apache-2.0.
