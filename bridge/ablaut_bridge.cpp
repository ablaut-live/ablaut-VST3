#define ABLAUT_BRIDGE_BUILD
#include "ablaut_bridge.h"

#include <livekit/livekit.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

std::mutex g_init_mutex;
int g_init_count = 0;

void retainLiveKit() {
  std::lock_guard<std::mutex> lock(g_init_mutex);
  if (g_init_count++ == 0)
    livekit::initialize(livekit::LogLevel::Warn);
}

void releaseLiveKit() {
  std::lock_guard<std::mutex> lock(g_init_mutex);
  if (--g_init_count == 0)
    livekit::shutdown();
}

} // namespace

struct AblautBridge;

// Forwards room events for one link (send or return) to the plugin.
class LinkDelegate : public livekit::RoomDelegate {
public:
  LinkDelegate(AblautBridge* owner, int link) : owner_(owner), link_(link) {}

  void onConnectionStateChanged(livekit::Room&, const livekit::ConnectionStateChangedEvent& e) override;
  void onReconnecting(livekit::Room&, const livekit::ReconnectingEvent&) override;
  void onReconnected(livekit::Room&, const livekit::ReconnectedEvent&) override;
  void onDisconnected(livekit::Room&, const livekit::DisconnectedEvent& e) override;
  void onTrackSubscribed(livekit::Room&, const livekit::TrackSubscribedEvent& e) override;
  void onTrackUnsubscribed(livekit::Room&, const livekit::TrackUnsubscribedEvent& e) override;

private:
  AblautBridge* owner_;
  int link_;
};

struct AblautBridge {
  ablaut_state_cb state_cb = nullptr;
  ablaut_audio_cb audio_cb = nullptr;
  void* user = nullptr;

  // Send link
  std::mutex send_mutex;
  std::unique_ptr<livekit::Room> send_room;
  std::unique_ptr<LinkDelegate> send_delegate;
  std::shared_ptr<livekit::AudioSource> send_source;
  std::shared_ptr<livekit::LocalAudioTrack> send_track;
  int send_rate = 48000;
  int send_channels = 1;

  // Return link
  std::mutex return_mutex;
  std::unique_ptr<livekit::Room> return_room;
  std::unique_ptr<LinkDelegate> return_delegate;

  // The one remote audio track we play back. Newest subscription wins.
  std::mutex stream_mutex;
  std::shared_ptr<livekit::AudioStream> stream;
  std::string stream_track_sid;
  std::thread stream_thread;

  // Set while we tear a link down ourselves, so the plugin does not see our
  // own disconnect as a dropped connection and schedule a reconnect.
  std::atomic<bool> closing[2] = {false, false};

  void report(int link, int state, const std::string& msg) {
    if (closing[link].load() && state != ABLAUT_STATE_CONNECTING)
      return;
    if (state_cb)
      state_cb(user, link, state, msg.c_str());
  }

  void stopStream() {
    std::thread t;
    {
      std::lock_guard<std::mutex> lock(stream_mutex);
      if (stream)
        stream->close(); // wakes read() in the reader thread
      t = std::move(stream_thread);
    }
    if (t.joinable())
      t.join();
    std::lock_guard<std::mutex> lock(stream_mutex);
    stream.reset();
    stream_track_sid.clear();
  }

  void startStream(const std::shared_ptr<livekit::Track>& track) {
    stopStream();
    livekit::AudioStream::Options opts;
    opts.capacity = 50; // ~0.5 s of 10 ms frames; oldest dropped beyond that
    auto s = livekit::AudioStream::fromTrack(track, opts);
    if (!s)
      return;
    std::lock_guard<std::mutex> lock(stream_mutex);
    stream = s;
    stream_track_sid = track->sid();
    stream_thread = std::thread([this, s] {
      livekit::AudioFrameEvent ev;
      while (s->read(ev)) {
        const auto& f = ev.frame;
        if (audio_cb && f.samplesPerChannel() > 0)
          audio_cb(user, f.data().data(), f.sampleRate(), f.numChannels(), f.samplesPerChannel());
      }
    });
  }
};

static int mapState(livekit::ConnectionState s) {
  switch (s) {
  case livekit::ConnectionState::Connected:
    return ABLAUT_STATE_CONNECTED;
  case livekit::ConnectionState::Reconnecting:
    return ABLAUT_STATE_RECONNECTING;
  default:
    return ABLAUT_STATE_DISCONNECTED;
  }
}

void LinkDelegate::onConnectionStateChanged(livekit::Room&, const livekit::ConnectionStateChangedEvent& e) {
  // Connected/disconnected carry better text from their own callbacks.
  if (mapState(e.state) == ABLAUT_STATE_RECONNECTING)
    owner_->report(link_, ABLAUT_STATE_RECONNECTING, "Reconnecting");
}
void LinkDelegate::onReconnecting(livekit::Room&, const livekit::ReconnectingEvent&) {
  owner_->report(link_, ABLAUT_STATE_RECONNECTING, "Reconnecting");
}
void LinkDelegate::onReconnected(livekit::Room&, const livekit::ReconnectedEvent&) {
  owner_->report(link_, ABLAUT_STATE_CONNECTED, "Reconnected");
}
void LinkDelegate::onDisconnected(livekit::Room&, const livekit::DisconnectedEvent& e) {
  owner_->report(link_, ABLAUT_STATE_DISCONNECTED,
                 "Disconnected (reason " + std::to_string(static_cast<int>(e.reason)) + ")");
}
void LinkDelegate::onTrackSubscribed(livekit::Room&, const livekit::TrackSubscribedEvent& e) {
  if (link_ != ABLAUT_LINK_RETURN || !e.track || e.track->kind() != livekit::TrackKind::KIND_AUDIO)
    return;
  // Never block a LiveKit event thread on joining the old reader: hand off.
  auto track = e.track;
  std::string who = e.participant ? e.participant->identity() : std::string("?");
  std::thread([owner = owner_, track, who] {
    owner->startStream(track);
    owner->report(ABLAUT_LINK_RETURN, ABLAUT_STATE_CONNECTED, "Receiving audio from " + who);
  }).detach();
}
void LinkDelegate::onTrackUnsubscribed(livekit::Room&, const livekit::TrackUnsubscribedEvent& e) {
  if (link_ != ABLAUT_LINK_RETURN || !e.track)
    return;
  std::string sid = e.track->sid();
  std::thread([owner = owner_, sid] {
    bool current;
    {
      std::lock_guard<std::mutex> lock(owner->stream_mutex);
      current = owner->stream_track_sid == sid;
    }
    if (current) {
      owner->stopStream();
      owner->report(ABLAUT_LINK_RETURN, ABLAUT_STATE_CONNECTED, "Connected, nobody is speaking on this channel");
    }
  }).detach();
}

extern "C" {

ABLAUT_API int ablaut_abi_version(void) { return ABLAUT_BRIDGE_ABI_VERSION; }

ABLAUT_API AblautBridge* ablaut_create(ablaut_state_cb state_cb, ablaut_audio_cb audio_cb, void* user) {
  retainLiveKit();
  auto* b = new AblautBridge();
  b->state_cb = state_cb;
  b->audio_cb = audio_cb;
  b->user = user;
  return b;
}

ABLAUT_API void ablaut_destroy(AblautBridge* b) {
  if (!b)
    return;
  ablaut_disconnect(b, ABLAUT_LINK_SEND);
  ablaut_disconnect(b, ABLAUT_LINK_RETURN);
  delete b;
  releaseLiveKit();
}

ABLAUT_API int ablaut_connect_send(AblautBridge* b, const char* url, const char* token, int sample_rate,
                                   int num_channels, const char* track_name) {
  ablaut_disconnect(b, ABLAUT_LINK_SEND);
  std::lock_guard<std::mutex> lock(b->send_mutex);
  b->report(ABLAUT_LINK_SEND, ABLAUT_STATE_CONNECTING, "Connecting");
  try {
    auto room = std::make_unique<livekit::Room>();
    auto delegate = std::make_unique<LinkDelegate>(b, ABLAUT_LINK_SEND);
    room->setDelegate(delegate.get());

    livekit::RoomOptions opts;
    opts.auto_subscribe = false; // the send link only publishes
    if (!room->connect(url, token, opts)) {
      b->report(ABLAUT_LINK_SEND, ABLAUT_STATE_FAILED, "Could not connect to LiveKit");
      return 0;
    }

    // queue_size_ms = 0: frames go straight to WebRTC with no extra buffer.
    auto source = std::make_shared<livekit::AudioSource>(sample_rate, num_channels, 0);
    auto track = livekit::LocalAudioTrack::createLocalAudioTrack(track_name ? track_name : "vmix", source);

    // Same choices as the Ablaut speaker page: DTX off, RED on, mic source.
    livekit::TrackPublishOptions pub;
    pub.source = livekit::TrackSource::SOURCE_MICROPHONE;
    pub.dtx = false;
    pub.red = true;

    auto local = room->localParticipant().lock();
    if (!local) {
      b->report(ABLAUT_LINK_SEND, ABLAUT_STATE_FAILED, "No local participant");
      return 0;
    }
    local->publishTrack(track, pub);

    b->send_rate = sample_rate;
    b->send_channels = num_channels;
    b->send_source = source;
    b->send_track = track;
    b->send_delegate = std::move(delegate);
    b->send_room = std::move(room);
    b->report(ABLAUT_LINK_SEND, ABLAUT_STATE_CONNECTED, "Sending");
    return 1;
  } catch (const std::exception& e) {
    b->report(ABLAUT_LINK_SEND, ABLAUT_STATE_FAILED, std::string("Send failed: ") + e.what());
    return 0;
  }
}

ABLAUT_API int ablaut_connect_return(AblautBridge* b, const char* url, const char* token) {
  ablaut_disconnect(b, ABLAUT_LINK_RETURN);
  std::lock_guard<std::mutex> lock(b->return_mutex);
  b->report(ABLAUT_LINK_RETURN, ABLAUT_STATE_CONNECTING, "Connecting");
  try {
    auto room = std::make_unique<livekit::Room>();
    auto delegate = std::make_unique<LinkDelegate>(b, ABLAUT_LINK_RETURN);
    room->setDelegate(delegate.get());
    livekit::RoomOptions opts;
    opts.auto_subscribe = true;
    if (!room->connect(url, token, opts)) {
      b->report(ABLAUT_LINK_RETURN, ABLAUT_STATE_FAILED, "Could not connect to LiveKit");
      return 0;
    }
    b->return_delegate = std::move(delegate);
    b->return_room = std::move(room);
    b->report(ABLAUT_LINK_RETURN, ABLAUT_STATE_CONNECTED, "Connected, waiting for audio");
    return 1;
  } catch (const std::exception& e) {
    b->report(ABLAUT_LINK_RETURN, ABLAUT_STATE_FAILED, std::string("Return failed: ") + e.what());
    return 0;
  }
}

ABLAUT_API void ablaut_disconnect(AblautBridge* b, int link) {
  if (!b)
    return;
  b->closing[link] = true;
  struct Reopen {
    AblautBridge* b;
    int link;
    ~Reopen() { b->closing[link] = false; }
  } reopen{b, link};
  if (link == ABLAUT_LINK_SEND) {
    std::lock_guard<std::mutex> lock(b->send_mutex);
    if (b->send_room) {
      if (auto local = b->send_room->localParticipant().lock(); local && b->send_track && b->send_track->publication())
        local->unpublishTrack(b->send_track->publication()->sid());
      b->send_room->disconnect();
      b->send_room->setDelegate(nullptr);
    }
    b->send_track.reset();
    b->send_source.reset();
    b->send_room.reset();
    b->send_delegate.reset();
  } else {
    b->stopStream();
    std::lock_guard<std::mutex> lock(b->return_mutex);
    if (b->return_room) {
      b->return_room->disconnect();
      b->return_room->setDelegate(nullptr);
    }
    b->return_room.reset();
    b->return_delegate.reset();
  }
}

ABLAUT_API void ablaut_send_frame(AblautBridge* b, const int16_t* samples, int samples_per_channel) {
  std::shared_ptr<livekit::AudioSource> source;
  int rate, channels;
  {
    std::lock_guard<std::mutex> lock(b->send_mutex);
    source = b->send_source;
    rate = b->send_rate;
    channels = b->send_channels;
  }
  if (!source)
    return;
  std::vector<int16_t> data(samples, samples + static_cast<size_t>(samples_per_channel) * channels);
  livekit::AudioFrame frame(std::move(data), rate, channels, samples_per_channel);
  try {
    source->captureFrame(frame, 20);
  } catch (...) {
    // A dropped 10 ms frame is better than taking the host down.
  }
}

} // extern "C"
