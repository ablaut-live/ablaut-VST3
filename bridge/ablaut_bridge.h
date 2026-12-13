// Plain C interface around the LiveKit C++ SDK.
//
// The VST3 plugin loads this DLL at runtime with LoadLibraryEx from its own
// bundle folder. Doing it this way (rather than linking livekit.dll directly)
// means Windows finds livekit.dll and livekit_ffi.dll next to the bridge,
// whatever folder the host (vMix) runs from. It also keeps C++ standard
// library types off the module boundary.
#pragma once

#include <stdint.h>

#ifdef _WIN32
#ifdef ABLAUT_BRIDGE_BUILD
#define ABLAUT_API __declspec(dllexport)
#else
#define ABLAUT_API __declspec(dllimport)
#endif
#else
#define ABLAUT_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define ABLAUT_BRIDGE_ABI_VERSION 2

typedef struct AblautBridge AblautBridge;

enum AblautLink { ABLAUT_LINK_SEND = 0, ABLAUT_LINK_RETURN = 1 };

enum AblautState {
  ABLAUT_STATE_DISCONNECTED = 0,
  ABLAUT_STATE_CONNECTING = 1,
  ABLAUT_STATE_CONNECTED = 2,
  ABLAUT_STATE_RECONNECTING = 3,
  ABLAUT_STATE_FAILED = 4,
};

// Called from LiveKit threads. msg is only valid during the call.
typedef void (*ablaut_state_cb)(void* user, int link, int state, const char* msg);

// Called from the bridge's receive thread with decoded audio from the return
// room. samples is interleaved int16, valid only during the call.
typedef void (*ablaut_audio_cb)(void* user, const int16_t* samples, int sample_rate, int num_channels,
                                int samples_per_channel);

ABLAUT_API int ablaut_abi_version(void);

// Process-wide LiveKit init/shutdown, reference counted inside the bridge.
ABLAUT_API AblautBridge* ablaut_create(ablaut_state_cb state_cb, ablaut_audio_cb audio_cb, void* user);
ABLAUT_API void ablaut_destroy(AblautBridge* b);

// Joins the send room and publishes one microphone-source audio track fed by
// ablaut_send_frame. Blocks until connected or failed. Returns 1 on success.
ABLAUT_API int ablaut_connect_send(AblautBridge* b, const char* url, const char* token, int sample_rate,
                                   int num_channels, const char* track_name);

// Joins the return room, subscribes to audio and delivers it to audio_cb.
// Blocks until connected or failed. Returns 1 on success.
ABLAUT_API int ablaut_connect_return(AblautBridge* b, const char* url, const char* token);

ABLAUT_API void ablaut_disconnect(AblautBridge* b, int link);

// Pushes one 10 ms frame (sample_rate / 100 samples per channel), interleaved.
// May block up to ~20 ms: never call it from the audio thread.
ABLAUT_API void ablaut_send_frame(AblautBridge* b, const int16_t* samples, int samples_per_channel);

// Video on the send link, next to its audio (a camera-source track, as the
// speaker page's stage video). The first frame publishes the track, a frame
// of another size publishes it again, and it goes with the send link.
// i420: planes Y (width * height), U and V (width/2 * height/2 each), packed
// one after the other; width and height even. Any thread; may block while
// the track is published, so not from an audio thread.
ABLAUT_API void ablaut_send_video_frame(AblautBridge* b, const uint8_t* i420, int width, int height,
                                        int64_t timestamp_us);
// Unpublishes the video track (the audio stays).
ABLAUT_API void ablaut_send_video_stop(AblautBridge* b);

#ifdef __cplusplus
}
#endif
