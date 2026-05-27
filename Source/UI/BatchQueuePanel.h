/*
  ==============================================================================
	BatchQueuePanel.h
	Right panel: the list of files waiting to be processed, a progress bar,
	and render controls.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "../Engine/BatchProcessor.h"
#include "../Engine/NodePluginGraph.h"
#include "../Engine/ParameterAutomation.h"

class BatchQueuePanel : public Component,
						public BatchProcessor::Listener,
						public FileDragAndDropTarget,
						private ListBoxModel
{
public:
	//==========================================================================
	BatchQueuePanel (BatchProcessor& processor,
					 NodePluginGraph& graph,
					 ParameterAutomationController& automation);
	~BatchQueuePanel() override;

	//==========================================================================
	void resized() override;
	void paint   (Graphics& g) override;

	// FileDragAndDropTarget
	bool isInterestedInFileDrag (const StringArray& files) override;
	void filesDropped (const StringArray& files, int x, int y) override;
	void fileDragEnter (const StringArray& files, int x, int y) override;
	void fileDragExit  (const StringArray& files) override;

	// BatchProcessor::Listener
	void batchProgressChanged() override;
	void batchFinished (bool wasCancelled) override;

	//==========================================================================
	/** Called on the message thread just before the batch thread is started.
		Use this to stop the live audio callback so it no longer shares the chain. */
	std::function<void()> onAboutToRender;

	/** Called on the message thread after the batch thread has finished (or been cancelled).
		Use this to restart the live audio callback. */
	std::function<void()> onRenderComplete;

	/** Called when the user right-clicks a queue item and chooses Preview. */
	std::function<void (juce::File)> onPreviewFile;

	/** Called when the user chooses to stop the preview. */
	std::function<void()> onStopPreview;

private:
	//==========================================================================
	int  getNumRows() override;
	void paintListBoxItem (int row, Graphics& g, int w, int h, bool selected) override;
	Component* refreshComponentForRow (int row, bool selected, Component* existing) override;
	void listBoxItemClicked (int row, const juce::MouseEvent&) override;

	//==========================================================================
	void addFilesClicked();
	void addFolderClicked();
	void removeSelectedClicked();
	void clearAllClicked();
	void startRenderClicked();
	void cancelRenderClicked();
	void chooseOutputDirClicked();

	void updateButtons();
	String statusString (BatchItemStatus s) const;

	//==========================================================================
	BatchProcessor&               processor;
	NodePluginGraph&              nodeGraph;
	ParameterAutomationController& automation;

	RenderOptions renderOptions;

	ListBox   fileList { "Queue", this };

	TextButton addFilesBtn   { "Add Files..." };
	TextButton addFolderBtn  { "Add Folder..." };
	TextButton removeBtn     { "Remove" };
	TextButton clearBtn      { "Clear All" };

	TextButton startBtn      { ">> Render" };
	TextButton cancelBtn     { "[] Cancel" };

	TextButton outputDirBtn  { "Output Dir..." };
	Label      outputDirLabel;

	ProgressBar progressBar;
	double      progressValue = 0.0;
	bool        isDragOver    = false;

	Label statusLabel;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BatchQueuePanel)
};
