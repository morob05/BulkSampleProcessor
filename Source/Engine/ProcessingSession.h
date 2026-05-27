/*
  ==============================================================================
ProcessingSession.h

Shared per-block DSP processing state used by BOTH the offline renderer
(AudioFileRenderer) and the real-time preview path (ChainAudioSource).

Wire gain staging is handled internally by NodePluginGraph via
GainStageProcessor nodes injected between connected plugins.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "IProcessingGraph.h"
#include "NodePluginGraph.h"
#include "RenderTimeline.h"
#include "ParameterAutomation.h"
#include "AudioFileRenderer.h"
#include "../BulkLogger.h"

//==============================================================================
class ProcessingSession
{
public:
ProcessingSession() = default;

void prepare (IProcessingGraph&                    graphToUse,
  const ParameterAutomationController* automationToUse,
  NodePluginGraph*                     graphForAutomation,
  const RenderOptions&                 opts,
  double                               sampleRate,
  int                                  blockSize,
  int                                  numChannels,
  int64_t                              totalInputSamples,
  int                                  preRollSamples,
  float                                inputGainLinear)
{
graph_               = &graphToUse;
automation_          = automationToUse;
graphForAuto_        = graphForAutomation;
options_             = opts;
sampleRate_          = sampleRate;
blockSize_           = blockSize;
numChannels_         = numChannels;
inputSamples_        = totalInputSamples;
inputGainLinear_     = inputGainLinear;
preRollRemaining_    = preRollSamples;
samplePosition_      = 0;

// ProcessingSession is used exclusively by the real-time preview path.
// forPreview() sets totalSamples = INT64_MAX so that the tail region is
// open-ended: t > 1.0 evaluates correctly for any tail duration, and
// TailPolicy::Extend works without a fixed cap.
timeline_ = RenderTimeline::forPreview (
    juce::jmax ((int64_t) 1, totalInputSamples),
    TailPolicy::Hold);
}

void reset()
{
samplePosition_   = 0;
preRollRemaining_ = 0;
if (graph_ != nullptr)
graph_->reset();
}

bool processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi,
   int numSamples)
{
if (graph_ == nullptr) return false;

if (preRollRemaining_ > 0)
{
buffer.clear();
midi.clear();
graph_->processBlock (buffer, midi);
preRollRemaining_ -= numSamples;
return false;
}

if (options_.enableInputGainStaging && inputGainLinear_ != 1.0f)
buffer.applyGain (0, numSamples, inputGainLinear_);

applyAutomation (samplePosition_);

// Wire gain staging is first-class inside the graph (GainStageProcessor nodes)
graph_->processBlock (buffer, midi);

samplePosition_ += numSamples;
return true;
}

int64_t getSamplePosition()        const noexcept { return samplePosition_; }
bool    isInPreRoll()              const noexcept { return preRollRemaining_ > 0; }
const RenderTimeline& getTimeline() const noexcept { return timeline_; }
int64_t getInputSamples()          const noexcept { return inputSamples_; }
double  getSampleRate()            const noexcept { return sampleRate_; }
const RenderOptions& getOptions()  const noexcept { return options_; }

private:
void applyAutomation (int64_t samplePos)
{
if (automation_ == nullptr) return;
if (graphForAuto_ != nullptr)
automation_->applyAtTime (*graphForAuto_, timeline_, samplePos);
}

IProcessingGraph*                    graph_            = nullptr;
const ParameterAutomationController* automation_       = nullptr;
NodePluginGraph*                     graphForAuto_     = nullptr;
RenderOptions                        options_;
RenderTimeline                       timeline_;
double                               sampleRate_       = 44100.0;
int                                  blockSize_        = 512;
int                                  numChannels_      = 2;
int64_t                              inputSamples_     = 0;
float                                inputGainLinear_  = 1.0f;
int                                  preRollRemaining_ = 0;
int64_t                              samplePosition_   = 0;

JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ProcessingSession)
};
