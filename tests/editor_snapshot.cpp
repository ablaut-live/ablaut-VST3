// Renders the plugin window to PNG files for a visual check, in both layouts.
// Usage: editor_snapshot <output-folder>
#include "../plugin/PluginEditor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <windows.h>

// Runs pending messages for a while, so the channel list can load.
static void pumpMessages(int ms) {
  const auto end = juce::Time::getMillisecondCounter() + (juce::uint32)ms;
  while (juce::Time::getMillisecondCounter() < end) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    juce::Thread::sleep(20);
  }
}

int main(int argc, char** argv) {
  juce::ScopedJuceInitialiser_GUI gui;
  const juce::File out(argc > 1 ? juce::String(argv[1]) : juce::File::getCurrentWorkingDirectory().getFullPathName());

  AblautProcessor proc;
  // The live test event, so the channel lists show real entries.
  proc.setEventLink("https://voice.silvans.ch/listen/test");
  for (int layout = 0; layout < 2; ++layout) {
    proc.params.getParameter("layout")->setValueNotifyingHost(layout == 0 ? 0.0f : 1.0f);
    proc.params.getParameter("mode")->setValueNotifyingHost(1.0f); // Send + Receive
    AblautLane::Settings s;
    s.sendLink = "https://voice.silvans.ch/speak/test/test2";
    s.returnLink = layout == 0 ? "https://voice.silvans.ch/listen/test/en" : "https://voice.silvans.ch/listen/test/de";
    proc.lane(0).setSettings(s);
    s.returnLink = "https://voice.silvans.ch/listen/test/en";
    proc.lane(1).setSettings(s);

    std::unique_ptr<juce::AudioProcessorEditor> editor(proc.createEditor());
    editor->setVisible(true);
    pumpMessages(3000);
    auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, 1.0f);
    auto file = out.getChildFile(layout == 0 ? "editor-1-language.png" : "editor-2-languages.png");
    file.deleteFile();
    juce::FileOutputStream stream(file);
    juce::PNGImageFormat().writeImageToStream(image, stream);
    std::printf("wrote %s (%dx%d)\n", file.getFullPathName().toRawUTF8(), image.getWidth(), image.getHeight());
  }
  return 0;
}
