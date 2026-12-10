#pragma once

// Minimal WASAPI audio I/O for the companion app: shared mode, float stereo
// at 48 kHz (Windows converts from the device format), event driven.
// Inputs include loopback of playback devices, so any vMix bus sent to an
// output device can be picked up without a cable.

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include <atomic>
#include <functional>

namespace wasapi {

constexpr int kRate = 48000;

struct Device {
  juce::String id;     // endpoint id
  juce::String name;   // friendly name, as Windows shows it
  bool loopback = false; // record what this playback device plays
  juce::String key() const { return (loopback ? "loopback:" : "") + id; }
  juce::String label() const { return loopback ? "Playback: " + name : name; }
};

juce::Array<Device> listInputs();  // recording devices, then loopback of playback devices
juce::Array<Device> listOutputs(); // playback devices

// Records a device into a stereo FIFO.
class Capture : private juce::Thread {
public:
  Capture();
  ~Capture() override;

  void start(const Device& d);
  void stop();

  // Reads up to n frames; returns how many were read.
  int read(float* left, float* right, int n);
  int available() const { return fifo.getNumReady(); }
  void skip(int n);

  juce::String status() const;
  std::atomic<float> level{0.0f};

private:
  void run() override;
  bool runOnce();
  void push(const float* interleaved, int frames, bool silent);

  Device device;
  juce::AbstractFifo fifo{kRate};
  juce::AudioBuffer<float> store{2, kRate};
  mutable juce::CriticalSection statusLock;
  juce::String statusText;
  void setStatus(const juce::String& s);
};

// Plays to a device; pulls audio from a callback on its own thread.
class Render : private juce::Thread {
public:
  using Callback = std::function<void(float* interleaved, int frames)>;
  Render();
  ~Render() override;

  void start(const Device& d, Callback cb);
  void stop();
  bool running() const { return isThreadRunning(); }
  juce::String status() const;

private:
  void run() override;
  bool runOnce();

  Device device;
  Callback callback;
  mutable juce::CriticalSection statusLock;
  juce::String statusText;
  void setStatus(const juce::String& s);
};

} // namespace wasapi
