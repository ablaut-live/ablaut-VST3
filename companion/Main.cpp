// Ablaut Companion: the plugin's engine and window as a Windows tray app.
// It records a microphone, a cable or the sound of any playback device, sends
// it to ablaut, and plays what it receives to a playback device. vMix (or
// anything else) can stay open while it is updated or restarted.

#include "../plugin/PluginEditor.h"
#include "../plugin/PluginProcessor.h"
#include "Wasapi.h"

#include <BinaryData.h>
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

// --- Audio: capture -> processor -> render ---------------------------------------

class Engine : private juce::Thread {
public:
  explicit Engine(AblautProcessor& p) : juce::Thread("Ablaut clock"), proc(p) {
    proc.setPlayConfigDetails(2, 2, wasapi::kRate, kMaxFrames);
    proc.prepareToPlay(wasapi::kRate, kMaxFrames);
  }
  ~Engine() override { stop(); }

  void start(const wasapi::Device* input, const wasapi::Device* output) {
    stop();
    if (input != nullptr)
      capture.start(*input);
    if (output != nullptr)
      render.start(*output, [this](float* out, int n) { process(out, n); });
    else
      startThread(juce::Thread::Priority::highest); // nothing to play to: keep time ourselves
  }

  void stop() {
    stopThread(2000);
    render.stop();
    capture.stop();
  }

  wasapi::Capture capture;
  wasapi::Render render;

private:
  static constexpr int kMaxFrames = 4800;
  static constexpr int kTick = 480; // 10 ms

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

  // Runs one block through the plugin; writes interleaved stereo to out.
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
      for (int i = 0; i < n; ++i) {
        out[2 * (done + i)] = buffer.getSample(0, i);
        out[2 * (done + i) + 1] = buffer.getSample(1, i);
      }
      done += n;
    }
  }

  AblautProcessor& proc;
  juce::AudioBuffer<float> buffer{2, kMaxFrames};
  juce::MidiBuffer midi;
};

// --- Device pickers, shown inside the plugin window -------------------------------

class DevicePanel : public juce::Component, private juce::Timer {
public:
  static constexpr int kHeight = 2 * 26 + 6 + 10;

  DevicePanel(Engine& e, std::function<void()> changed) : engine(e), onChanged(std::move(changed)) {
    for (auto* l : {&inputLabel, &outputLabel}) {
      l->setColour(juce::Label::textColourId, kText);
      l->setFont(juce::FontOptions(13.0f));
      addAndMakeVisible(l);
    }
    for (auto* l : {&inputStatus, &outputStatus}) {
      l->setFont(juce::FontOptions(12.0f));
      addAndMakeVisible(l);
    }
    inputBox.setTextWhenNothingSelected("Choose a microphone, cable or playback device");
    outputBox.setTextWhenNothingSelected("None");
    inputBox.onChange = [this] { apply(); };
    outputBox.onChange = [this] { apply(); };
    addAndMakeVisible(inputBox);
    addAndMakeVisible(outputBox);
    refreshButton.onClick = [this] { refresh(); };
    addAndMakeVisible(refreshButton);
    startWithWindows.setColour(juce::ToggleButton::textColourId, kText);
    startWithWindows.setToggleState(startsWithWindows(), juce::dontSendNotification);
    startWithWindows.onClick = [this] { setStartWithWindows(startWithWindows.getToggleState()); };
    addAndMakeVisible(startWithWindows);
    startTimerHz(4);
  }

  void select(const juce::String& inputKey, const juce::String& outputKey) {
    wantedInput = inputKey;
    wantedOutput = outputKey;
    refresh();
  }

  void selectFirstLoopback() {
    for (int i = 0; i < inputs.size(); ++i)
      if (inputs[i].loopback) {
        inputBox.setSelectedId(i + 1, juce::sendNotificationSync);
        return;
      }
  }

  juce::String inputKey() const { return pick(inputs, inputBox, 1).key(); }
  juce::String outputKey() const { return pick(outputs, outputBox, 2).key(); }

  void resized() override {
    auto r = getLocalBounds();
    auto row1 = r.removeFromTop(26);
    inputLabel.setBounds(row1.removeFromLeft(110));
    inputStatus.setBounds(row1.removeFromRight(110));
    row1.removeFromRight(6);
    refreshButton.setBounds(row1.removeFromRight(130).reduced(0, 1));
    row1.removeFromRight(6);
    inputBox.setBounds(row1.reduced(0, 1));
    r.removeFromTop(6);
    auto row2 = r.removeFromTop(26);
    outputLabel.setBounds(row2.removeFromLeft(110));
    outputStatus.setBounds(row2.removeFromRight(110));
    row2.removeFromRight(6);
    startWithWindows.setBounds(row2.removeFromRight(130));
    row2.removeFromRight(6);
    outputBox.setBounds(row2.reduced(0, 1));
  }

private:
  // Item ids: inputs 1..n; outputs 1 = None, then 2..n+1.
  static wasapi::Device pick(const juce::Array<wasapi::Device>& list, const juce::ComboBox& box, int first) {
    const int i = box.getSelectedId() - first;
    return juce::isPositiveAndBelow(i, list.size()) ? list[i] : wasapi::Device{};
  }

  void refresh() {
    if (inputBox.getSelectedId() > 0)
      wantedInput = inputKey();
    if (outputBox.getSelectedId() > 0)
      wantedOutput = outputKey();
    inputs = wasapi::listInputs();
    outputs = wasapi::listOutputs();
    inputBox.clear(juce::dontSendNotification);
    outputBox.clear(juce::dontSendNotification);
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
    apply();
  }

  void apply() {
    const auto in = pick(inputs, inputBox, 1);
    const auto out = pick(outputs, outputBox, 2);
    engine.start(in.id.isNotEmpty() ? &in : nullptr, out.id.isNotEmpty() ? &out : nullptr);
    if (onChanged)
      onChanged();
  }

  void timerCallback() override {
    show(inputStatus, inputBox.getSelectedId() > 0 ? engine.capture.status() : "Off");
    show(outputStatus, outputBox.getSelectedId() > 1 ? engine.render.status() : "Off");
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
  juce::String wantedInput, wantedOutput;
  juce::Label inputLabel{{}, "Audio in"}, outputLabel{{}, "Audio out"}, inputStatus, outputStatus;
  juce::ComboBox inputBox, outputBox;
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
      snapshotFile = commandLine.fromFirstOccurrenceOf("--snapshot", false, false).trim().unquoted();
    proc = std::make_unique<AblautProcessor>();
    engine = std::make_unique<Engine>(*proc);

    // Restore the plugin settings first: auto-connect happens in there.
    juce::String inputKey, outputKey;
    if (auto xml = juce::XmlDocument::parse(settingsFile())) {
      inputKey = xml->getStringAttribute("input");
      outputKey = xml->getStringAttribute("output");
      juce::MemoryBlock state;
      if (state.fromBase64Encoding(xml->getStringAttribute("plugin")))
        proc->setStateInformation(state.getData(), (int)state.getSize());
    }

    editor.reset(dynamic_cast<AblautEditor*>(proc->createEditor()));
    editor->setAutoConnectText("Connect when the app starts");
    devices = std::make_unique<DevicePanel>(*engine, [this] { save(); });
    editor->setExtraSection(devices.get(), DevicePanel::kHeight);
    devices->select(inputKey, outputKey);

    window = std::make_unique<MainWindow>(editor.get());
    tray = std::make_unique<Tray>([this] { showWindow(); }, [this] { systemRequestedQuit(); });
    if (!commandLine.contains("--minimized"))
      showWindow();
    // --snapshot <file.png>: a self-check for development. Picks the first
    // playback device as input, waits 3 s, renders the window and quits,
    // without touching the saved settings.
    if (commandLine.contains("--snapshot")) {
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
                                                      "\nrender: " + engine->render.status() + "\n");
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
    xml.setAttribute("input", devices->inputKey());
    xml.setAttribute("output", devices->outputKey());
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
