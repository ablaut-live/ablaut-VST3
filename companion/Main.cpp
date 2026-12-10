// Ablaut Companion: the plugin's engine and window as a Windows tray app.
// It records a microphone, a cable, the sound of any playback device or an
// ASIO channel pair, sends it to ablaut, and plays what it receives. vMix (or
// anything else) can stay open while it is updated or restarted.

#include "../plugin/PluginEditor.h"
#include "../plugin/PluginProcessor.h"
#include "Wasapi.h"

#include <BinaryData.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_extra/juce_gui_extra.h>

namespace {

const juce::Colour kText(0xffffffff), kOk(0xff9be58a), kWarn(0xffe0a030), kBad(0xffe05a50);
const juce::String kRunKey = "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run\\Ablaut Companion";

juce::File settingsFile() {
  return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
      .getChildFile("Ablaut")
      .getChildFile("Companion.xml");
}

bool startsWithWindows() { return juce::WindowsRegistry::valueExists(kRunKey); }

void setStartWithWindows(bool on) {
  if (on)
    juce::WindowsRegistry::setValue(
        kRunKey, "\"" + juce::File::getSpecialLocation(juce::File::currentExecutableFile).getFullPathName() +
                     "\" --minimized");
  else
    juce::WindowsRegistry::deleteValue(kRunKey);
}

// --- Audio: device -> processor -> device ------------------------------------------
//
// Two ways in and out:
//  - Windows audio: WASAPI, separate devices for in and out (loopback too).
//    The output device clocks the plugin, or a 10 ms timer when there is none.
//  - ASIO: one driver (for example VB-Matrix VASIO-8) with a channel pair in
//    and a channel pair out, on the driver's own clock.

class Engine : private juce::Thread, private juce::AudioIODeviceCallback {
public:
  explicit Engine(AblautProcessor& p) : juce::Thread("Ablaut clock"), proc(p) {
    prepare(wasapi::kRate, kMaxFrames);
    asio.initialise(0, 0, nullptr, false);
  }
  ~Engine() override { stop(); }

  void startWindows(const wasapi::Device* input, const wasapi::Device* output) {
    stop();
    prepare(wasapi::kRate, kMaxFrames);
    if (input != nullptr)
      capture.start(*input);
    if (output != nullptr)
      render.start(*output, [this](float* out, int n) { process(out, n); });
    else
      startThread(juce::Thread::Priority::highest); // nothing to play to: keep time ourselves
  }

  // Opens an ASIO driver with one channel pair in and one out (-1 = none).
  // Returns an error, or an empty string.
  juce::String startAsio(const juce::String& driver, int inFirst, int outFirst) {
    stop();
    asio.setCurrentAudioDeviceType("ASIO", true);
    auto setup = asio.getAudioDeviceSetup();
    setup.inputDeviceName = setup.outputDeviceName = driver;
    setup.useDefaultInputChannels = setup.useDefaultOutputChannels = false;
    setup.inputChannels.clear();
    setup.outputChannels.clear();
    if (inFirst >= 0)
      setup.inputChannels.setRange(inFirst, 2, true);
    if (outFirst >= 0)
      setup.outputChannels.setRange(outFirst, 2, true);
    const auto error = asio.setAudioDeviceSetup(setup, true);
    if (error.isNotEmpty())
      return error;
    asio.addAudioCallback(this);
    asioRunning = true;
    return {};
  }

  void stop() {
    if (asioRunning) {
      asio.removeAudioCallback(this);
      asio.closeAudioDevice();
      asioRunning = false;
    }
    stopThread(2000);
    render.stop();
    capture.stop();
  }

  juce::StringArray asioDrivers() {
    for (auto* type : asio.getAvailableDeviceTypes())
      if (type->getTypeName() == "ASIO") {
        type->scanForDevices();
        return type->getDeviceNames();
      }
    return {};
  }

  // Channel names of the open ASIO driver.
  juce::StringArray asioChannels(bool input) {
    if (auto* d = asio.getCurrentAudioDevice())
      return input ? d->getInputChannelNames() : d->getOutputChannelNames();
    return {};
  }

  juce::String asioStatus() {
    if (auto* d = asio.getCurrentAudioDevice(); d != nullptr && asioRunning)
      return juce::String(d->getCurrentSampleRate() / 1000.0, 1) + " kHz, " +
             juce::String(d->getCurrentBufferSizeSamples()) + " samples";
    return {};
  }

  wasapi::Capture capture;
  wasapi::Render render;

private:
  static constexpr int kMaxFrames = 4800;
  static constexpr int kTick = 480; // 10 ms

  void prepare(double rate, int frames) {
    proc.setPlayConfigDetails(2, 2, rate, frames);
    proc.prepareToPlay(rate, frames);
  }

  void run() override {
    juce::HeapBlock<float> scratch(kTick * 2);
    auto next = juce::Time::getMillisecondCounterHiRes();
    while (!threadShouldExit()) {
      process(scratch.get(), kTick);
      next += 10.0;
      const auto wait = next - juce::Time::getMillisecondCounterHiRes();
      if (wait > 0)
        juce::Thread::sleep((int)wait);
      else if (wait < -200.0)
        next = juce::Time::getMillisecondCounterHiRes(); // fell far behind: start over
    }
  }

  // Windows audio: runs one block through the plugin; interleaved stereo out.
  void process(float* out, int frames) {
    for (int done = 0; done < frames;) {
      const int n = juce::jmin(frames - done, kMaxFrames);
      // Keep the input latency low: drop what piled up beyond 100 ms.
      if (capture.available() > wasapi::kRate / 10)
        capture.skip(capture.available() - wasapi::kRate / 50);
      buffer.setSize(2, n, false, false, true);
      const int got = capture.read(buffer.getWritePointer(0), buffer.getWritePointer(1), n);
      if (got < n) {
        buffer.clear(0, got, n - got);
        buffer.clear(1, got, n - got);
      }
      proc.processBlock(buffer, midi);
      // The plugin passes audio through in Send mode; the app plays nothing then,
      // so a device can't hear itself (loopback, or ASIO in and out).
      if (proc.getMode() == AblautProcessor::kModeSend)
        buffer.clear();
      for (int i = 0; i < n; ++i) {
        out[2 * (done + i)] = buffer.getSample(0, i);
        out[2 * (done + i) + 1] = buffer.getSample(1, i);
      }
      done += n;
    }
  }

  // ASIO: the driver calls this with the active channels only.
  void audioDeviceAboutToStart(juce::AudioIODevice* d) override {
    prepare(d->getCurrentSampleRate(), juce::jmax(kMaxFrames, d->getCurrentBufferSizeSamples()));
  }
  void audioDeviceStopped() override {}

  void audioDeviceIOCallbackWithContext(const float* const* in, int numIn, float* const* out, int numOut, int n,
                                        const juce::AudioIODeviceCallbackContext&) override {
    for (int done = 0; done < n;) {
      const int m = juce::jmin(n - done, kMaxFrames);
      buffer.setSize(2, m, false, false, true);
      for (int ch = 0; ch < 2; ++ch) {
        if (numIn > 0)
          buffer.copyFrom(ch, 0, in[juce::jmin(ch, numIn - 1)] + done, m);
        else
          buffer.clear(ch, 0, m);
      }
      proc.processBlock(buffer, midi);
      // The plugin passes audio through in Send mode; the app plays nothing then,
      // so a device can't hear itself (loopback, or ASIO in and out).
      if (proc.getMode() == AblautProcessor::kModeSend)
        buffer.clear();
      for (int ch = 0; ch < numOut; ++ch)
        juce::FloatVectorOperations::copy(out[ch] + done, buffer.getReadPointer(juce::jmin(ch, 1)), m);
      done += m;
    }
  }

  AblautProcessor& proc;
  juce::AudioDeviceManager asio;
  bool asioRunning = false;
  juce::AudioBuffer<float> buffer{2, kMaxFrames};
  juce::MidiBuffer midi;
};

// --- Device pickers, shown inside the plugin window -------------------------------

class DevicePanel : public juce::Component, private juce::Timer {
public:
  static constexpr int kHeight = 3 * 26 + 2 * 6 + 10;
  enum Driver { kWindows = 1, kAsio = 2 };

  DevicePanel(Engine& e, std::function<void()> changed) : engine(e), onChanged(std::move(changed)) {
    for (auto* l : {&driverLabel, &inputLabel, &outputLabel}) {
      l->setColour(juce::Label::textColourId, kText);
      l->setFont(juce::FontOptions(13.0f));
      addAndMakeVisible(l);
    }
    for (auto* l : {&inputStatus, &outputStatus}) {
      l->setFont(juce::FontOptions(12.0f));
      addAndMakeVisible(l);
    }
    driverBox.addItem("Windows audio", kWindows);
    driverBox.addItem("ASIO", kAsio);
    driverBox.setSelectedId(kWindows, juce::dontSendNotification);
    driverBox.onChange = [this] { refresh(); };
    inputBox.onChange = [this] { apply(); };
    outputBox.onChange = [this] { apply(); };
    inputPair.onChange = [this] { apply(); };
    outputPair.onChange = [this] { apply(); };
    for (auto* c : {&driverBox, &inputBox, &outputBox, &inputPair, &outputPair})
      addAndMakeVisible(c);
    refreshButton.onClick = [this] { refresh(); };
    addAndMakeVisible(refreshButton);
    startWithWindows.setColour(juce::ToggleButton::textColourId, kText);
    startWithWindows.setToggleState(startsWithWindows(), juce::dontSendNotification);
    startWithWindows.onClick = [this] { setStartWithWindows(startWithWindows.getToggleState()); };
    addAndMakeVisible(startWithWindows);
    startTimerHz(4);
  }

  void restore(const juce::XmlElement* xml) {
    if (xml != nullptr) {
      wantedInput = xml->getStringAttribute("input");
      wantedOutput = xml->getStringAttribute("output");
      wantedAsio = xml->getStringAttribute("asioDriver");
      wantedAsioIn = xml->getIntAttribute("asioIn", 0);
      wantedAsioOut = xml->getIntAttribute("asioOut", 0);
      driverBox.setSelectedId(xml->getStringAttribute("driver") == "asio" ? kAsio : kWindows,
                              juce::dontSendNotification);
    }
    refresh();
  }

  void store(juce::XmlElement& xml) const {
    xml.setAttribute("driver", asioMode() ? "asio" : "windows");
    xml.setAttribute("input", wantedInput);
    xml.setAttribute("output", wantedOutput);
    xml.setAttribute("asioDriver", wantedAsio);
    xml.setAttribute("asioIn", wantedAsioIn);
    xml.setAttribute("asioOut", wantedAsioOut);
  }

  void selectFirstLoopback() {
    driverBox.setSelectedId(kWindows, juce::sendNotificationSync);
    for (int i = 0; i < inputs.size(); ++i)
      if (inputs[i].loopback) {
        inputBox.setSelectedId(i + 1, juce::sendNotificationSync);
        return;
      }
  }

  void selectAsio(const juce::String& driver) {
    driverBox.setSelectedId(kAsio, juce::sendNotificationSync);
    const int i = asioDrivers.indexOf(driver);
    if (i >= 0)
      inputBox.setSelectedId(i + 1, juce::sendNotificationSync);
  }

  void resized() override {
    auto r = getLocalBounds();
    auto row0 = r.removeFromTop(26);
    driverLabel.setBounds(row0.removeFromLeft(110));
    driverBox.setBounds(row0.removeFromLeft(170).reduced(0, 1));
    startWithWindows.setBounds(row0.removeFromRight(160));
    row0.removeFromRight(6);
    refreshButton.setBounds(row0.removeFromRight(130).reduced(0, 1));
    for (auto [label, box, pair, status] :
         {std::tuple{&inputLabel, &inputBox, &inputPair, &inputStatus},
          std::tuple{&outputLabel, &outputBox, &outputPair, &outputStatus}}) {
      r.removeFromTop(6);
      auto row = r.removeFromTop(26);
      label->setBounds(row.removeFromLeft(110));
      status->setBounds(row.removeFromRight(110));
      row.removeFromRight(6);
      if (asioMode()) {
        pair->setBounds(row.removeFromRight(170).reduced(0, 1));
        row.removeFromRight(6);
      }
      box->setBounds(row.reduced(0, 1));
    }
  }

private:
  bool asioMode() const { return driverBox.getSelectedId() == kAsio; }

  // Rebuilds the lists for the chosen driver, keeping what was picked.
  void refresh() {
    const bool a = asioMode();
    inputPair.setVisible(a);
    outputPair.setVisible(a);
    outputBox.setEnabled(!a);
    inputBox.clear(juce::dontSendNotification);
    outputBox.clear(juce::dontSendNotification);

    if (a) {
      asioDrivers = engine.asioDrivers();
      inputBox.setTextWhenNoChoicesAvailable("No ASIO drivers found");
      inputBox.setTextWhenNothingSelected("Choose an ASIO driver");
      for (int i = 0; i < asioDrivers.size(); ++i) {
        inputBox.addItem(asioDrivers[i], i + 1);
        if (asioDrivers[i] == wantedAsio)
          inputBox.setSelectedId(i + 1, juce::dontSendNotification);
      }
      outputBox.setTextWhenNothingSelected("Same ASIO driver");
    } else {
      inputs = wasapi::listInputs();
      outputs = wasapi::listOutputs();
      inputBox.setTextWhenNothingSelected("Choose a microphone, cable or playback device");
      bool loopbackHeader = false;
      for (int i = 0; i < inputs.size(); ++i) {
        if (inputs[i].loopback && !loopbackHeader) {
          inputBox.addSectionHeading("What a playback device plays");
          loopbackHeader = true;
        }
        inputBox.addItem(inputs[i].label(), i + 1);
        if (inputs[i].key() == wantedInput)
          inputBox.setSelectedId(i + 1, juce::dontSendNotification);
      }
      outputBox.addItem("None (send only)", 1);
      outputBox.setSelectedId(1, juce::dontSendNotification);
      for (int i = 0; i < outputs.size(); ++i) {
        outputBox.addItem(outputs[i].name, i + 2);
        if (outputs[i].key() == wantedOutput)
          outputBox.setSelectedId(i + 2, juce::dontSendNotification);
      }
    }
    resized();
    apply();
  }

  // Lists channel pairs "1/2 ...". Ids: first channel + 2; 1 = None.
  static void fillPairs(juce::ComboBox& box, const juce::StringArray& names, int wanted) {
    box.clear(juce::dontSendNotification);
    box.addItem("None", 1);
    box.setSelectedId(1, juce::dontSendNotification);
    for (int ch = 0; ch + 1 < names.size(); ch += 2) {
      box.addItem(juce::String(ch + 1) + "/" + juce::String(ch + 2) + "  " + names[ch] + " / " + names[ch + 1], ch + 2);
      if (ch == wanted)
        box.setSelectedId(ch + 2, juce::dontSendNotification);
    }
  }

  void apply() {
    asioError.clear();
    if (asioMode()) {
      const int d = inputBox.getSelectedId() - 1;
      if (!juce::isPositiveAndBelow(d, asioDrivers.size())) {
        engine.stop();
        inputPair.clear(juce::dontSendNotification);
        outputPair.clear(juce::dontSendNotification);
      } else {
        if (inputPair.getNumItems() > 0 && asioDrivers[d] == wantedAsio) {
          wantedAsioIn = inputPair.getSelectedId() - 2;
          wantedAsioOut = outputPair.getSelectedId() - 2;
        }
        wantedAsio = asioDrivers[d];
        outputBox.setTextWhenNothingSelected(wantedAsio);
        asioError = engine.startAsio(wantedAsio, wantedAsioIn, wantedAsioOut);
        fillPairs(inputPair, engine.asioChannels(true), wantedAsioIn);
        fillPairs(outputPair, engine.asioChannels(false), wantedAsioOut);
      }
    } else {
      const int i = inputBox.getSelectedId() - 1, o = outputBox.getSelectedId() - 2;
      const auto in = juce::isPositiveAndBelow(i, inputs.size()) ? inputs[i] : wasapi::Device{};
      const auto out = juce::isPositiveAndBelow(o, outputs.size()) ? outputs[o] : wasapi::Device{};
      if (inputBox.getSelectedId() > 0)
        wantedInput = in.key();
      wantedOutput = out.key();
      engine.startWindows(in.id.isNotEmpty() ? &in : nullptr, out.id.isNotEmpty() ? &out : nullptr);
    }
    if (onChanged)
      onChanged();
  }

  void timerCallback() override {
    if (asioMode()) {
      const auto s = asioError.isNotEmpty() ? asioError : inputBox.getSelectedId() > 0 ? engine.asioStatus() : "Off";
      show(inputStatus, asioError.isEmpty() && s != "Off" && s.isNotEmpty() ? "Running" : s);
      inputStatus.setTooltip(s);
      show(outputStatus, inputBox.getSelectedId() > 0 && outputPair.getSelectedId() > 1 && asioError.isEmpty()
                             ? "Running"
                             : "Off");
    } else {
      show(inputStatus, inputBox.getSelectedId() > 0 ? engine.capture.status() : "Off");
      show(outputStatus, outputBox.getSelectedId() > 1 ? engine.render.status() : "Off");
    }
  }

  static void show(juce::Label& l, const juce::String& s) {
    l.setText(s, juce::dontSendNotification);
    l.setColour(juce::Label::textColourId, s == "Running" ? kOk : s == "Off" || s.isEmpty() ? kText
                                                          : s.startsWith("Starting")         ? kWarn
                                                                                             : kBad);
    l.setTooltip(s);
  }

  Engine& engine;
  std::function<void()> onChanged;
  juce::Array<wasapi::Device> inputs, outputs;
  juce::StringArray asioDrivers;
  juce::String wantedInput, wantedOutput, wantedAsio, asioError;
  int wantedAsioIn = 0, wantedAsioOut = 0;
  juce::Label driverLabel{{}, "Driver"}, inputLabel{{}, "Audio in"}, outputLabel{{}, "Audio out"};
  juce::Label inputStatus, outputStatus;
  juce::ComboBox driverBox, inputBox, outputBox, inputPair, outputPair;
  juce::TextButton refreshButton{"Refresh devices"};
  juce::ToggleButton startWithWindows{"Start with Windows"};
};

// --- Window and tray --------------------------------------------------------------

class MainWindow : public juce::DocumentWindow, private juce::ComponentListener {
public:
  MainWindow(juce::Component* content)
      : juce::DocumentWindow("Ablaut Companion", juce::Colour(0xff2f5d52), juce::DocumentWindow::minimiseButton |
                                                                               juce::DocumentWindow::closeButton) {
    setUsingNativeTitleBar(true);
    setContentNonOwned(content, true);
    content->addComponentListener(this);
    setResizable(false, false);
    centreWithSize(getWidth(), getHeight());
  }

  // Closing only hides the window: the app keeps running in the tray.
  void closeButtonPressed() override { setVisible(false); }

private:
  void componentMovedOrResized(juce::Component& c, bool, bool wasResized) override {
    if (wasResized)
      setContentComponentSize(c.getWidth(), c.getHeight());
  }
};

class Tray : public juce::SystemTrayIconComponent {
public:
  Tray(std::function<void()> open, std::function<void()> quit) : onOpen(std::move(open)), onQuit(std::move(quit)) {
    const auto icon = juce::ImageCache::getFromMemory(BinaryData::ablautmark_png, BinaryData::ablautmark_pngSize);
    setIconImage(icon, icon);
    setIconTooltip("Ablaut Companion");
  }

  void mouseDown(const juce::MouseEvent& e) override {
    if (e.mods.isPopupMenu()) {
      juce::PopupMenu m;
      m.addItem("Open Ablaut", onOpen);
      m.addSeparator();
      m.addItem("Quit", onQuit);
      juce::Process::makeForegroundProcess();
      m.showMenuAsync(juce::PopupMenu::Options());
    } else {
      onOpen();
    }
  }

private:
  std::function<void()> onOpen, onQuit;
};

} // namespace

class CompanionApp : public juce::JUCEApplication, private juce::Timer {
public:
  const juce::String getApplicationName() override { return "Ablaut Companion"; }
  const juce::String getApplicationVersion() override { return "0.1.0"; }
  bool moreThanOneInstanceAllowed() override { return false; }

  void initialise(const juce::String& commandLine) override {
    if (commandLine.contains("--snapshot"))
      snapshotFile = commandLine.fromFirstOccurrenceOf("--snapshot", false, false)
                         .upToFirstOccurrenceOf("--asio", false, false).trim().unquoted();
    proc = std::make_unique<AblautProcessor>();
    engine = std::make_unique<Engine>(*proc);

    // Restore the plugin settings first: auto-connect happens in there.
    auto xml = juce::XmlDocument::parse(settingsFile());
    if (xml != nullptr) {
      juce::MemoryBlock state;
      if (state.fromBase64Encoding(xml->getStringAttribute("plugin")))
        proc->setStateInformation(state.getData(), (int)state.getSize());
    }

    editor.reset(dynamic_cast<AblautEditor*>(proc->createEditor()));
    editor->setAutoConnectText("Connect when the app starts");
    devices = std::make_unique<DevicePanel>(*engine, [this] { save(); });
    editor->setExtraSection(devices.get(), DevicePanel::kHeight);
    devices->restore(snapshotFile.isEmpty() ? xml.get() : nullptr);

    window = std::make_unique<MainWindow>(editor.get());
    tray = std::make_unique<Tray>([this] { showWindow(); }, [this] { systemRequestedQuit(); });
    if (!commandLine.contains("--minimized"))
      showWindow();
    // --snapshot <file.png>: a self-check for development. Picks the first
    // playback device as input, waits 3 s, renders the window and quits,
    // without touching the saved settings.
    if (commandLine.contains("--snapshot")) {
      if (commandLine.contains("--asio"))
        devices->selectAsio(commandLine.fromFirstOccurrenceOf("--asio", false, false)
                                .upToFirstOccurrenceOf("--snapshot", false, false).trim().unquoted());
      else
        devices->selectFirstLoopback();
      juce::Timer::callAfterDelay(3000, [this] {
        auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f);
        juce::File file(snapshotFile);
        file.deleteFile();
        juce::FileOutputStream out(file);
        juce::PNGImageFormat().writeImageToStream(image, out);
        out.flush();
        file.withFileExtension("txt").replaceWithText("capture: " + engine->capture.status() +
                                                      "\nlevel: " + juce::String(engine->capture.level.load()) +
                                                      "\nrender: " + engine->render.status() + "\nasio: " + engine->asioStatus() + "\n");
        quit();
      });
      return;
    }
    startTimer(5000);
  }

  void shutdown() override {
    stopTimer();
    save();
    engine->stop();
    proc->disconnect();
    tray.reset();
    window.reset();
    editor.reset();
    devices.reset();
    engine.reset();
    proc.reset();
  }

  void anotherInstanceStarted(const juce::String&) override { showWindow(); }
  void systemRequestedQuit() override { quit(); }

private:
  void showWindow() {
    window->setVisible(true);
    window->setMinimised(false);
    window->toFront(true);
  }

  // Saves when anything changed (links, passwords, devices, controls).
  void timerCallback() override { save(); }

  void save() {
    if (proc == nullptr || devices == nullptr || snapshotFile.isNotEmpty())
      return;
    juce::MemoryBlock state;
    proc->getStateInformation(state);
    juce::XmlElement xml("AblautCompanion");
    devices->store(xml);
    xml.setAttribute("plugin", state.toBase64Encoding());
    const auto text = xml.toString();
    if (text == lastSaved)
      return;
    settingsFile().getParentDirectory().createDirectory();
    if (settingsFile().replaceWithText(text))
      lastSaved = text;
  }

  std::unique_ptr<AblautProcessor> proc;
  std::unique_ptr<Engine> engine;
  std::unique_ptr<AblautEditor> editor;
  std::unique_ptr<DevicePanel> devices;
  std::unique_ptr<MainWindow> window;
  std::unique_ptr<Tray> tray;
  juce::String lastSaved, snapshotFile;
};

// START_JUCE_APPLICATION, spelled out: the plugin's shared code marks this
// build as a plugin, where the macro is refused.
JUCE_CREATE_APPLICATION_DEFINE(CompanionApp)
JUCE_MAIN_FUNCTION_DEFINITION
