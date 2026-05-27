/*
  ==============================================================================
	AudioFileRenderer.h
	Reads one audio file, pushes it through the PluginChain, and writes
	the result to disk — entirely offline, no audio device needed.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "IProcessingGraph.h"
#include "LinearPluginChain.h"
#include "NodePluginGraph.h"
#include "PluginChain.h"
#include "ParameterAutomation.h"

//==============================================================================
/** Options that control how a single file is rendered. */
struct RenderOptions
{
	enum class OutputFormat { WAV, AIFF, FLAC };

	int          blockSize           = 512;
	int          bitDepth            = 24;       ///< 16, 24, or 32 (float)
	OutputFormat outputFormat        = OutputFormat::WAV;
	double       outputSampleRate    = 0.0;      ///< 0 = keep source sample rate

	// Pre-roll stabilisation
	int          preRollMilliseconds = 100;      ///< silence fed before main audio to warm up plugins (0 = off)

	// Input gain staging
	bool         enableInputGainStaging = true;  ///< measure input RMS and stage to targetInputRmsDb
	float        targetInputRmsDb       = -18.0f; ///< target RMS level before plugin chain

	// Tail detection
	bool         enableTailDetection  = true;    ///< continue past input end until output decays
	float        tailRmsThresholdDb   = -70.0f;  ///< RMS level considered silence
	int          tailHoldMs           = 400;     ///< must stay below threshold this long before stopping
	int          maxTailMs            = 10000;   ///< hard safety cap on tail duration

	double       headroomDb           = -0.1;   ///< peak ceiling applied after render (0 = off)
	String       outputSuffix         = "";     ///< appended before extension
	File         outputDirectory;               ///< if invalid, writes next to source file
};

//==============================================================================
/**
	Renders one audio file through a PluginChain and writes the result.

	All processing is synchronous and occurs on the calling thread
	(use a background thread for batch work – see BatchProcessor).
*/
class AudioFileRenderer
{
public:
	//==========================================================================
	enum class Result { Ok, FileNotFound, UnsupportedFormat, WriteError, PluginError };

	struct Progress
	{
		int64  samplesProcessed = 0;
		int64  totalSamples     = 0;  ///< 0 if unknown
		double percentage() const
		{
			if (totalSamples <= 0) return 0.0;
			return 100.0 * (double) samplesProcessed / (double) totalSamples;
		}
	};

	using ProgressCallback = std::function<void (const Progress&)>;

	//==========================================================================
	AudioFileRenderer() = default;

	/**
		Renders @p sourceFile through a processing graph.

		@param sourceFile        Audio file to read (WAV / AIFF / FLAC etc.)
		@param graph             Processing graph to render through (will be prepared here).
		@param automation        Optional automation controller (may be nullptr).
		@param options           Render options.
		@param progressCallback  Optional progress callback (called from render thread).
		@param shouldAbort       Checked before each block; return true to cancel.
		@param outputFileOut     Receives the path of the written output file.
		@return                  Result code.
	*/
	Result render (const File&                         sourceFile,
				   IProcessingGraph&                    graph,
				   const ParameterAutomationController* automation,
				   NodePluginGraph*                     graphForAutomation,
				   const RenderOptions&                options,
				   ProgressCallback                    progressCallback,
				   std::atomic<bool>&                  shouldAbort,
				   File&                               outputFileOut);

	/** Convenience overload that wraps a PluginChain in a LinearPluginChain adapter. */
	Result render (const File&                        sourceFile,
				   PluginChain&                       chain,
				   const ParameterAutomationController* automation,
				   const RenderOptions&               options,
				   ProgressCallback                   progressCallback,
				   std::atomic<bool>&                 shouldAbort,
				   File&                              outputFileOut);

private:
	File buildOutputFile (const File& source, const RenderOptions& opts) const;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioFileRenderer)
};
