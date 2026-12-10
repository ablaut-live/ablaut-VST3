#include "AblautLane.h"

namespace {
constexpr int kRetryMs = 5000;
}

AblautLane::AblautLane(int laneIndex) : juce::Thread("Ablaut lane " + juce::String(laneIndex + 1)), index(laneIndex) {
  identity = "vmix-" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt()).paddedLeft('0', 8) +
             (index == 0 ? "" : "-" + juce::String(index + 1));
  prepare(48000.0);
  startThread();
}

AblautLane::~AblautLane() {
  wantConnected = false;
  signalThreadShouldExit();
  wake.signal();
  stopThread(10000);
  if (bridge != nullptr) {
    BridgeLoader::get().destroy(bridge);
    bridge = nullptr;
  }
}

void AblautLane::prepare(double sampleRate) {
  std::lock_guard<std::mutex> lock(bufferMutex);
  const bool rateChanged = sampleRate != hostRate.load();
  hostRate = sampleRate;

  const int sendCap = (int)std::ceil(sampleRate); // 1 s
  sendFifo.setTotalSize(sendCap);
  sendBuffer.assign((size_t)sendCap, 0.0f);
  sendScratch.assign((size_t)sendCap, 0.0f);
  sendPcm.assign((size_t)sendCap, 0);

  const int retCap = (int)std::ceil(sampleRate * 2.0); // 2 s
  returnFifo.setTotalSize(retCap);
  returnL.assign((size_t)retCap, 0.0f);
  returnR.assign((size_t)retCap, 0.0f);
  returnPriming = true;
  rxPhase = 0.0;
  rxLastL = rxLastR = 0.0f;

  // The published AudioSource runs at the host rate: rejoin if it moved.
  if (rateChanged)
    reconnect();
}

AblautLane::Settings AblautLane::getSettings() const {
  std::lock_guard<std::mutex> lock(settingsMutex);
  return settings;
}

void AblautLane::setSettings(const Settings& s) {
  std::lock_guard<std::mutex> lock(settingsMutex);
  settings = s;
  returnConfigured = s.returnLink.trim().isNotEmpty();
}

void AblautLane::setRoles(bool send, bool receive) {
  const bool changed = roleSend.exchange(send) != send;
  if (roleReceive.exchange(receive) != receive || changed)
    reconnect();
}

void AblautLane::connect() {
  if (wantConnected.exchange(true))
    reconnectNow = true;
  wake.signal();
}

void AblautLane::disconnect() {
  wantConnected = false;
  wake.signal();
}

void AblautLane::reconnect() {
  if (wantConnected.load()) {
    reconnectNow = true;
    wake.signal();
  }
}

AblautLane::Status AblautLane::getStatus() const {
  std::lock_guard<std::mutex> lock(statusMutex);
  return status;
}

void AblautLane::setStatus(int link, int state, const juce::String& text) {
  std::lock_guard<std::mutex> lock(statusMutex);
  (link == ABLAUT_LINK_SEND ? status.send : status.ret) = text;
  (link == ABLAUT_LINK_SEND ? status.sendState : status.returnState) = state;
}

// --- Bridge callbacks ------------------------------------------------------------

void AblautLane::onBridgeState(void* user, int link, int state, const char* msg) {
  auto* self = static_cast<AblautLane*>(user);
  juce::String text = msg != nullptr && *msg != 0 ? juce::String::fromUTF8(msg)
                                                   : juce::String(state == ABLAUT_STATE_CONNECTED ? "Connected"
                                                                                                    : "Disconnected");
  self->setStatus(link, state, text);
  if ((state == ABLAUT_STATE_DISCONNECTED || state == ABLAUT_STATE_FAILED) && self->wantConnected.load()) {
    (link == ABLAUT_LINK_SEND ? self->sendLive : self->returnLive) = false;
    self->reconnectNeeded = true;
  }
}

void AblautLane::onBridgeAudio(void* user, const int16_t* samples, int rate, int channels, int frames) {
  static_cast<AblautLane*>(user)->handleReturnAudio(samples, rate, channels, frames);
}

void AblautLane::handleReturnAudio(const int16_t* samples, int rate, int channels, int frames) {
  std::lock_guard<std::mutex> lock(bufferMutex);
  if (returnL.empty() || frames <= 0 || channels <= 0 || rate <= 0)
    return;

  constexpr float scale = 1.0f / 32768.0f;
  auto sampleL = [&](int i) { return samples[(size_t)i * channels] * scale; };
  auto sampleR = [&](int i) { return samples[(size_t)i * channels + (channels > 1 ? 1 : 0)] * scale; };

  // Linear interpolation from the stream rate to the host rate. Position -1
  // is the last sample of the previous frame, so frames join seamlessly.
  const double host = hostRate.load();
  rxOutL.clear();
  rxOutR.clear();
  if (rate == (int)host) {
    for (int i = 0; i < frames; ++i) {
      rxOutL.push_back(sampleL(i));
      rxOutR.push_back(sampleR(i));
    }
  } else {
    const double step = (double)rate / host;
    double pos = rxPhase;
    while (pos < frames - 1) {
      const int idx = (int)std::floor(pos);
      const float frac = (float)(pos - idx);
      const float aL = idx < 0 ? rxLastL : sampleL(idx), bL = sampleL(idx + 1);
      const float aR = idx < 0 ? rxLastR : sampleR(idx), bR = sampleR(idx + 1);
      rxOutL.push_back(aL + (bL - aL) * frac);
      rxOutR.push_back(aR + (bR - aR) * frac);
      pos += step;
    }
    rxPhase = pos - frames;
    rxLastL = sampleL(frames - 1);
    rxLastR = sampleR(frames - 1);
  }

  const int count = juce::jmin((int)rxOutL.size(), returnFifo.getFreeSpace());
  const auto scope = returnFifo.write(count);
  for (int i = 0; i < scope.blockSize1; ++i) {
    returnL[(size_t)(scope.startIndex1 + i)] = rxOutL[(size_t)i];
    returnR[(size_t)(scope.startIndex1 + i)] = rxOutR[(size_t)i];
  }
  for (int i = 0; i < scope.blockSize2; ++i) {
    returnL[(size_t)(scope.startIndex2 + i)] = rxOutL[(size_t)(scope.blockSize1 + i)];
    returnR[(size_t)(scope.startIndex2 + i)] = rxOutR[(size_t)(scope.blockSize1 + i)];
  }
}

// --- Lane thread -------------------------------------------------------------------

void AblautLane::pumpSendFifo() {
  for (;;) {
    int got = 0;
    {
      std::lock_guard<std::mutex> lock(bufferMutex);
      const int frame = sendRate.load() / 100; // 10 ms
      if (frame <= 0 || sendFifo.getNumReady() < frame || sendPcm.size() < (size_t)frame)
        return;
      const auto scope = sendFifo.read(frame);
      for (int i = 0; i < scope.blockSize1; ++i)
        sendScratch[(size_t)got++] = sendBuffer[(size_t)(scope.startIndex1 + i)];
      for (int i = 0; i < scope.blockSize2; ++i)
        sendScratch[(size_t)got++] = sendBuffer[(size_t)(scope.startIndex2 + i)];
      for (int i = 0; i < got; ++i)
        sendPcm[(size_t)i] = (int16_t)juce::jlimit(-32768, 32767, (int)std::lrint(sendScratch[(size_t)i] * 32767.0f));
    }
    if (bridge != nullptr && sendLive.load())
      BridgeLoader::get().sendFrame(bridge, sendPcm.data(), got);
  }
}

void AblautLane::connectLinks() {
  const Settings s = getSettings();
  auto& lib = BridgeLoader::get();
  if (!lib.isLoaded()) {
    setStatus(ABLAUT_LINK_SEND, ABLAUT_STATE_FAILED, lib.error());
    setStatus(ABLAUT_LINK_RETURN, ABLAUT_STATE_FAILED, lib.error());
    return;
  }
  if (bridge == nullptr)
    bridge = lib.create(&AblautLane::onBridgeState, &AblautLane::onBridgeAudio, this);

  bool failed = false;
  const bool doSend = roleSend.load();
  const bool doReceive = roleReceive.load();
  const auto send = ablaut::parseChannelLink(s.sendLink);
  const auto ret = ablaut::parseChannelLink(s.returnLink);

  if (!doSend) {
    setStatus(ABLAUT_LINK_SEND, ABLAUT_STATE_DISCONNECTED, "Off in this mode");
  } else if (s.sendLink.trim().isEmpty()) {
    setStatus(ABLAUT_LINK_SEND, ABLAUT_STATE_DISCONNECTED, "No speaker link set");
  } else if (!send.isValid()) {
    setStatus(ABLAUT_LINK_SEND, ABLAUT_STATE_FAILED, "Not an ablaut speaker link");
  } else {
    setStatus(ABLAUT_LINK_SEND, ABLAUT_STATE_CONNECTING, "Getting a speaker token");
    juce::String err;
    if (s.speakerPassword.isNotEmpty() && !client.verifySpeakerPassword(send, s.speakerPassword, err)) {
      setStatus(ABLAUT_LINK_SEND, ABLAUT_STATE_FAILED, "Speaker password: " + err);
      failed = true;
    } else {
      auto tok = client.speakerToken(send, identity + "-tx");
      if (!tok.ok) {
        setStatus(ABLAUT_LINK_SEND, ABLAUT_STATE_FAILED, "Speaker token: " + tok.error);
        failed = true;
      } else {
        const int rate = (int)hostRate.load();
        sendRate = rate;
        {
          std::lock_guard<std::mutex> lock(bufferMutex);
          sendFifo.reset();
        }
        if (lib.connectSend(bridge, tok.livekitUrl.toRawUTF8(), tok.token.toRawUTF8(), rate, 1, "vMix"))
          sendLive = true;
        else
          failed = true;
      }
    }
  }

  if (!doReceive) {
    setStatus(ABLAUT_LINK_RETURN, ABLAUT_STATE_DISCONNECTED, "Off in this mode");
  } else if (s.returnLink.trim().isEmpty()) {
    setStatus(ABLAUT_LINK_RETURN, ABLAUT_STATE_DISCONNECTED, "No listener link set");
  } else if (!ret.isValid()) {
    setStatus(ABLAUT_LINK_RETURN, ABLAUT_STATE_FAILED, "Not an ablaut listener link");
  } else if (doSend && send.isValid() && ret.baseUrl == send.baseUrl && ret.eventSlug == send.eventSlug &&
             ret.channelSlug == send.channelSlug) {
    setStatus(ABLAUT_LINK_RETURN, ABLAUT_STATE_FAILED, "Same channel as the send (would echo)");
  } else {
    setStatus(ABLAUT_LINK_RETURN, ABLAUT_STATE_CONNECTING, "Getting a listener token");
    juce::String err, session;
    if (s.listenerPassword.isNotEmpty())
      session = client.verifyListenerPassword(ret, s.listenerPassword, err);
    ablaut::TokenResult tok;
    if (err.isNotEmpty()) {
      tok.error = "password: " + err;
    } else {
      // With a speaker session the server also lets us monitor non-public
      // channels of the same event.
      tok = client.listenerToken(ret, doSend && send.isValid() ? &send : nullptr, identity + "-rx", session);
    }
    if (!tok.ok) {
      setStatus(ABLAUT_LINK_RETURN, ABLAUT_STATE_FAILED, "Listener token: " + tok.error);
      failed = true;
    } else if (lib.connectReturn(bridge, tok.livekitUrl.toRawUTF8(), tok.token.toRawUTF8())) {
      returnLive = true;
    } else {
      failed = true;
    }
  }

  if (failed)
    reconnectNeeded = true;
}

void AblautLane::disconnectLinks() {
  sendLive = false;
  returnLive = false;
  if (bridge != nullptr) {
    BridgeLoader::get().disconnect(bridge, ABLAUT_LINK_SEND);
    BridgeLoader::get().disconnect(bridge, ABLAUT_LINK_RETURN);
  }
}

void AblautLane::run() {
  bool connected = false;
  juce::int64 retryAt = 0;
  while (!threadShouldExit()) {
    const bool want = wantConnected.load();
    if (!want && connected) {
      disconnectLinks();
      connected = false;
      reconnectNeeded = false;
      reconnectNow = false;
      std::lock_guard<std::mutex> lock(statusMutex);
      status = Status();
    } else if (want && !connected) {
      reconnectNeeded = false;
      reconnectNow = false;
      connectLinks();
      connected = true;
      retryAt = juce::Time::currentTimeMillis() + kRetryMs;
    } else if (want && (reconnectNow.exchange(false) ||
                        (reconnectNeeded.load() && juce::Time::currentTimeMillis() >= retryAt))) {
      reconnectNeeded = false;
      disconnectLinks();
      connectLinks();
      retryAt = juce::Time::currentTimeMillis() + kRetryMs;
    }
    pumpSendFifo();
    wake.wait(3);
  }
  disconnectLinks();
}
