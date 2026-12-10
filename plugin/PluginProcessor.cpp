#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <cmath>

namespace {
constexpr int kRetryMs = 5000;
const juce::Identifier kStateTag("AblautState");
} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout AblautProcessor::createLayout() {
  using namespace juce;
  AudioProcessorValueTreeState::ParameterLayout layout;
  layout.add(std::make_unique<AudioParameterBool>(ParameterID{"send", 1}, "Send to Ablaut", true));
  layout.add(std::make_unique<AudioParameterBool>(ParameterID{"return", 1}, "Play Ablaut return", true));
  layout.add(std::make_unique<AudioParameterFloat>(ParameterID{"returnGain", 1}, "Return level",
                                                   NormalisableRange<float>(-60.0f, 12.0f, 0.1f), 0.0f,
                                                   AudioParameterFloatAttributes().withLabel("dB")));
  // -60 dB means off. Default off: the vMix input carries only the return.
  layout.add(std::make_unique<AudioParameterFloat>(ParameterID{"inputGain", 1}, "Input pass-through",
                                                   NormalisableRange<float>(-60.0f, 0.0f, 0.1f), -60.0f,
                                                   AudioParameterFloatAttributes().withLabel("dB")));
  layout.add(std::make_unique<AudioParameterFloat>(ParameterID{"bufferMs", 1}, "Return buffer",
                                                   NormalisableRange<float>(20.0f, 500.0f, 1.0f), 80.0f,
                                                   AudioParameterFloatAttributes().withLabel("ms")));
  return layout;
}

AblautProcessor::AblautProcessor()
    : juce::AudioProcessor(BusesProperties()
                               .withInput("Input", juce::AudioChannelSet::stereo(), true)
                               .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      juce::Thread("Ablaut network"), params(*this, nullptr, "params", createLayout()) {
  sendEnabled = dynamic_cast<juce::AudioParameterBool*>(params.getParameter("send"));
  returnEnabled = dynamic_cast<juce::AudioParameterBool*>(params.getParameter("return"));
  returnGainDb = dynamic_cast<juce::AudioParameterFloat*>(params.getParameter("returnGain"));
  inputGainDb = dynamic_cast<juce::AudioParameterFloat*>(params.getParameter("inputGain"));
  bufferMs = dynamic_cast<juce::AudioParameterFloat*>(params.getParameter("bufferMs"));

  identity = "vmix-" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt()).paddedLeft('0', 8);
  prepareToPlay(48000.0, 512);
  startThread();
}

AblautProcessor::~AblautProcessor() {
  wantConnected = false;
  signalThreadShouldExit();
  wake.signal();
  stopThread(10000);
  if (bridge != nullptr) {
    BridgeLoader::get().destroy(bridge);
    bridge = nullptr;
  }
}

bool AblautProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
  const auto out = layouts.getMainOutputChannelSet();
  if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
    return false;
  return layouts.getMainInputChannelSet() == out;
}

void AblautProcessor::prepareToPlay(double sampleRate, int) {
  std::lock_guard<std::mutex> lock(bufferMutex);
  const bool rateChanged = sampleRate != hostRate;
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

  // The published AudioSource is created at the host rate: rejoin if it moved.
  if (rateChanged && wantConnected.load()) {
    reconnectNeeded = true;
    wake.signal();
  }
}

void AblautProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) {
  juce::ScopedNoDenormals noDenormals;
  const int n = buffer.getNumSamples();
  const int numCh = juce::jmin(buffer.getNumChannels(), getTotalNumInputChannels());
  if (n == 0 || numCh == 0)
    return;

  const float* inL = buffer.getReadPointer(0);
  const float* inR = numCh > 1 ? buffer.getReadPointer(1) : inL;

  // 1. Input -> send FIFO (mono downmix).
  float sendPeak = 0.0f;
  for (int i = 0; i < n; ++i)
    sendPeak = juce::jmax(sendPeak, std::abs(0.5f * (inL[i] + inR[i])));
  sendLevel = sendPeak;

  if (sendLive.load() && sendEnabled->get()) {
    const auto scope = sendFifo.write(juce::jmin(n, sendFifo.getFreeSpace()));
    int src = 0;
    for (int i = 0; i < scope.blockSize1; ++i, ++src)
      sendBuffer[(size_t)(scope.startIndex1 + i)] = 0.5f * (inL[src] + inR[src]);
    for (int i = 0; i < scope.blockSize2; ++i, ++src)
      sendBuffer[(size_t)(scope.startIndex2 + i)] = 0.5f * (inL[src] + inR[src]);
  }

  // 2. Send-only: leave the input's audio as it is.
  if (!returnConfigured.load()) {
    returnLevel = 0.0f;
    returnBufferedMs = 0;
    return;
  }

  // 3. Output = input pass-through + return.
  const float dryDb = inputGainDb->get();
  buffer.applyGain(dryDb <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain(dryDb));
  for (int ch = numCh; ch < buffer.getNumChannels(); ++ch)
    buffer.clear(ch, 0, n);

  int fill = returnFifo.getNumReady();
  returnBufferedMs = (int)(fill * 1000.0 / hostRate);
  const int target = juce::jmax(n, (int)(bufferMs->get() * hostRate / 1000.0));

  if (!returnLive.load() || !returnEnabled->get()) {
    returnFifo.read(fill); // drop anything queued so re-enabling starts fresh
    returnPriming = true;
    returnLevel = 0.0f;
    return;
  }

  if (returnPriming.load()) {
    if (fill < target) {
      returnLevel = 0.0f;
      return;
    }
    returnPriming = false;
  }

  // Clock drift between the sender and vMix slowly grows the queue: when it
  // passes twice the target, skip back down to the target.
  if (fill > 2 * target + n) {
    returnFifo.read(fill - target);
    fill = target;
  }

  const float gain = juce::Decibels::decibelsToGain(returnGainDb->get(), -60.0f);
  const int toRead = juce::jmin(n, fill);
  float retPeak = 0.0f;
  {
    const auto scope = returnFifo.read(toRead);
    auto mix = [&](int start, int size, int dst) {
      for (int i = 0; i < size; ++i) {
        const float l = returnL[(size_t)(start + i)] * gain;
        const float r = returnR[(size_t)(start + i)] * gain;
        retPeak = juce::jmax(retPeak, std::abs(l), std::abs(r));
        if (numCh == 1) {
          buffer.addSample(0, dst + i, 0.5f * (l + r));
        } else {
          buffer.addSample(0, dst + i, l);
          buffer.addSample(1, dst + i, r);
        }
      }
    };
    mix(scope.startIndex1, scope.blockSize1, 0);
    mix(scope.startIndex2, scope.blockSize2, scope.blockSize1);
  }
  returnLevel = retPeak;

  if (toRead < n) { // ran dry: rebuild the cushion before playing again
    returnPriming = true;
    returnUnderruns.fetch_add(1);
  }
}

// --- Network side ------------------------------------------------------------

void AblautProcessor::onBridgeAudio(void* user, const int16_t* samples, int rate, int channels, int frames) {
  static_cast<AblautProcessor*>(user)->handleReturnAudio(samples, rate, channels, frames);
}

void AblautProcessor::handleReturnAudio(const int16_t* samples, int rate, int channels, int frames) {
  std::lock_guard<std::mutex> lock(bufferMutex);
  if (returnL.empty() || frames <= 0 || channels <= 0 || rate <= 0)
    return;

  constexpr float scale = 1.0f / 32768.0f;
  auto sampleL = [&](int i) { return samples[(size_t)i * channels] * scale; };
  auto sampleR = [&](int i) { return samples[(size_t)i * channels + (channels > 1 ? 1 : 0)] * scale; };

  // Linear interpolation from the stream rate to the host rate. Position -1
  // is the last sample of the previous frame, so frames join seamlessly.
  const double step = (double)rate / hostRate;
  rxOutL.clear();
  rxOutR.clear();
  if (rate == (int)hostRate) {
    for (int i = 0; i < frames; ++i) {
      rxOutL.push_back(sampleL(i));
      rxOutR.push_back(sampleR(i));
    }
  } else {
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

void AblautProcessor::onBridgeState(void* user, int link, int state, const char* msg) {
  auto* self = static_cast<AblautProcessor*>(user);
  {
    std::lock_guard<std::mutex> lock(self->statusMutex);
    auto& text = link == ABLAUT_LINK_SEND ? self->status.send : self->status.ret;
    auto& code = link == ABLAUT_LINK_SEND ? self->status.sendState : self->status.returnState;
    code = state;
    if (msg != nullptr && *msg != 0)
      text = juce::String::fromUTF8(msg);
    else
      text = state == ABLAUT_STATE_CONNECTED ? "Connected" : "Disconnected";
  }
  if ((state == ABLAUT_STATE_DISCONNECTED || state == ABLAUT_STATE_FAILED) && self->wantConnected.load()) {
    (link == ABLAUT_LINK_SEND ? self->sendLive : self->returnLive) = false;
    self->reconnectNeeded = true;
  }
}

void AblautProcessor::pumpSendFifo() {
  for (;;) {
    int frame, got;
    {
      std::lock_guard<std::mutex> lock(bufferMutex);
      frame = sendRate.load() / 100; // 10 ms
      if (frame <= 0 || sendFifo.getNumReady() < frame || sendPcm.size() < (size_t)frame)
        return;
      const auto scope = sendFifo.read(frame);
      got = 0;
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

void AblautProcessor::connectLinks() {
  Settings s = getSettings();
  auto setStatus = [this](int link, int state, const juce::String& text) {
    std::lock_guard<std::mutex> lock(statusMutex);
    (link == ABLAUT_LINK_SEND ? status.send : status.ret) = text;
    (link == ABLAUT_LINK_SEND ? status.sendState : status.returnState) = state;
  };

  auto& lib = BridgeLoader::get();
  if (!lib.isLoaded()) {
    setStatus(ABLAUT_LINK_SEND, ABLAUT_STATE_FAILED, lib.error());
    setStatus(ABLAUT_LINK_RETURN, ABLAUT_STATE_FAILED, lib.error());
    return;
  }
  if (bridge == nullptr)
    bridge = lib.create(&AblautProcessor::onBridgeState, &AblautProcessor::onBridgeAudio, this);

  bool failed = false;
  const auto send = ablaut::parseChannelLink(s.sendLink);
  const auto ret = ablaut::parseChannelLink(s.returnLink);

  if (s.sendLink.trim().isEmpty()) {
    setStatus(ABLAUT_LINK_SEND, ABLAUT_STATE_DISCONNECTED, "No speaker link set");
  } else if (!send.isValid()) {
    setStatus(ABLAUT_LINK_SEND, ABLAUT_STATE_FAILED, "Not an Ablaut speaker link");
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
        const int rate = (int)hostRate;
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

  if (s.returnLink.trim().isEmpty()) {
    setStatus(ABLAUT_LINK_RETURN, ABLAUT_STATE_DISCONNECTED, "No return link set");
  } else if (!ret.isValid()) {
    setStatus(ABLAUT_LINK_RETURN, ABLAUT_STATE_FAILED, "Not an Ablaut listener link");
  } else if (send.isValid() && ret.baseUrl == send.baseUrl && ret.eventSlug == send.eventSlug &&
             ret.channelSlug == send.channelSlug) {
    setStatus(ABLAUT_LINK_RETURN, ABLAUT_STATE_FAILED, "Return channel is the send channel (would echo)");
  } else {
    setStatus(ABLAUT_LINK_RETURN, ABLAUT_STATE_CONNECTING, "Getting a listener token");
    auto tok = client.listenerToken(ret, send.isValid() ? &send : nullptr, identity + "-rx");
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

void AblautProcessor::disconnectLinks() {
  sendLive = false;
  returnLive = false;
  if (bridge != nullptr) {
    BridgeLoader::get().disconnect(bridge, ABLAUT_LINK_SEND);
    BridgeLoader::get().disconnect(bridge, ABLAUT_LINK_RETURN);
  }
}

void AblautProcessor::run() {
  bool connectedOnce = false;
  juce::int64 retryAt = 0;
  while (!threadShouldExit()) {
    const bool want = wantConnected.load();
    if (!want && connectedOnce) {
      disconnectLinks();
      connectedOnce = false;
      reconnectNeeded = false;
      std::lock_guard<std::mutex> lock(statusMutex);
      status = Status();
    } else if (want && !connectedOnce) {
      reconnectNeeded = false;
      connectLinks();
      connectedOnce = true;
      retryAt = juce::Time::currentTimeMillis() + kRetryMs;
    } else if (want && reconnectNeeded.load() && juce::Time::currentTimeMillis() >= retryAt) {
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

void AblautProcessor::requestConnect() {
  if (wantConnected.exchange(true)) {
    reconnectNeeded = true; // already on: apply new settings
  }
  wake.signal();
}

void AblautProcessor::requestDisconnect() {
  wantConnected = false;
  wake.signal();
}

AblautProcessor::Status AblautProcessor::getStatus() const {
  std::lock_guard<std::mutex> lock(statusMutex);
  return status;
}

AblautProcessor::Settings AblautProcessor::getSettings() const {
  std::lock_guard<std::mutex> lock(settingsMutex);
  return settings;
}

void AblautProcessor::setSettings(const Settings& s) {
  std::lock_guard<std::mutex> lock(settingsMutex);
  settings = s;
  returnConfigured = s.returnLink.trim().isNotEmpty();
}

// --- State ---------------------------------------------------------------------

void AblautProcessor::getStateInformation(juce::MemoryBlock& destData) {
  auto state = params.copyState();
  juce::ValueTree root(kStateTag);
  root.appendChild(state, nullptr);
  const auto s = getSettings();
  root.setProperty("sendLink", s.sendLink, nullptr);
  root.setProperty("returnLink", s.returnLink, nullptr);
  root.setProperty("speakerPassword", s.speakerPassword, nullptr);
  root.setProperty("connected", wantConnected.load(), nullptr);
  if (auto xml = root.createXml())
    copyXmlToBinary(*xml, destData);
}

void AblautProcessor::setStateInformation(const void* data, int sizeInBytes) {
  auto xml = getXmlFromBinary(data, sizeInBytes);
  if (xml == nullptr)
    return;
  auto root = juce::ValueTree::fromXml(*xml);
  if (!root.hasType(kStateTag))
    return;
  if (auto p = root.getChildWithName(params.state.getType()); p.isValid())
    params.replaceState(p);
  Settings s;
  s.sendLink = root.getProperty("sendLink").toString();
  s.returnLink = root.getProperty("returnLink").toString();
  s.speakerPassword = root.getProperty("speakerPassword").toString();
  setSettings(s);
  // vMix restores presets on start: reconnect if the plugin was live when saved.
  if ((bool)root.getProperty("connected", false))
    requestConnect();
}

juce::AudioProcessorEditor* AblautProcessor::createEditor() { return new AblautEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new AblautProcessor(); }
