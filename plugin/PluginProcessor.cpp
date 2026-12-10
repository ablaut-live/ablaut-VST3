#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace {
const juce::Identifier kStateTag("AblautState");
}

juce::AudioProcessorValueTreeState::ParameterLayout AblautProcessor::createLayout() {
  using namespace juce;
  AudioProcessorValueTreeState::ParameterLayout l;
  l.add(std::make_unique<AudioParameterChoice>(ParameterID{"mode", 1}, "Mode",
                                               StringArray{"Send", "Receive", "Send + Receive"}, 0));
  l.add(std::make_unique<AudioParameterChoice>(ParameterID{"layout", 1}, "Languages",
                                               StringArray{"1 language", "2 languages (L / R)"}, 0));
  l.add(std::make_unique<AudioParameterChoice>(ParameterID{"sendSource", 1}, "Send from",
                                               StringArray{"L+R mix", "Left", "Right"}, 0));
  l.add(std::make_unique<AudioParameterChoice>(ParameterID{"returnTo", 1}, "Receive to",
                                               StringArray{"Both", "Left", "Right"}, 0));
  l.add(std::make_unique<AudioParameterFloat>(ParameterID{"returnGain", 1}, "Receive level",
                                              NormalisableRange<float>(-60.0f, 12.0f, 0.1f), 0.0f,
                                              AudioParameterFloatAttributes().withLabel("dB")));
  // Level of the original audio kept on the channels the received audio goes
  // to. -60 dB means off: the received audio replaces it.
  l.add(std::make_unique<AudioParameterFloat>(ParameterID{"inputGain", 1}, "Keep input",
                                              NormalisableRange<float>(-60.0f, 0.0f, 0.1f), -60.0f,
                                              AudioParameterFloatAttributes().withLabel("dB")));
  l.add(std::make_unique<AudioParameterFloat>(ParameterID{"bufferMs", 1}, "Receive buffer",
                                              NormalisableRange<float>(20.0f, 500.0f, 1.0f), 80.0f,
                                              AudioParameterFloatAttributes().withLabel("ms")));
  return l;
}

AblautProcessor::AblautProcessor()
    : juce::AudioProcessor(BusesProperties()
                               .withInput("Input", juce::AudioChannelSet::stereo(), true)
                               .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      params(*this, nullptr, "params", createLayout()) {
  mode = dynamic_cast<juce::AudioParameterChoice*>(params.getParameter("mode"));
  layout = dynamic_cast<juce::AudioParameterChoice*>(params.getParameter("layout"));
  sendSource = dynamic_cast<juce::AudioParameterChoice*>(params.getParameter("sendSource"));
  returnTo = dynamic_cast<juce::AudioParameterChoice*>(params.getParameter("returnTo"));
  returnGainDb = dynamic_cast<juce::AudioParameterFloat*>(params.getParameter("returnGain"));
  inputGainDb = dynamic_cast<juce::AudioParameterFloat*>(params.getParameter("inputGain"));
  bufferMs = dynamic_cast<juce::AudioParameterFloat*>(params.getParameter("bufferMs"));

  for (int i = 0; i < 2; ++i)
    lanes[(size_t)i] = std::make_unique<AblautLane>(i);
  updateRoles();
  params.addParameterListener("mode", this);
  params.addParameterListener("layout", this);
}

AblautProcessor::~AblautProcessor() {
  params.removeParameterListener("mode", this);
  params.removeParameterListener("layout", this);
  for (auto& l : lanes)
    l.reset(); // joins each lane's thread
}

void AblautProcessor::updateRoles() {
  const int m = getMode();
  for (int i = 0; i < 2; ++i) {
    const bool active = i < numActiveLanes();
    lanes[(size_t)i]->setRoles(active && m != kModeReceive, active && m != kModeSend);
  }
}

void AblautProcessor::parameterChanged(const juce::String& id, float) {
  updateRoles();
  if (id == "layout") {
    // The second lane joins or leaves.
    if (wantConnected.load()) {
      if (numActiveLanes() == 2)
        lanes[1]->connect();
      else
        lanes[1]->disconnect();
    }
  }
}

void AblautProcessor::connect() {
  wantConnected = true;
  updateRoles();
  for (int i = 0; i < 2; ++i) {
    if (i < numActiveLanes())
      lanes[(size_t)i]->connect();
    else
      lanes[(size_t)i]->disconnect();
  }
}

void AblautProcessor::disconnect() {
  wantConnected = false;
  for (auto& l : lanes)
    l->disconnect();
}

bool AblautProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
  const auto out = layouts.getMainOutputChannelSet();
  if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
    return false;
  return layouts.getMainInputChannelSet() == out;
}

void AblautProcessor::prepareToPlay(double sampleRate, int) {
  for (auto& l : lanes)
    l->prepare(sampleRate);
}

void AblautProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) {
  juce::ScopedNoDenormals noDenormals;
  const int n = buffer.getNumSamples();
  const int numCh = juce::jmin(buffer.getNumChannels(), getTotalNumInputChannels());
  if (n == 0 || numCh == 0)
    return;

  const bool two = getLayout() == kLayoutTwo;
  const int lanesUsed = two ? 2 : 1;
  const float* inL = buffer.getReadPointer(0);
  const float* inR = numCh > 1 ? buffer.getReadPointer(1) : inL;

  // 1. Sends, all taken from the untouched input.
  for (int i = 0; i < lanesUsed; ++i) {
    auto& ln = *lanes[(size_t)i];
    if (!ln.wantsSend()) {
      ln.sendLevel = 0.0f;
      continue;
    }
    // 2 languages: left lane sends L, right lane sends R. 1 language: as chosen.
    const int src = two ? (i == 0 ? 1 : 2) : sendSource->getIndex();
    ln.writeSend(n, [&](int k) { return src == 1 ? inL[k] : (src == 2 ? inR[k] : 0.5f * (inL[k] + inR[k])); });
  }
  if (!two)
    lanes[1]->sendLevel = 0.0f;

  // 2. Receives. The channels a lane writes to keep the input at the "Keep
  // input" level; channels no lane writes to pass through untouched.
  const float dryDb = inputGainDb->get();
  const float dry = dryDb <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain(dryDb);
  const float gain = juce::Decibels::decibelsToGain(returnGainDb->get(), -60.0f);
  const float buf = bufferMs->get();

  for (int i = 0; i < 2; ++i) {
    auto& ln = *lanes[(size_t)i];
    if (i >= lanesUsed || !ln.wantsReceive()) {
      ln.dropReturn();
      continue;
    }
    const int to = two ? (i == 0 ? 1 : 2) : returnTo->getIndex(); // 0 both, 1 left, 2 right
    const bool toL = numCh == 1 || to != 2;
    const bool toR = numCh > 1 && to != 1;
    if (toL)
      buffer.applyGain(0, 0, n, dry);
    if (toR)
      buffer.applyGain(1, 0, n, dry);
    const bool both = toL && toR;
    ln.readReturn(n, gain, buf, [&](int k, float l, float r) {
      if (both) {
        buffer.addSample(0, k, l);
        buffer.addSample(1, k, r);
      } else {
        // One side only (or a mono bus): fold the received audio to mono.
        buffer.addSample(toL ? 0 : 1, k, 0.5f * (l + r));
      }
    });
  }
}

// --- State ---------------------------------------------------------------------

void AblautProcessor::getStateInformation(juce::MemoryBlock& destData) {
  juce::ValueTree root(kStateTag);
  root.appendChild(params.copyState(), nullptr);
  root.setProperty("autoConnect", autoConnect(), nullptr);
  root.setProperty("eventLink", eventLink(), nullptr);
  for (int i = 0; i < 2; ++i) {
    // Lane 1 keeps the original key names so older presets still load.
    const juce::String suffix = i == 0 ? "" : "2";
    const auto s = lanes[(size_t)i]->getSettings();
    root.setProperty("sendLink" + suffix, s.sendLink, nullptr);
    root.setProperty("speakerPassword" + suffix, s.speakerPassword, nullptr);
    root.setProperty("returnLink" + suffix, s.returnLink, nullptr);
    root.setProperty("listenerPassword" + suffix, s.listenerPassword, nullptr);
  }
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
  for (int i = 0; i < 2; ++i) {
    const juce::String suffix = i == 0 ? "" : "2";
    AblautLane::Settings s;
    s.sendLink = root.getProperty("sendLink" + suffix).toString();
    s.speakerPassword = root.getProperty("speakerPassword" + suffix).toString();
    s.returnLink = root.getProperty("returnLink" + suffix).toString();
    s.listenerPassword = root.getProperty("listenerPassword" + suffix).toString();
    lanes[(size_t)i]->setSettings(s);
  }
  setAutoConnect((bool)root.getProperty("autoConnect", false));
  setEventLink(root.getProperty("eventLink").toString());
  updateRoles();
  // vMix restores the plugin state when it opens a preset.
  if (autoConnect())
    connect();
}

juce::AudioProcessorEditor* AblautProcessor::createEditor() { return new AblautEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new AblautProcessor(); }
