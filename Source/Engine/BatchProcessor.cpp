/*
  ==============================================================================
	BatchProcessor.cpp
  ==============================================================================
*/

#include "BatchProcessor.h"
#include "../BulkLogger.h"

//==============================================================================
BatchProcessor::BatchProcessor()
	: Thread ("BatchProcessorThread")
{
}

BatchProcessor::~BatchProcessor()
{
	cancel();
}

//==============================================================================
void BatchProcessor::addFile (const File& f)
{
	ScopedLock sl (lock);
	BatchItem item;
	item.sourceFile = f;
	items.push_back (std::move (item));
}

void BatchProcessor::addFiles (const Array<File>& files)
{
	for (auto& f : files)
		addFile (f);
}

void BatchProcessor::removeItem (int index)
{
	ScopedLock sl (lock);
	if (index >= 0 && index < (int) items.size())
		items.erase (items.begin() + index);
}

void BatchProcessor::clearAll()
{
	ScopedLock sl (lock);
	items.clear();
}

void BatchProcessor::moveItem (int fromIndex, int toIndex)
{
	ScopedLock sl (lock);
	if (fromIndex == toIndex) return;
	if (fromIndex < 0 || fromIndex >= (int) items.size()) return;
	if (toIndex   < 0 || toIndex   >= (int) items.size()) return;

	auto item = std::move (items[(size_t) fromIndex]);
	items.erase  (items.begin() + fromIndex);
	items.insert (items.begin() + toIndex, std::move (item));
}

int BatchProcessor::getNumItems() const
{
	ScopedLock sl (lock);
	return (int) items.size();
}

const BatchItem& BatchProcessor::getItem (int index) const
{
	ScopedLock sl (lock);
	return items[(size_t) index];
}

BatchItem& BatchProcessor::getItem (int index)
{
	ScopedLock sl (lock);
	return items[(size_t) index];
}

void BatchProcessor::addDirectory (const File& directory, bool recursive)
{
	if (! directory.isDirectory()) return;

	auto  flags = recursive
				 ? File::findFiles | File::ignoreHiddenFiles
				 : File::findFiles | File::ignoreHiddenFiles;

	Array<File> found;
	directory.findChildFiles (found, File::findFiles, recursive,
							  "*.wav;*.aif;*.aiff;*.flac;*.ogg");

	addFiles (found);
}

//==============================================================================
std::pair<int, int> BatchProcessor::getProgress() const
{
	ScopedLock sl (lock);
	int done  = 0;
	int total = (int) items.size();

	for (auto& item : items)
		if (item.status == BatchItemStatus::Done || item.status == BatchItemStatus::Failed
			|| item.status == BatchItemStatus::Skipped)
			++done;

	return { done, total };
}

//==============================================================================
void BatchProcessor::start (IProcessingGraph&                   graph,
							 NodePluginGraph*                    graphForAutomation,
							 const ParameterAutomationController* automation,
							 const RenderOptions&                 options)
{
	if (isThreadRunning()) return;

	shouldAbort.store (false);
	logicallyRunning.store (true);
	activeGraph          = &graph;
	activeGraphForAuto   = graphForAutomation;
	activeChain          = nullptr;
	activeAutomation     = automation;
	activeOptions        = options;

	{
		ScopedLock sl (lock);
		for (auto& item : items)
			if (item.status != BatchItemStatus::Done)
				item.status = BatchItemStatus::Pending;
	}

	startThread (Thread::Priority::normal);
}

void BatchProcessor::start (PluginChain&                        chain,
							 const ParameterAutomationController* automation,
							 const RenderOptions&                 options)
{
	if (isThreadRunning()) return;

	shouldAbort.store (false);
	logicallyRunning.store (true);
	activeGraph          = nullptr;
	activeGraphForAuto   = nullptr;
	activeChain          = &chain;
	activeAutomation     = automation;
	activeOptions        = options;

	// Reset pending items
	{
		ScopedLock sl (lock);
		for (auto& item : items)
			if (item.status != BatchItemStatus::Done)
				item.status = BatchItemStatus::Pending;
	}

	startThread (Thread::Priority::normal);
}

void BatchProcessor::cancel()
{
	shouldAbort.store (true);
	stopThread (10000);
}

//==============================================================================
void BatchProcessor::run()
{
	BULK_LOG ("BatchProcessor: run() started — " + String (items.size()) + " item(s) in queue");
	bool cancelled = false;

	for (int i = 0; ; ++i)
	{
		if (shouldAbort.load()) { cancelled = true; break; }

		// Get next pending item index
		int pendingIndex = -1;
		{
			ScopedLock sl (lock);
			for (int j = 0; j < (int) items.size(); ++j)
			{
				if (items[(size_t) j].status == BatchItemStatus::Pending)
				{
					pendingIndex = j;
					break;
				}
			}
		}

		if (pendingIndex == -1) break; // all done

		// Mark as processing
		{
			ScopedLock sl (lock);
			items[(size_t) pendingIndex].status = BatchItemStatus::Processing;
			BULK_LOG ("BatchProcessor: processing [" + String (pendingIndex) + "] "
					  + items[(size_t) pendingIndex].sourceFile.getFileName());
		}
		notifyProgress();

		// Render this file
		AudioFileRenderer renderer;
		File outputFile;

		// Reset plugin state between files so reverb tails / buffers don't bleed.
		if (activeGraph != nullptr)
			activeGraph->reset();
		else if (activeChain != nullptr)
			activeChain->reset();

		AudioFileRenderer::Result result;

		if (activeGraph != nullptr)
		{
			result = renderer.render (
				[&] { ScopedLock sl (lock); return items[(size_t) pendingIndex].sourceFile; }(),
				*activeGraph,
				activeAutomation,
				activeGraphForAuto,
				activeOptions,
				nullptr,
				shouldAbort,
				outputFile);
		}
		else
		{
			jassert (activeChain != nullptr);
			result = renderer.render (
				[&] { ScopedLock sl (lock); return items[(size_t) pendingIndex].sourceFile; }(),
				*activeChain,
				activeAutomation,
				activeOptions,
				nullptr,
				shouldAbort,
				outputFile);
		}

		// Update status
		{
			ScopedLock sl (lock);
			auto& item = items[(size_t) pendingIndex];
			item.outputFile = outputFile;

			if (shouldAbort.load())
			{
				item.status = BatchItemStatus::Skipped;
				cancelled = true;
			}
			else if (result == AudioFileRenderer::Result::Ok)
			{
				item.status = BatchItemStatus::Done;
			}
			else
			{
				item.status = BatchItemStatus::Failed;
				switch (result)
				{
					case AudioFileRenderer::Result::FileNotFound:
						item.errorMessage = "File not found";           break;
					case AudioFileRenderer::Result::UnsupportedFormat:
						item.errorMessage = "Unsupported audio format"; break;
					case AudioFileRenderer::Result::WriteError:
						item.errorMessage = "Failed to write output";   break;
					case AudioFileRenderer::Result::PluginError:
						item.errorMessage = "Plugin error";             break;
					default:
						item.errorMessage = "Unknown error";            break;
				}
				BULK_LOG ("BatchProcessor: FAILED [" + String (pendingIndex) + "] "
						  + item.sourceFile.getFileName() + " — " + item.errorMessage);
			}
		}

		notifyProgress();

		if (cancelled) break;
	}

	notifyFinished (cancelled);
	BULK_LOG ("BatchProcessor: run() finished — cancelled=" + String (cancelled ? "yes" : "no"));
}

//==============================================================================
void BatchProcessor::notifyProgress()
{
	MessageManager::callAsync ([this] { listeners.call ([] (Listener& l) { l.batchProgressChanged(); }); });
}

void BatchProcessor::notifyFinished (bool cancelled)
{
	logicallyRunning.store (false);
	MessageManager::callAsync ([this, cancelled]
	{
		listeners.call ([cancelled] (Listener& l) { l.batchFinished (cancelled); });
	});
}
