/*
  ==============================================================================
	BatchProcessor.h
	Queues a list of audio files and renders them one-by-one through the
	shared PluginChain on a background thread.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "IProcessingGraph.h"
#include "NodePluginGraph.h"
#include "PluginChain.h"
#include "ParameterAutomation.h"
#include "AudioFileRenderer.h"

//==============================================================================
/** State of one item in the batch queue. */
enum class BatchItemStatus
{
	Pending,
	Processing,
	Done,
	Failed,
	Skipped
};

//==============================================================================
struct BatchItem
{
	File            sourceFile;
	BatchItemStatus status      = BatchItemStatus::Pending;
	String          errorMessage;
	File            outputFile;
};

//==============================================================================
/**
	Manages an ordered queue of audio files and processes them sequentially
	through a shared PluginChain on a background thread.

	Listeners are notified (on the message thread) as items change state.
*/
class BatchProcessor : private Thread
{
public:
	//==========================================================================
	struct Listener
	{
		virtual ~Listener() = default;
		/** Called when any item's status changes, or the queue finishes. */
		virtual void batchProgressChanged() = 0;
		/** Called when the whole batch has finished (or been cancelled). */
		virtual void batchFinished (bool wasCancelled) = 0;
	};

	//==========================================================================
	BatchProcessor();
	~BatchProcessor() override;

	//==========================================================================
	// Queue management (call on the message thread, not while running)

	void addFile    (const File& f);
	void addFiles   (const Array<File>& files);
	void removeItem (int index);
	void clearAll();
	void moveItem   (int fromIndex, int toIndex);

	int                   getNumItems() const;
	const BatchItem&      getItem (int index) const;
	BatchItem&            getItem (int index);

	/** Scan a directory and add all WAV/AIFF files in it (non-recursive). */
	void addDirectory (const File& directory, bool recursive = false);

	//==========================================================================
	// Render control

	/** Start processing through a generic IProcessingGraph.
		@p graph must stay valid until batchFinished() fires. */
	void start (IProcessingGraph&                   graph,
				NodePluginGraph*                    graphForAutomation,
				const ParameterAutomationController* automation,
				const RenderOptions&                options);

	/** Convenience overload that wraps a PluginChain. */
	void start (PluginChain&                        chain,
				const ParameterAutomationController* automation,
				const RenderOptions&                options);

	/** Request cancellation. Blocks until the current file finishes. */
	void cancel();

	bool isRunning() const { return logicallyRunning.load(); }

	//==========================================================================
	void addListener    (Listener* l) { listeners.add (l); }
	void removeListener (Listener* l) { listeners.remove (l); }

	//==========================================================================
	/** Returns (doneCount, totalCount). */
	std::pair<int, int> getProgress() const;

private:
	//==========================================================================
	void run() override;

	mutable CriticalSection  lock;
	std::vector<BatchItem>   items;
	std::atomic<bool>        shouldAbort      { false };
	std::atomic<bool>        logicallyRunning { false };

	// These are set by start() and used by run()
	IProcessingGraph*                    activeGraph          = nullptr;
	NodePluginGraph*                     activeGraphForAuto   = nullptr; // for automation application
	PluginChain*                         activeChain          = nullptr; // legacy overload only
	const ParameterAutomationController* activeAutomation     = nullptr;
	RenderOptions                        activeOptions;

	ListenerList<Listener> listeners;

	void notifyProgress();
	void notifyFinished (bool cancelled);

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BatchProcessor)
};
