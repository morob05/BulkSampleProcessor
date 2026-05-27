#pragma once

#include <JuceHeader.h>
#include "IProcessingGraph.h"
#include "PluginChain.h"
#include "LinearPluginChain.h"
#include "ProcessingSession.h"
#include "AudioFileRenderer.h"    // for RenderOptions
#include "ParameterAutomation.h"
#include "../BulkLogger.h"

/*
  PREVIEW PLAYBACK ARCHITECTURE
  ==============================
  Preview is a real-time version of AudioFileRenderer.  The two paths differ
  only by wall-clock timing and output destination (speaker vs file).  DSP
  behaviour is identical.

  State machine:

      Stopped
         │  setPreviewFile()
         ▼
      PlayingInput  ─── EOF detected ──► DrainingTail
         │                                     │
         │  stopPreview()              stopPreview() or
         │  or explicit stop          silence threshold or
         ▼                              maxTail exceeded
      Stopped ◄────────────────────────────────┘

  Transport / Graph separation:
  - AudioTransportSource is the finite input provider only.
  - ProcessingSession (wrapping IProcessingGraph) owns DSP continuity.
  - When the transport reaches EOF, the graph continues processing silence
    until tails decay — exactly mirroring the offline tail loop.

  Tail detection uses the same RenderOptions fields as AudioFileRenderer:
    tailRmsThresholdDb, tailHoldMs, maxTailMs, enableTailDetection.
*/

class ChainAudioSource final : public AudioSource
{
public:
    //==========================================================================
    /** Use any IProcessingGraph implementation (non-owning). */
    explicit ChainAudioSource (IProcessingGraph& graphToUse)
        : graph (graphToUse) {}

    /** Convenience constructor that wraps a PluginChain via a LinearPluginChain adapter.
        The adapter is owned by this source. */
    explicit ChainAudioSource (PluginChain& chainToUse)
        : ownedAdapter (std::make_unique<LinearPluginChain> (chainToUse))
        , graph (*ownedAdapter) {}

    //==========================================================================
    /** Supply the render options and automation context so that preview uses the
        same DSP pipeline as offline rendering.  Call this from the message thread
        before startPreview.  Safe to update between previews.

        @param opts        Render options (pre-roll, input gain staging, tail, etc.)
        @param automation  Optional automation controller (may be null).
        @param graphForAuto  NodePluginGraph* used by the graph automation overload
                             (may be null when graph is not a NodePluginGraph).
    */
    void setRenderContext (const RenderOptions&                 opts,
                           const ParameterAutomationController* automation,
                           NodePluginGraph*                     graphForAuto)
    {
        const juce::ScopedLock sl (previewLock);
        renderOptions_ = opts;
        automation_    = automation;
        graphForAuto_  = graphForAuto;
    }

    //==========================================================================
    /** Start previewing an audio file through the graph.
        Safe to call from the message thread while audio is running. */
    void setPreviewFile (const juce::File& file, juce::AudioFormatManager& formats)
    {
        auto* reader = formats.createReaderFor (file);
        if (reader == nullptr) return;

        const int64_t fileSamples    = (int64_t) reader->lengthInSamples;
        const int     fileChannels   = (int) juce::jmin ((int) reader->numChannels, 2);

        // ---- Pre-measure input RMS for gain staging -------------------------
        // Same two-pass approach as AudioFileRenderer.
        float inputGainLinear = 1.0f;
        if (renderOptions_.enableInputGainStaging && fileSamples > 0)
        {
            const int blockSz = isPrepared ? preparedBlockSize : 512;
            double sumSq = 0.0;
            int64  counted = 0;
            AudioBuffer<float> analysisBuf (fileChannels, blockSz);
            int64 apos = 0;
            while (apos < fileSamples)
            {
                analysisBuf.clear();
                int toRead = (int) juce::jmin ((int64) blockSz, fileSamples - apos);
                reader->read (&analysisBuf, 0, toRead, apos, true, true);
                apos += toRead;
                for (int ch = 0; ch < fileChannels; ++ch)
                {
                    const float* d = analysisBuf.getReadPointer (ch);
                    for (int i = 0; i < toRead; ++i)
                        sumSq += (double) d[i] * (double) d[i];
                }
                counted += toRead;
            }
            const int64_t total = counted * (int64_t) fileChannels;
            if (total > 0 && sumSq > 0.0)
            {
                float rms   = (float) std::sqrt (sumSq / (double) total);
                float rmsDb = juce::Decibels::gainToDecibels (rms);
                float gainDb = renderOptions_.targetInputRmsDb - rmsDb;
                inputGainLinear = juce::Decibels::decibelsToGain (gainDb);
                BULK_LOG ("Preview: input RMS=" + juce::String (rmsDb, 1)
                          + " dBFS, applying " + juce::String (gainDb, 1) + " dB");
            }
        }

        // ---- Build transport ------------------------------------------------
        auto newReaderSource = std::make_unique<AudioFormatReaderSource> (reader, true);
        auto newTransport    = std::make_unique<AudioTransportSource>();
        newTransport->setSource (newReaderSource.get(), 0, nullptr,
                                 reader->sampleRate, reader->numChannels);

        // ---- Pre-roll samples (in device/processing domain) -----------------
        int preRollSamples = 0;
        if (renderOptions_.preRollMilliseconds > 0 && isPrepared)
            preRollSamples = (int) std::ceil (
                renderOptions_.preRollMilliseconds * 0.001 * preparedSampleRate);

        // ---- Build ProcessingSession ----------------------------------------
        auto newSession = std::make_unique<ProcessingSession>();
        if (isPrepared)
        {
            newSession->prepare (graph, automation_, graphForAuto_,
                                 renderOptions_,
                                 preparedSampleRate, preparedBlockSize,
                                 fileChannels, fileSamples,
                                 preRollSamples, inputGainLinear);
            graph.reset();
        }

        if (isPrepared)
            newTransport->prepareToPlay (preparedBlockSize, preparedSampleRate);

        newTransport->start();

        // ---- Swap state atomically ------------------------------------------
        const juce::ScopedLock sl (previewLock);
        previewReaderSource = std::move (newReaderSource);
        previewTransport    = std::move (newTransport);
        previewSession      = std::move (newSession);
        previewState_       = PreviewState::PlayingInput;
        tailSilentSamples_  = 0;
        totalTailSamples_   = 0;

        BULK_LOG ("Preview: started [" + file.getFileName()
                  + "] fileSamples=" + juce::String (fileSamples)
                  + " preRoll=" + juce::String (preRollSamples)
                  + " tailDetect=" + juce::String ((int) renderOptions_.enableTailDetection));
    }

    /** Stop and discard any active preview immediately. */
    void stopPreview()
    {
        const juce::ScopedLock sl (previewLock);
        stopPreviewInternal();
    }

    /** Returns true if a preview is active (either playing input or draining tail). */
    bool isPreviewPlaying() const
    {
        const juce::ScopedLock sl (previewLock);
        return previewState_ != PreviewState::Stopped;
    }

    /** Returns true specifically during the tail drain phase. */
    bool isInTailDrain() const
    {
        const juce::ScopedLock sl (previewLock);
        return previewState_ == PreviewState::DrainingTail;
    }

    //==========================================================================
    void prepareToPlay (int samplesPerBlockExpected, double sampleRate) override
    {
        graph.prepareToPlay (sampleRate, samplesPerBlockExpected);
        midi.clear();

        preparedBlockSize  = samplesPerBlockExpected;
        preparedSampleRate = sampleRate;
        isPrepared         = true;

        const juce::ScopedLock sl (previewLock);
        if (previewTransport != nullptr)
            previewTransport->prepareToPlay (samplesPerBlockExpected, sampleRate);
    }

    void releaseResources() override
    {
        isPrepared = false;
        graph.releaseResources();

        const juce::ScopedLock sl (previewLock);
        if (previewTransport != nullptr)
            previewTransport->releaseResources();
    }

    //==========================================================================
    void getNextAudioBlock (const AudioSourceChannelInfo& info) override
    {
        info.clearActiveBufferRegion();

        AudioBuffer<float> block (info.buffer->getArrayOfWritePointers(),
                                  info.buffer->getNumChannels(),
                                  info.startSample,
                                  info.numSamples);
        midi.clear();

        const juce::ScopedLock sl (previewLock);

        if (previewState_ == PreviewState::Stopped || previewSession == nullptr)
        {
            // No active preview — run the graph on silence for live monitoring
            graph.processBlock (block, midi);
            return;
        }

        if (previewState_ == PreviewState::PlayingInput)
        {
            // Pull audio from the transport into the buffer.
            // The buffer already has info.startSample applied, but
            // AudioTransportSource needs the full AudioSourceChannelInfo:
            previewTransport->getNextAudioBlock (info);

            // Detect EOF: transport stopped itself at end-of-file.
            if (! previewTransport->isPlaying())
            {
                // Transport finished — transition to tail drain.
                // Do NOT clear the buffer: the last block of real audio
                // that the transport just filled should still go through
                // the session (input gain + automation + graph).
                previewTransport    = nullptr;
                previewReaderSource = nullptr;

                if (renderOptions_.enableTailDetection)
                {
                    previewState_      = PreviewState::DrainingTail;
                    tailSilentSamples_ = 0;
                    totalTailSamples_  = 0;
                    BULK_LOG ("Preview: EOF — entering tail drain phase.");
                }
                else
                {
                    // Tail detection disabled: process this final block then stop.
                    previewSession->processBlock (block, midi, info.numSamples);
                    stopPreviewInternal();
                    return;
                }
                // Fall through: process this last transport block through the session
                // before beginning the silence-only drain.
            }

            // ProcessingSession applies input gain + automation + graph.
            previewSession->processBlock (block, midi, info.numSamples);
        }
        else if (previewState_ == PreviewState::DrainingTail)
        {
            // Feed silence into the session so the graph can drain its tails.
            block.clear();
            previewSession->processBlock (block, midi, info.numSamples);

            totalTailSamples_ += info.numSamples;

            // ---- Silence / cap detection ------------------------------------
            const double sr = preparedSampleRate;
            const auto&  opts = renderOptions_;

            const int maxTailSamples  = (int) std::ceil (opts.maxTailMs  * 0.001 * sr);
            const int tailHoldSamples = (int) std::ceil (opts.tailHoldMs * 0.001 * sr);
            const float threshold     = juce::Decibels::decibelsToGain (opts.tailRmsThresholdDb);

            // Safety cap
            if (totalTailSamples_ >= maxTailSamples)
            {
                BULK_LOG ("Preview: tail cap reached ("
                          + juce::String (opts.maxTailMs) + " ms) — stopping.");
                stopPreviewInternal();
                return;
            }

            // Per-block RMS on the graph output (block was cleared before session,
            // session wrote graph output back into block via processBlock)
            float rms = 0.0f;
            for (int ch = 0; ch < block.getNumChannels(); ++ch)
                rms = juce::jmax (rms, block.getRMSLevel (ch, 0, info.numSamples));

            if (rms < threshold)
                tailSilentSamples_ += info.numSamples;
            else
                tailSilentSamples_ = 0;

            if (tailSilentSamples_ >= tailHoldSamples)
            {
                BULK_LOG ("Preview: tail decayed below "
                          + juce::String (opts.tailRmsThresholdDb, 1) + " dBFS for "
                          + juce::String (opts.tailHoldMs) + " ms — stopping.");
                stopPreviewInternal();
            }
        }
    }

private:
    //==========================================================================
    enum class PreviewState { Stopped, PlayingInput, DrainingTail };

    /** Must be called under previewLock. */
    void stopPreviewInternal()
    {
        if (previewTransport != nullptr)
            previewTransport->stop();
        previewTransport    = nullptr;
        previewReaderSource = nullptr;
        previewSession      = nullptr;
        previewState_       = PreviewState::Stopped;
        tailSilentSamples_  = 0;
        totalTailSamples_   = 0;
    }

    //==========================================================================
    std::unique_ptr<LinearPluginChain> ownedAdapter;
    IProcessingGraph&                  graph;
    MidiBuffer                         midi;

    // Render context (set from message thread; read under previewLock on audio thread)
    RenderOptions                        renderOptions_;
    const ParameterAutomationController* automation_   = nullptr;
    NodePluginGraph*                     graphForAuto_ = nullptr;

    // Preview state machine (all members guarded by previewLock)
    mutable juce::CriticalSection            previewLock;
    std::unique_ptr<AudioFormatReaderSource> previewReaderSource;
    std::unique_ptr<AudioTransportSource>    previewTransport;
    std::unique_ptr<ProcessingSession>       previewSession;
    PreviewState                             previewState_      = PreviewState::Stopped;
    int                                      tailSilentSamples_ = 0;
    int                                      totalTailSamples_  = 0;

    // Audio device state (written on message thread, read on audio thread)
    int    preparedBlockSize  = 512;
    double preparedSampleRate = 44100.0;
    bool   isPrepared         = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChainAudioSource)
};
