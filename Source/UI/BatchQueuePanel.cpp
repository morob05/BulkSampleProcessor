/*
  ==============================================================================
	BatchQueuePanel.cpp
  ==============================================================================
*/

#include "BatchQueuePanel.h"
#include "RenderOptionsDialog.h"
#include "../Engine/NodePluginGraph.h"
#include "../BulkLogger.h"

//==============================================================================
BatchQueuePanel::BatchQueuePanel (BatchProcessor&               proc,
								  NodePluginGraph&              ng,
								  ParameterAutomationController& auto_)
	: processor (proc), nodeGraph (ng), automation (auto_), progressBar (progressValue)
{
	processor.addListener (this);

	addAndMakeVisible (fileList);
	fileList.setMultipleSelectionEnabled (true);
	fileList.setRowHeight (24);

	addAndMakeVisible (addFilesBtn);
	addFilesBtn.onClick = [this] { addFilesClicked(); };

	addAndMakeVisible (addFolderBtn);
	addFolderBtn.onClick = [this] { addFolderClicked(); };

	addAndMakeVisible (removeBtn);
	removeBtn.onClick = [this] { removeSelectedClicked(); };

	addAndMakeVisible (clearBtn);
	clearBtn.onClick = [this] { clearAllClicked(); };

	addAndMakeVisible (startBtn);
	startBtn.onClick = [this] { startRenderClicked(); };

	addAndMakeVisible (cancelBtn);
	cancelBtn.onClick = [this] { cancelRenderClicked(); };

	addAndMakeVisible (outputDirBtn);
	outputDirBtn.onClick = [this] { chooseOutputDirClicked(); };

	addAndMakeVisible (outputDirLabel);
	outputDirLabel.setText ("C:\\ProcessedAudioSamples", dontSendNotification);
	outputDirLabel.setJustificationType (Justification::centredLeft);
	outputDirLabel.setFont (Font (12.0f));

	addAndMakeVisible (progressBar);
	addAndMakeVisible (statusLabel);
	statusLabel.setJustificationType (Justification::centredLeft);
	statusLabel.setFont (Font (12.0f));

	updateButtons();
}

BatchQueuePanel::~BatchQueuePanel()
{
	processor.removeListener (this);
}

//==============================================================================
void BatchQueuePanel::resized()
{
	auto area = getLocalBounds().reduced (4);

	// Output dir row
	auto dirRow = area.removeFromTop (28).reduced (0, 2);
	outputDirBtn.setBounds (dirRow.removeFromLeft (120));
	dirRow.removeFromLeft (4);
	outputDirLabel.setBounds (dirRow);

	// Queue control buttons
	auto topBtns = area.removeFromTop (30).reduced (0, 2);
	int btnW = topBtns.getWidth() / 4;
	addFilesBtn.setBounds (topBtns.removeFromLeft (btnW));
	addFolderBtn.setBounds (topBtns.removeFromLeft (btnW));
	removeBtn   .setBounds (topBtns.removeFromLeft (btnW));
	clearBtn    .setBounds (topBtns);

	// File list
	auto listArea = area.removeFromTop (area.getHeight() - 60);
	fileList.setBounds (listArea);

	// Progress + status
	auto bottom = area;
	progressBar.setBounds (bottom.removeFromTop (22));
	bottom.removeFromTop (2);

	auto renderRow = bottom.removeFromTop (28);
	startBtn .setBounds (renderRow.removeFromLeft (renderRow.getWidth() / 2 - 2));
	renderRow.removeFromLeft (4);
	cancelBtn.setBounds (renderRow);

	statusLabel.setBounds (bottom);
}

void BatchQueuePanel::paint (Graphics& g)
{
	g.fillAll (getLookAndFeel().findColour (ResizableWindow::backgroundColourId).darker (0.05f));

	if (isDragOver)
	{
		g.setColour (Colours::white.withAlpha (0.15f));
		g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (4.0f), 6.0f);
		g.setColour (Colours::white.withAlpha (0.6f));
		g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (4.0f), 6.0f, 2.0f);
	}
}

//==============================================================================
void BatchQueuePanel::batchProgressChanged()
{
	auto [done, total] = processor.getProgress();
	progressValue = total > 0 ? (double) done / (double) total : 0.0;
	statusLabel.setText (String (done) + " / " + String (total) + " files processed",
						 dontSendNotification);
	fileList.updateContent();
	repaint();
}

void BatchQueuePanel::batchFinished (bool wasCancelled)
{
	progressValue = wasCancelled ? progressValue : 1.0;
	statusLabel.setText (wasCancelled ? "Cancelled." : "Done!", dontSendNotification);
	fileList.updateContent();
	updateButtons();
	repaint();

	// Restart the live audio callback now that the render thread is done.
	if (onRenderComplete) onRenderComplete();
}

//==============================================================================
int BatchQueuePanel::getNumRows()
{
	return processor.getNumItems();
}

void BatchQueuePanel::paintListBoxItem (int row, Graphics& g, int w, int h, bool selected)
{
	if (selected)
		g.fillAll (getLookAndFeel().findColour (TextEditor::highlightColourId));

	if (row < 0 || row >= processor.getNumItems()) return;

	auto& item = processor.getItem (row);

	Colour textCol = Colours::white;
	switch (item.status)
	{
		case BatchItemStatus::Done:       textCol = Colours::lightgreen;   break;
		case BatchItemStatus::Failed:     textCol = Colours::orangered;    break;
		case BatchItemStatus::Processing: textCol = Colours::yellow;       break;
		case BatchItemStatus::Skipped:    textCol = Colours::grey;         break;
		default:                          break;
	}

	g.setColour (textCol);
	g.setFont (Font (12.0f));

	String label = "[" + statusString (item.status) + "]  " +
				   item.sourceFile.getFileName();
	if (item.status == BatchItemStatus::Failed)
		label += "  (" + item.errorMessage + ")";

	g.drawText (label, 6, 0, w - 6, h, Justification::centredLeft, true);
}

Component* BatchQueuePanel::refreshComponentForRow (int, bool, Component* existing)
{
	return existing;
}
void BatchQueuePanel::listBoxItemClicked (int row, const juce::MouseEvent& e)
{
if (! e.mods.isRightButtonDown()) return;
if (row < 0 || row >= processor.getNumItems()) return;
if (processor.isRunning()) return;

const auto file = processor.getItem (row).sourceFile;

juce::PopupMenu m;
m.addItem (1, "Preview through graph");
m.addItem (2, "Stop preview");
m.addSeparator();
m.addItem (3, "Remove from queue");

m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (
juce::Rectangle<int> (e.getScreenX(), e.getScreenY(), 1, 1)),
[this, file, row] (int result)
{
if (result == 1 && onPreviewFile)  onPreviewFile (file);
if (result == 2 && onStopPreview)  onStopPreview();
if (result == 3)
{
processor.removeItem (row);
fileList.updateContent();
}
});
}

//==============================================================================
bool BatchQueuePanel::isInterestedInFileDrag (const StringArray& files)
{
	if (processor.isRunning()) return false;

	const StringArray audioExtensions { ".wav", ".aif", ".aiff", ".flac", ".ogg", ".mp3", ".m4a" };
	for (auto& f : files)
	{
		File file (f);
		if (file.isDirectory()) return true;
		if (audioExtensions.contains (file.getFileExtension().toLowerCase())) return true;
	}
	return false;
}

void BatchQueuePanel::fileDragEnter (const StringArray& files, int, int)
{
	if (isInterestedInFileDrag (files))
	{
		isDragOver = true;
		repaint();
	}
}

void BatchQueuePanel::fileDragExit (const StringArray&)
{
	isDragOver = false;
	repaint();
}

void BatchQueuePanel::filesDropped (const StringArray& files, int, int)
{
	isDragOver = false;
	repaint();

	if (processor.isRunning()) return;

	const StringArray audioExtensions { ".wav", ".aif", ".aiff", ".flac", ".ogg", ".mp3", ".m4a" };
	for (auto& f : files)
	{
		File file (f);
		if (file.isDirectory())
			processor.addDirectory (file, false);
		else if (audioExtensions.contains (file.getFileExtension().toLowerCase()))
			processor.addFile (file);
	}
	fileList.updateContent();
}

//==============================================================================
void BatchQueuePanel::addFilesClicked()
{
	auto chooser = std::make_shared<FileChooser> (
		"Select audio files", File::getSpecialLocation (File::userHomeDirectory),
		"*.wav;*.aif;*.aiff;*.flac;*.ogg");

	chooser->launchAsync (FileBrowserComponent::openMode |
						  FileBrowserComponent::canSelectFiles |
						  FileBrowserComponent::canSelectMultipleItems,
		[this, chooser] (const FileChooser& fc)
		{
			for (auto& f : fc.getResults())
				processor.addFile (f);
			fileList.updateContent();
		});
}

void BatchQueuePanel::addFolderClicked()
{
	auto chooser = std::make_shared<FileChooser> (
		"Select a folder", File::getSpecialLocation (File::userHomeDirectory));

	chooser->launchAsync (FileBrowserComponent::openMode |
						  FileBrowserComponent::canSelectDirectories,
		[this, chooser] (const FileChooser& fc)
		{
			for (auto& f : fc.getResults())
				processor.addDirectory (f, false);
			fileList.updateContent();
		});
}

void BatchQueuePanel::removeSelectedClicked()
{
	// Remove in reverse order to keep indices valid
	auto rows = fileList.getSelectedRows();
	for (int i = rows.size() - 1; i >= 0; --i)
		processor.removeItem (rows[i]);
	fileList.updateContent();
}

void BatchQueuePanel::clearAllClicked()
{
	if (processor.isRunning()) return;
	processor.clearAll();
	fileList.updateContent();
	statusLabel.setText ("", dontSendNotification);
	progressValue = 0.0;
	repaint();
}

void BatchQueuePanel::startRenderClicked()
{
	BULK_LOG ("startRenderClicked: nodes=" + String ((int) nodeGraph.getNodes().size())
			  + " queueItems=" + String (processor.getNumItems()));

	if (processor.isRunning()) return;
	if (nodeGraph.getNodes().empty())
	{
		AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon,
			"No Plugins", "Please add at least one plugin to the graph before rendering.");
		return;
	}
	if (processor.getNumItems() == 0)
	{
		AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon,
			"No Files", "Please add audio files to the queue first.");
		return;
	}

	// Show render options dialog asynchronously.
	// The dialog owns itself via LaunchOptions; onConfirmed fires only on OK.
	auto* dialogContent = new RenderOptionsDialog (renderOptions);

	dialogContent->onConfirmed = [this]
	{
		BULK_LOG ("onConfirmed: building output path");
		// Windows max path component is 255 chars; reserve 3 for "_NN".
		const int maxNameLen = 252;
		String chainName;
		auto nodes = nodeGraph.getNodes();
		for (int i = 0; i < (int) nodes.size(); ++i)
		{
			if (i > 0) chainName += "+";
			chainName += nodes[(size_t) i].displayName;
		}
		if (chainName.length() > maxNameLen)
			chainName = chainName.substring (0, maxNameLen);

		// Base output root: user-chosen dir, or the default C:\ProcessedAudioSamples
		File baseDir = renderOptions.outputDirectory.isDirectory()
						   ? renderOptions.outputDirectory
						   : File ("C:\\ProcessedAudioSamples");

		// Find the next free _NN suffix (01, 02, … 99)
		File subDir;
		for (int n = 1; n <= 99; ++n)
		{
			String suffix = String (n).paddedLeft ('0', 2);
			subDir = baseDir.getChildFile (chainName + "_" + suffix);
			if (! subDir.exists()) break;
		}

		subDir.createDirectory();

		RenderOptions opts   = renderOptions;
		opts.outputDirectory = subDir;

		progressValue = 0.0;
		statusLabel.setText ("Starting\u2026", dontSendNotification);
		updateButtons();

		// Stop the live audio callback BEFORE touching the graph on the render thread.
		if (onAboutToRender) onAboutToRender();

		processor.start (nodeGraph, &nodeGraph, &automation, opts);
	};

	DialogWindow::LaunchOptions dlgOpts;
	dlgOpts.content.setOwned (dialogContent);
	dlgOpts.dialogTitle                  = "Render Options";
	dlgOpts.dialogBackgroundColour       = getLookAndFeel()
		.findColour (ResizableWindow::backgroundColourId);
	dlgOpts.escapeKeyTriggersCloseButton = true;
	dlgOpts.useNativeTitleBar            = true;
	dlgOpts.resizable                    = false;
	// launchAsync() centres the dialog on-screen by default
	dlgOpts.launchAsync();
}

void BatchQueuePanel::cancelRenderClicked()
{
	processor.cancel();
	updateButtons();
}

void BatchQueuePanel::chooseOutputDirClicked()
{
	auto chooser = std::make_shared<FileChooser> (
		"Choose output directory",
		renderOptions.outputDirectory.isDirectory()
			? renderOptions.outputDirectory
			: File ("C:\\ProcessedAudioSamples"));

	chooser->launchAsync (FileBrowserComponent::openMode |
						  FileBrowserComponent::canSelectDirectories,
		[this, chooser] (const FileChooser& fc)
		{
			auto result = fc.getResult();
			if (result.isDirectory())
			{
				renderOptions.outputDirectory = result;
				outputDirLabel.setText (result.getFullPathName(), dontSendNotification);
			}
		});
}

void BatchQueuePanel::updateButtons()
{
	bool running = processor.isRunning();
	addFilesBtn .setEnabled (! running);
	addFolderBtn.setEnabled (! running);
	removeBtn   .setEnabled (! running);
	clearBtn    .setEnabled (! running);
	startBtn    .setEnabled (! running);
	cancelBtn   .setEnabled (running);
}

String BatchQueuePanel::statusString (BatchItemStatus s) const
{
	switch (s)
	{
		case BatchItemStatus::Pending:    return "pending";
		case BatchItemStatus::Processing: return "rendering";
		case BatchItemStatus::Done:       return "done";
		case BatchItemStatus::Failed:     return "failed";
		case BatchItemStatus::Skipped:    return "skipped";
		default:                          return "?";
	}
}
