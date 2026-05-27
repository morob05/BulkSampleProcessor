/*
  ==============================================================================
	AudioFileRenderer.cpp
  ==============================================================================
*/

/*
  SAMPLE-RATE ARCHITECTURE
  ========================
  Three distinct sample-rate domains exist during offline rendering:

	SOURCE  RATE  — the sample rate of the input audio file (reader->sampleRate)
	PROCESSING RATE — the rate at which the graph and all DSP runs
					= outputSampleRate if > 0, otherwise = sourceSampleRate
	OUTPUT  RATE  — the rate declared in the output file
					= always equal to the processing rate

  When processingSampleRate != sourceSampleRate, input audio is resampled
  into the processing domain block-by-block using a juce::LagrangeInterpolator
  before being fed to the graph.  All timing quantities (pre-roll, tail limits,
  automation position, silence detection) are expressed in processing-domain
  samples.  The AudioFormatWriter always declares processingSampleRate.

  When the two rates are equal, no resampling is performed.
*/

#include "AudioFileRenderer.h"
#include "LinearPluginChain.h"
#include "NodePluginGraph.h"
#include "WireGainStager.h"
#include "RenderTimeline.h"
#include "../BulkLogger.h"

//==============================================================================
File AudioFileRenderer::buildOutputFile (const File& source, const RenderOptions& opts) const
{
	auto dir = opts.outputDirectory.isDirectory() ? opts.outputDirectory
													   : source.getParentDirectory();

	String stem = source.getFileNameWithoutExtension() + opts.outputSuffix;

	String ext;
	switch (opts.outputFormat)
	{
		case RenderOptions::OutputFormat::AIFF: ext = ".aif"; break;
		default:                                ext = ".wav"; break;
	}

	return dir.getChildFile (stem + ext);
}

//==============================================================================
AudioFileRenderer::Result AudioFileRenderer::render (
	const File&                          sourceFile,
	IProcessingGraph&                    graph,
	const ParameterAutomationController* automation,
	NodePluginGraph*                     graphForAutomation,
	const RenderOptions&                 options,
	ProgressCallback                     progressCallback,
	std::atomic<bool>&                   shouldAbort,
	File&                                outputFileOut)
{
	// ---- Open source file ---------------------------------------------------
	AudioFormatManager formatManager;
	formatManager.registerBasicFormats();

	std::unique_ptr<AudioFormatReader> reader (formatManager.createReaderFor (sourceFile));
	if (reader == nullptr)
	{
		BULK_LOG ("ERROR: Cannot open source file: " + sourceFile.getFullPathName()
				  + (sourceFile.existsAsFile() ? " (unsupported format)" : " (file not found)"));
		return sourceFile.existsAsFile() ? Result::UnsupportedFormat : Result::FileNotFound;
	}

	//--------------------------------------------------------------------------
	// Establish the three sample-rate domains.
	// processingSampleRate drives all DSP, timing, and the output file.
	const double sourceSampleRate     = reader->sampleRate;
	const double processingSampleRate = (options.outputSampleRate > 0.0)
										  ? options.outputSampleRate
										  : sourceSampleRate;
	const bool   needsResampling      = (processingSampleRate != sourceSampleRate);
	const double srRatio              = processingSampleRate / sourceSampleRate;

	const int   numChannels         = (int) jmin ((int) reader->numChannels, 2);
	const int64 sourceTotalSamples  = (int64) reader->lengthInSamples;
	// Processing-domain length: how many output samples the source maps to
	const int64 processingTotalSamples = needsResampling
		? (int64) std::llround ((double) sourceTotalSamples * srRatio)
		: sourceTotalSamples;

	const int    blockSize       = options.blockSize;
	const double fileDurationSec = (double) sourceTotalSamples / sourceSampleRate;

	BULK_LOG ("Rendering: " + sourceFile.getFileName()
			  + " | sourceSR="     + String (sourceSampleRate)
			  + " processingSR="   + String (processingSampleRate)
			  + " ratio="          + String (srRatio, 4)
			  + " ch="             + String (numChannels)
			  + " sourceSamples="  + String (sourceTotalSamples)
			  + " procSamples="    + String (processingTotalSamples)
			  + " (" + String (fileDurationSec, 2) + "s)"
			  + " bitDepth="       + String (options.bitDepth));

	if (needsResampling)
		BULK_LOG ("  SRC enabled: " + String (sourceSampleRate) + " → "
				  + String (processingSampleRate) + " Hz");

	// ---- Prepare graph at the processing sample rate -----------------------
	BULK_LOG ("  prepareToPlay: SR=" + String (processingSampleRate)
			  + " blockSize=" + String (blockSize)
			  + " latency=" + String (graph.getTotalLatencySamples()) + " smp");
	graph.prepareToPlay (processingSampleRate, blockSize);

	// ---- Resampler setup ---------------------------------------------------
	// One LagrangeInterpolator per channel, reset before the render loop.
	// processAdding() speed ratio = src-samples-per-output-sample = 1/srRatio.
	std::vector<juce::LagrangeInterpolator> resamplers ((size_t) numChannels);

	// ---- Pre-roll stabilisation phase --------------------------------------
	// Feed silence through the fully-prepared graph at processingSampleRate.
	// Duration is expressed in processing-domain samples.
	if (options.preRollMilliseconds > 0)
	{
		const int preRollSamples = (int) std::ceil (
			(double) options.preRollMilliseconds * 0.001 * processingSampleRate);

		BULK_LOG ("  Pre-roll: " + String (options.preRollMilliseconds) + " ms = "
				  + String (preRollSamples) + " processing-domain samples");

		AudioBuffer<float> preRollBuf (numChannels, blockSize);
		MidiBuffer         preRollMidi;
		int preRollRemaining = preRollSamples;

		while (preRollRemaining > 0 && ! shouldAbort.load())
		{
			preRollBuf.clear();
			preRollMidi.clear();
			preRollRemaining -= blockSize;
			graph.processBlock (preRollBuf, preRollMidi);
		}

		BULK_LOG ("  Pre-roll complete.");
	}

	// ---- Input gain staging ------------------------------------------------
	// Pass 1: measure full-file RMS in the source domain (before resampling).
	// Gain is applied per-block in the render loop.
	float inputGainLinear = 1.0f;

	if (options.enableInputGainStaging && sourceTotalSamples > 0)
	{
		double sumOfSquares = 0.0;
		int64  samplesCounted = 0;
		AudioBuffer<float> analysisBuf (numChannels, blockSize);
		int64 analysisPos = 0;

		while (analysisPos < sourceTotalSamples)
		{
			analysisBuf.clear();
			int toRead = (int) jmin ((int64) blockSize, sourceTotalSamples - analysisPos);
			reader->read (&analysisBuf, 0, toRead, analysisPos, true, true);
			analysisPos += toRead;

			for (int ch = 0; ch < numChannels; ++ch)
			{
				const float* data = analysisBuf.getReadPointer (ch);
				for (int i = 0; i < toRead; ++i)
					sumOfSquares += (double) data[i] * (double) data[i];
			}
			samplesCounted += toRead;
		}

		const int64 totalSamplesAnalysed = samplesCounted * numChannels;
		if (totalSamplesAnalysed > 0 && sumOfSquares > 0.0)
		{
			const float measuredRmsLinear = (float) std::sqrt (sumOfSquares / (double) totalSamplesAnalysed);
			const float measuredRmsDb     = juce::Decibels::gainToDecibels (measuredRmsLinear);
			const float gainDb            = options.targetInputRmsDb - measuredRmsDb;
			inputGainLinear               = juce::Decibels::decibelsToGain (gainDb);

			// Clipping safety: warn if the gain would push peaks beyond -0.5 dBFS
			float peakLinear = 0.0f;
			for (int ch = 0; ch < analysisBuf.getNumChannels(); ++ch)
				peakLinear = jmax (peakLinear, analysisBuf.getMagnitude (ch, 0, analysisBuf.getNumSamples()));

			const float peakAfterGainDb = juce::Decibels::gainToDecibels (peakLinear * inputGainLinear);
			const float clippingWarnThresholdDb = -0.5f;

			BULK_LOG ("  Input RMS = " + String (measuredRmsDb, 1) + " dBFS"
					  + ", applying " + String (gainDb, 1) + " dB gain"
					  + " to reach " + String (options.targetInputRmsDb, 1) + " dBFS target"
					  + " | est. peak after gain: " + String (peakAfterGainDb, 1) + " dBFS");

			if (peakAfterGainDb > clippingWarnThresholdDb)
				BULK_LOG ("  WARNING: Input gain staging may cause clipping"
						  " (est. peak " + String (peakAfterGainDb, 1) + " dBFS after gain)."
						  " Consider lowering targetInputRmsDb.");
		}
		else
		{
			BULK_LOG ("  Input gain staging: source appears silent, skipping gain.");
		}
	}

	// ---- Build output file path ---------------------------------------------
	auto outputFile = buildOutputFile (sourceFile, options);
	outputFileOut   = outputFile;

	// Wire gain staging is now handled internally by NodePluginGraph via
	// GainStageProcessor nodes injected between connected plugins.
	// Feed pre-measured RMS to any active GainStageProcessors so that
	// RMSNormalize mode uses a fixed, file-level gain rather than block-level.
	if (auto* nodeGraph = dynamic_cast<NodePluginGraph*> (&graph))
	{
		for (auto& conn : nodeGraph->getConnections())
		{
			auto meta = nodeGraph->getWireMetadata (conn);
			if (! meta.gainStaging.isActive()) continue;
			if (meta.gainStaging.mode != GainStagingMode::RMSNormalize) continue;

			// The gain stager sits on a channel-level view, so supply the per-channel RMS.
			// We use the full-file RMS (already computed for input gain staging above).
			// If input gain staging is also active, scale the RMS accordingly.
			if (auto* gs = nodeGraph->getGainStageProcessorForWire (conn))
			{
				// Pre-measure source-domain RMS (resampling does not change RMS significantly
				// enough to warrant a post-resample pass; input gain has already been applied).
				float effectiveRms = (options.enableInputGainStaging && inputGainLinear != 1.0f)
					? [&]() -> float
					  {
						double sumsq = 0.0; int64 cnt = 0;
						AudioBuffer<float> buf2 (numChannels, blockSize);
						int64 pos2 = 0;
						while (pos2 < sourceTotalSamples)
						{
							buf2.clear();
							int toRead2 = (int) jmin ((int64) blockSize, sourceTotalSamples - pos2);
							reader->read (&buf2, 0, toRead2, pos2, true, true);
							pos2 += toRead2;
							for (int ch = 0; ch < numChannels; ++ch)
							{
								const float* d = buf2.getReadPointer (ch);
								for (int i = 0; i < toRead2; ++i)
									sumsq += (double) d[i] * (double) d[i];
							}
							cnt += toRead2;
						}
						const int64 total2 = cnt * (int64) numChannels;
						return (total2 > 0 && sumsq > 0.0)
							? (float) std::sqrt (sumsq / (double) total2) * inputGainLinear
							: 1.0f;
					  }()
					: [&]() -> float
					  {
						double sumsq = 0.0; int64 cnt = 0;
						AudioBuffer<float> buf2 (numChannels, blockSize);
						int64 pos2 = 0;
						while (pos2 < sourceTotalSamples)
						{
							buf2.clear();
							int toRead2 = (int) jmin ((int64) blockSize, sourceTotalSamples - pos2);
							reader->read (&buf2, 0, toRead2, pos2, true, true);
							pos2 += toRead2;
							for (int ch = 0; ch < numChannels; ++ch)
							{
								const float* d = buf2.getReadPointer (ch);
								for (int i = 0; i < toRead2; ++i)
									sumsq += (double) d[i] * (double) d[i];
							}
							cnt += toRead2;
						}
						const int64 total2 = cnt * (int64) numChannels;
						return (total2 > 0 && sumsq > 0.0)
							? (float) std::sqrt (sumsq / (double) total2)
							: 1.0f;
					  }();

				gs->setPreMeasuredRms (effectiveRms);
				BULK_LOG ("  WireGainStager (RMSNormalize): pre-measured RMS supplied to GainStageNode"
						  " wire " + String (conn.sourceNode.uid) + "->" + String (conn.destNode.uid)
						  + " rms=" + String (effectiveRms, 4));
			}
		}
	}

	outputFile.deleteFile();

	AudioFormat* chosenFormat = nullptr;
	WavAudioFormat  wavFmt;
	AiffAudioFormat aifFmt;
	switch (options.outputFormat)
	{
		case RenderOptions::OutputFormat::AIFF: chosenFormat = &aifFmt; break;
		default:                                chosenFormat = &wavFmt; break;
	}

	const int writeBitDepth = options.bitDepth;

	std::unique_ptr<AudioFormatWriter> writer;
	{
		auto out = outputFile.createOutputStream();
		if (out == nullptr)
		{
			BULK_LOG ("ERROR: Cannot create output stream: " + outputFile.getFullPathName());
			graph.releaseResources();
			return Result::WriteError;
		}

		// Writer always declares processingSampleRate — this is the rate of the
		// audio data produced by the graph.  Using sourceSampleRate here was
		// the original bug: it caused a metadata/data mismatch whenever the
		// two rates differed.
		writer.reset (chosenFormat->createWriterFor (
			out.get(),
			processingSampleRate,
			(unsigned int) numChannels,
			writeBitDepth,
			{},
			0));

		if (writer == nullptr)
		{
			BULK_LOG ("ERROR: Cannot create audio writer for: " + outputFile.getFullPathName());
			graph.releaseResources();
			return Result::WriteError;
		}

		out.release(); // writer takes ownership
	}

	// ---- Render loop --------------------------------------------------------
	// All sample counts here are in the PROCESSING domain.
	//
	// Phase 1: ProcessingInput — resample from file → graph → writer
	// Phase 2: ProcessingTail  — silence → graph → writer until decay or cap

	enum class RenderPhase { ProcessingInput, ProcessingTail };

	AudioBuffer<float> buffer (numChannels, blockSize);
	MidiBuffer         midiBuffer;

	// processingDone: number of processing-domain samples fed to the graph so far
	int64       processingDone  = 0;
	// srcReadPos: source-domain integer position for the reader (only used when resampling)
	int64       srcReadPos      = 0;
	RenderPhase phase           = RenderPhase::ProcessingInput;

	// All tail / silence timing in processing-domain samples
	const float tailRmsLinear   = juce::Decibels::decibelsToGain (options.tailRmsThresholdDb);
	const int   tailHoldSamples = (int) std::ceil (options.tailHoldMs  * 0.001 * processingSampleRate);
	const int   maxTailSamples  = (int) std::ceil (options.maxTailMs   * 0.001 * processingSampleRate);
	int         tailSilenceCount = 0;
	int         tailTotalCount   = 0;

	// Latency compensation (processing-domain)
	int latencyRemaining = graph.getTotalLatencySamples();

	// Automation timeline: expressed entirely in processing-domain samples
	const RenderTimeline timeline = RenderTimeline::forOfflineRender (
		processingTotalSamples,
		(int64_t) maxTailSamples,
		TailPolicy::Hold);

	// Reset resamplers before the render loop so each render is deterministic
	for (auto& r : resamplers)
		r.reset();
	srcReadPos = 0;

	while (! shouldAbort.load())
	{
		buffer.clear();
		midiBuffer.clear();

		if (phase == RenderPhase::ProcessingInput)
		{
			// How many processing-domain samples remain in the input phase?
			int64 remaining = processingTotalSamples - processingDone;
			int   toProcess = (int) jmin ((int64) blockSize, remaining);

			if (toProcess > 0)
			{
				if (needsResampling)
				{
					// Read and resample: srcNeeded is the number of source-domain
					// samples required to produce toProcess output samples.
					const int srcNeeded = (int) std::ceil ((double) toProcess / srRatio) + 4;
					AudioBuffer<float> srcBuf (numChannels, srcNeeded);
					srcBuf.clear();

					int toRead = (int) jmin ((int64) srcNeeded, sourceTotalSamples - srcReadPos);
					if (toRead > 0)
						reader->read (&srcBuf, 0, toRead, srcReadPos, true, true);
					srcReadPos += toRead;

					for (int ch = 0; ch < numChannels; ++ch)
					{
						resamplers[(size_t) ch].processAdding (
							1.0 / srRatio,
							srcBuf.getReadPointer (ch),
							buffer.getWritePointer (ch),
							toProcess,
							srcNeeded);
					}
				}
				else
				{
					// No resampling needed — direct read into render buffer
					reader->read (&buffer, 0, toProcess, processingDone, true, true);
				}

				processingDone += toProcess;
			}

			// Input gain staging (applied before graph, source-domain amplitude)
			if (options.enableInputGainStaging && inputGainLinear != 1.0f)
				buffer.applyGain (0, toProcess, inputGainLinear);

			if (processingDone >= processingTotalSamples)
			{
				phase = RenderPhase::ProcessingTail;
				BULK_LOG ("  Input exhausted (" + String (processingDone)
						  + " processing-domain samples) — entering tail phase.");
			}

			// Automation at the processing-domain position of this block's start
			if (automation != nullptr && graphForAutomation != nullptr)
			{
				const int64_t blockStart = jmax ((int64) 0, processingDone - (int64) toProcess);
				automation->applyAtTime (*graphForAutomation, timeline, blockStart);
			}
		}
		else // ProcessingTail
		{
			if (! options.enableTailDetection) break;

			if (tailTotalCount >= maxTailSamples)
			{
				BULK_LOG ("  WARNING: Tail cutoff safety limit reached ("
						  + String (options.maxTailMs) + " ms).");
				break;
			}

			tailTotalCount += blockSize;
			// buffer is already cleared — silence feeds the graph

			// Automation in the tail region: position is past processingTotalSamples
			if (automation != nullptr && graphForAutomation != nullptr)
			{
				const int64_t tailPos = processingTotalSamples + (int64_t)(tailTotalCount - blockSize);
				automation->applyAtTime (*graphForAutomation, timeline, tailPos);
			}
		}

		// Wire gain staging is internal to the graph (GainStageProcessor nodes)
		graph.processBlock (buffer, midiBuffer);

		// Latency compensation: discard initial output samples
		int writeOffset    = 0;
		int samplesToWrite = blockSize;
		if (latencyRemaining > 0)
		{
			int skip         = jmin (latencyRemaining, blockSize);
			writeOffset     += skip;
			samplesToWrite  -= skip;
			latencyRemaining -= skip;
		}

		if (samplesToWrite > 0)
		{
			if (! writer->writeFromAudioSampleBuffer (buffer, writeOffset, samplesToWrite))
			{
				BULK_LOG ("ERROR: writeFromAudioSampleBuffer failed at processing sample "
						  + String (processingDone) + " / " + String (processingTotalSamples));
				graph.releaseResources();
				return Result::WriteError;
			}
		}

		// Tail silence detection
		if (phase == RenderPhase::ProcessingTail && options.enableTailDetection)
		{
			float rms = 0.0f;
			for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
				rms = jmax (rms, buffer.getRMSLevel (ch, 0, blockSize));

			if (rms < tailRmsLinear)
				tailSilenceCount += blockSize;
			else
				tailSilenceCount = 0;

			if (tailSilenceCount >= tailHoldSamples)
			{
				BULK_LOG ("  Tail decayed below " + String (options.tailRmsThresholdDb)
						  + " dBFS — stopping after "
						  + String ((int) std::round ((double) tailTotalCount
									/ processingSampleRate * 1000.0))
						  + " ms of tail.");
				break;
			}
		}

		// Progress callback (input phase only)
		if (progressCallback && phase == RenderPhase::ProcessingInput)
		{
			Progress prog;
			prog.samplesProcessed = processingDone;
			prog.totalSamples     = processingTotalSamples;
			progressCallback (prog);
		}
	}

	graph.releaseResources();

	if (shouldAbort.load())
	{
		outputFile.deleteFile();
		BULK_LOG ("  Aborted: " + sourceFile.getFileName());
		return Result::Ok;
	}

	BULK_LOG ("  Done: " + outputFile.getFullPathName());
	return Result::Ok;
}

//==============================================================================
AudioFileRenderer::Result AudioFileRenderer::render (
	const File&                          sourceFile,
	PluginChain&                         chain,
	const ParameterAutomationController* automation,
	const RenderOptions&                 options,
	ProgressCallback                     progressCallback,
	std::atomic<bool>&                   shouldAbort,
	File&                                outputFileOut)
{
	LinearPluginChain adapter (chain);
	return render (sourceFile, adapter, automation, nullptr,
				   options, progressCallback, shouldAbort, outputFileOut);
}
