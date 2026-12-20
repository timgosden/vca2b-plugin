// Runs a Neural Amp Modeler capture of the unit (compression off) as the tube colour stage.
// Handles level calibration from the .nam file's input/output level metadata and resamples
// when the session rate differs from the rate the capture was trained at.
#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include <memory>
#include <vector>

namespace nam { class DSP; }

// Streaming windowed-sinc resampler with a fixed delay of 'halfTaps' input samples.
class StreamResampler
{
public:
    // delayInInputSamples >= halfTaps sets an exact (fractional) delay through the converter.
    void prepare (double inRate, double outRate, int maxInput, double delayInInputSamples = halfTaps);
    void push (const float* in, int n);
    int pull (float* out, int maxOut);          // produces as many samples as the input allows
    double getDelayInInputSamples() const { return delay; }
    static constexpr int halfTaps = 16;

private:
    static constexpr int phases = 256;
    double delay = halfTaps;
    std::vector<float> table;                    // (phases + 1) * 2 * halfTaps
    std::vector<float> buf;
    int written = 0;
    double pos = 0.0, step = 1.0;
};

// Host rate -> model rate -> host rate, with a fixed whole-sample latency.
class RateBridge
{
public:
    void prepare (double hostRate, double modelRate, int maxBlock);
    int getLatencySamples() const { return latency; }
    // Runs 'middle' on the model-rate samples (in place) and writes exactly n host-rate samples back to x.
    template <typename Fn>
    void process (float* x, int n, Fn&& middle)
    {
        up.push (x, n);
        const int made = up.pull (modelBuf.data(), (int) modelBuf.size());
        middle (modelBuf.data(), made);
        down.push (modelBuf.data(), made);
        count += down.pull (fifo.data() + count, (int) fifo.size() - count);
        const int take = std::min (count, n);
        std::copy (fifo.begin(), fifo.begin() + take, x);
        std::fill (x + take, x + n, 0.0f);
        std::copy (fifo.begin() + take, fifo.begin() + count, fifo.begin());
        count -= take;
    }

private:
    StreamResampler up, down;
    std::vector<float> modelBuf, fifo;
    int count = 0, latency = 0;
};

class NamStage
{
public:
    NamStage();
    ~NamStage();

    // Message thread
    bool load (const juce::File& file, double sampleRate, int maxBlock, juce::String& error);
    void clear();
    void prepare (double sampleRate, int maxBlock);
    juce::String getModelName() const;
    bool isLoaded() const;

    // Audio thread. dbuAtZeroDbfs is the plugin's calibration.
    void process (float* const* data, int numChannels, int numSamples, float dbuAtZeroDbfs);
    int getLatencySamples() const;

private:
    struct Models;
    void processChunk (Models& m, float* const* data, int numChannels, int numSamples, float dbuAtZeroDbfs);
    std::shared_ptr<Models> build (const juce::File& file, double sampleRate, int maxBlock, juce::String& error);

    std::shared_ptr<Models> current;
    juce::SpinLock swapLock;
    juce::File loadedFile;
    double rate = 48000.0;
    int block = 512;
};
