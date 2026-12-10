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

In the plugin window:

| Field | What to put |
| --- | --- |
| Speaker link (send) | The channel's speaker link from ablaut, `https://<server>/speak/<event>/<channel>` |
| Speaker password | Only if the event or channel has one |
| Listener link (return) | The listener link of the channel to bring back, `https://<server>/listen/<event>/<channel>`. Leave empty for send only: the input's audio then passes through unchanged |

Press **Connect**. The two status lines show each link; the meters show what goes out and what comes back.

| Control | Default | Meaning |
| --- | --- | --- |
| Send / Return | on | Turn either direction on or off without disconnecting |
| Return level | 0 dB | Gain on the returned audio |
| Input pass-through | off (-60 dB) | How much of the original vMix input stays in the plugin output, mixed under the return |
| Return buffer | 80 ms | Jitter cushion for the returned audio. Raise it if the dropout counter climbs |

When the plugin is connected while vMix saves the preset, it reconnects by itself when the preset is opened again. The speaker password is stored in the vMix preset.

### Typical setup

Floor microphone input in vMix with the plugin on it: the floor audio goes to the `floor` channel, the interpreters listen to it on their speaker pages, and the plugin returns the `en` channel. Because the plugin output replaces the input's audio, put the plugin on a duplicate of the floor input (or raise Input pass-through) if you also need the untouched floor sound in vMix.

## How it works

- `plugin/` is the JUCE plugin. The audio thread only writes to and reads from lock-free FIFOs. A background thread fetches tokens over HTTPS, cuts the send audio into 10 ms frames and hands them to LiveKit.
- `bridge/` is a small DLL with a C API around the [LiveKit C++ SDK](https://github.com/livekit/client-sdk-cpp). The plugin loads it from its own bundle folder at runtime, so the LiveKit DLLs are found whatever folder vMix runs from.
- Send: `POST /api/speaker/verify-password` (if a password is set, keeping the session cookie), then `POST /api/livekit/speaker-token`, then one microphone track published mono at the vMix sample rate, DTX off and RED on like the speaker page.
- Return: `POST /api/livekit/listener-token` with `speakerPublishChannelSlug` set to the send channel, which lets a speaker monitor other channels of the same event even when they are not public. The newest audio track in the room is played.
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
