/*
  ==============================================================================
	MainWindow.cpp
  ==============================================================================
*/

#include "MainWindow.h"
#include "PluginWindow.h"
#include "../Engine/ChainAudioSource.h"
#include "../Engine/PatchConverter.h"
#include "../Engine/PatchSerializer.h"
#include "../BulkLogger.h"

//==============================================================================
MainWindow::MainWindow (AudioPluginFormatManager& fmt,
						KnownPluginList&          known)
	: DocumentWindow ("Bulk Sample Processor",
					  LookAndFeel::getDefaultLookAndFeel()
						  .findColour (ResizableWindow::backgroundColourId),
					  DocumentWindow::allButtons),
	  formatManager (fmt),
	  knownPlugins  (known)
{
	queuePanel      = std::make_unique<BatchQueuePanel>   (batchProcessor, nodeGraph, automation);
	automationPanel = std::make_unique<AutomationPanel>   (nodeGraph, automationController);
	graphPanel      = std::make_unique<GraphEditorPanel2> (nodeGraph, formatManager, knownPlugins);

	graphPanel->onOpenPluginEditor = [this] (juce::AudioProcessorGraph::Node* node)
	{
		if (node == nullptr) return;

		// Re-use existing window if already open for this node
		for (auto* w : graphPluginWindows)
			if (w->node.get() == node)
				{ w->toFront (true); return; }

		auto* w = new PluginWindow (node, PluginWindow::Type::normal, graphPluginWindows, nullptr);
		w->toFront (true);
	};

	// Initialise audio device for live plugin UI animation.
	deviceManager.initialiseWithDefaultDevices (2, 2);
	sourcePlayer.setSource (&chainSource);
	deviceManager.addAudioCallback (&sourcePlayer);

	// Stop live audio before render, restart after — prevents two threads
	// hitting the same plugin instances simultaneously.
	queuePanel->onAboutToRender = [this]
	{
		BULK_LOG ("MainWindow: stopping live audio for offline render");
		deviceManager.removeAudioCallback (&sourcePlayer);
		nodeGraph.releaseResources();
	};

	queuePanel->onRenderComplete = [this]
	{
		BULK_LOG ("MainWindow: restarting live audio after render");
		deviceManager.addAudioCallback (&sourcePlayer);
	};

	queuePanel->onPreviewFile = [this] (juce::File file)
	{
		BULK_LOG ("MainWindow: preview request for " + file.getFileName());
		audioFileFormats.registerBasicFormats();
		// Supply full render context so preview matches offline render DSP
		chainSource.setRenderContext (currentRenderOptions, &automation, &nodeGraph);
		chainSource.setPreviewFile (file, audioFileFormats);
	};

	queuePanel->onStopPreview = [this]
	{
		chainSource.stopPreview();
	};

	content = std::make_unique<ContentComponent> (*queuePanel, *automationPanel, *graphPanel);

	setUsingNativeTitleBar (true);
	setContentNonOwned (content.get(), true);
	setResizable (true, false);
	setMenuBar (this);

	centreWithSize (content->getWidth(), content->getHeight());
	setVisible (true);
}

MainWindow::~MainWindow()
{
	deviceManager.removeAudioCallback (&sourcePlayer);
	sourcePlayer.setSource (nullptr);
	setMenuBar (nullptr);
	batchProcessor.cancel();
}

//==============================================================================
void MainWindow::closeButtonPressed()
{
	if (batchProcessor.isRunning())
	{
		auto opts = MessageBoxOptions::makeOptionsOkCancel (
			MessageBoxIconType::QuestionIcon,
			"Rendering in progress",
			"A render is still running. Cancel it and quit?");

		AlertWindow::showAsync (opts, [this] (int result)
		{
			if (result == 1)
			{
				batchProcessor.cancel();
				JUCEApplication::getInstance()->systemRequestedQuit();
			}
		});
		return;
	}

	JUCEApplication::getInstance()->systemRequestedQuit();
}

//==============================================================================
StringArray MainWindow::getMenuBarNames()
{
	return { "File", "Plugins", "Help" };
}

PopupMenu MainWindow::getMenuForIndex (int index, const String& /*name*/)
{
	PopupMenu menu;

	if (index == 0) // File
	{
		menu.addItem (30, "New Patch");
		menu.addSeparator();
		menu.addItem (31, "Save Patch (.bspatch)");
		menu.addItem (32, "Save Patch As...");
		menu.addItem (33, "Load Patch (.bspatch)...");
		menu.addSeparator();
		menu.addItem (1,  "Load Legacy Preset (.bfxchain)...");
		menu.addItem (2,  "Save Legacy Preset (.bfxchain)...");
		menu.addSeparator();
		menu.addItem (3,  "Quit");
	}
	else if (index == 1) // Plugins
	{
		menu.addItem (10, "Manage Plugin List...");
		menu.addItem (11, "Scan for Plugins...");
	}
	else // Help
	{
		menu.addItem (20, "About...");
	}

	return menu;
}

void MainWindow::menuItemSelected (int itemID, int /*topLevelMenuIndex*/)
{
	switch (itemID)
	{
		case 1:  loadPreset();         break;
		case 2:  savePreset();         break;
		case 3:  closeButtonPressed(); break;
		case 10: showPluginListEditor(); break;
		case 30: newPatch();           break;
		case 31: savePatch();          break;
		case 32: savePatchAs();        break;
		case 33: loadPatch();          break;
		case 11:
		{
			// Trigger a background scan of all default paths
			OwnedArray<PluginDescription> results;
			knownPlugins.scanAndAddDragAndDroppedFiles (formatManager, StringArray{}, results);
			break;
		}
		case 20:
			AlertWindow::showMessageBoxAsync (
				MessageBoxIconType::InfoIcon,
				"Bulk Sample Processor",
				"Bulk Sample Processor\n\n"
				"Offline batch DSP renderer built with JUCE.\n\n"
				"Load audio files, build a VST3/AU plugin graph,\n"
				"and render your whole sample library in one click.\n\n"
				"Project format: .bspatch (JSON)");
			break;
		default:
			break;
	}
}

//==============================================================================
// BSPatch primary save / load
//==============================================================================
void MainWindow::newPatch()
{
	nodeGraph.clearAllPlugins();
	automation.clearAll();
	currentPatchFile = juce::File{};
	BULK_LOG ("MainWindow: new patch");
}

void MainWindow::savePatch()
{
	if (currentPatchFile.getFullPathName().isEmpty())
	{
		savePatchAs();
		return;
	}

	auto model = PatchConverter::toPatchModel (nodeGraph, automationController, currentRenderOptions);
	model.metadata.patchName = currentPatchFile.getFileNameWithoutExtension().toStdString();
	auto json  = PatchSerializer::serialize (model);

	if (! currentPatchFile.replaceWithText (json, false, false, "\n"))
	{
		AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon,
			"Save Failed",
			"Could not write patch to: " + currentPatchFile.getFullPathName());
	}
	else
	{
		BULK_LOG ("MainWindow: patch saved -> " + currentPatchFile.getFullPathName().toStdString());
	}
}

void MainWindow::savePatchAs()
{
	auto chooser = std::make_shared<FileChooser> (
		"Save Patch",
		currentPatchFile.existsAsFile()
			? currentPatchFile
			: juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
				  .getChildFile ("Untitled.bspatch"),
		"*.bspatch");

	chooser->launchAsync (FileBrowserComponent::saveMode |
						  FileBrowserComponent::canSelectFiles,
		[this, chooser] (const FileChooser& fc)
		{
			auto f = fc.getResult().withFileExtension (".bspatch");
			if (f == juce::File{}) return;

			currentPatchFile = f;
			savePatch();
		});
}

void MainWindow::loadPatch()
{
	auto chooser = std::make_shared<FileChooser> (
		"Load Patch",
		currentPatchFile.existsAsFile()
			? currentPatchFile.getParentDirectory()
			: juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
		"*.bspatch");

	chooser->launchAsync (FileBrowserComponent::openMode |
						  FileBrowserComponent::canSelectFiles,
		[this, chooser] (const FileChooser& fc)
		{
			auto f = fc.getResult();
			if (! f.existsAsFile()) return;

			juce::String jsonText = f.loadFileAsString();
			if (jsonText.isEmpty())
			{
				AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon,
					"Load Failed", "File is empty: " + f.getFullPathName());
				return;
			}

			juce::String parseError;
			auto model = PatchSerializer::deserialize (jsonText, parseError);

			if (model.version < 0)
			{
				BULK_LOG ("MainWindow: patch parse failed: " + parseError.toStdString());
				AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon,
					"Load Failed", "Could not parse patch file:\n" + parseError);
				return;
			}

			juce::String loadError;
			bool ok = PatchConverter::fromPatchModel (model, nodeGraph, automationController,
													 currentRenderOptions,
													 formatManager, knownPlugins,
													 loadError);
			if (! ok)
			{
				BULK_LOG ("MainWindow: patch load failed: " + loadError.toStdString());
				AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon,
					"Load Failed", "Could not rebuild graph:\n" + loadError);
				return;
			}

			currentPatchFile = f;
			BULK_LOG ("MainWindow: patch loaded from " + f.getFullPathName().toStdString());

			// Refresh graph editor UI to reflect new state
			if (graphPanel != nullptr)
				graphPanel->graphChanged();
		});
}

//==============================================================================
// Legacy XML preset save / load (.bfxchain)
//==============================================================================
void MainWindow::savePreset()
{
	auto chooser = std::make_shared<FileChooser> (
		"Save Legacy Graph Preset",
		File::getSpecialLocation (File::userDocumentsDirectory),
		"*.bfxchain");

	chooser->launchAsync (FileBrowserComponent::saveMode |
						  FileBrowserComponent::canSelectFiles,
		[this, chooser] (const FileChooser& fc)
		{
			auto f = fc.getResult().withFileExtension (".bfxchain");
			if (f == File{}) return;

			auto xml = nodeGraph.createXml();
			if (! xml->writeTo (f))
				AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon,
					"Save Failed", "Could not write preset to: " + f.getFullPathName());
		});
}

void MainWindow::loadPreset()
{
	auto chooser = std::make_shared<FileChooser> (
		"Load Legacy Graph Preset",
		File::getSpecialLocation (File::userDocumentsDirectory),
		"*.bfxchain");

	chooser->launchAsync (FileBrowserComponent::openMode |
						  FileBrowserComponent::canSelectFiles,
		[this, chooser] (const FileChooser& fc)
		{
			auto f = fc.getResult();
			if (! f.existsAsFile()) return;

			auto xml = XmlDocument::parse (f);
			if (xml == nullptr)
			{
				AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon,
					"Load Failed", "Could not parse legacy preset file.");
				return;
			}

			nodeGraph.restoreFromXml (*xml, formatManager, knownPlugins);

			if (graphPanel != nullptr)
				graphPanel->graphChanged();
		});
}

//==============================================================================
class MainWindow::PluginListWindow final : public DocumentWindow
{
public:
	PluginListWindow (MainWindow& mw)
		: DocumentWindow ("Plugin Manager",
						  Colours::darkgrey,
						  DocumentWindow::minimiseButton | DocumentWindow::closeButton),
		  owner (mw)
	{
		auto* editor = new PluginListComponent (mw.formatManager, mw.knownPlugins,
			File::getSpecialLocation (File::userApplicationDataDirectory)
				 .getChildFile ("BFXPluginList.xml"),
			nullptr, true);

		setContentOwned (editor, true);
		setUsingNativeTitleBar (true);
		setResizable (true, false);
		centreWithSize (800, 500);
		setVisible (true);
	}

	void closeButtonPressed() override
	{
		owner.pluginListWindow = nullptr;
	}

private:
	MainWindow& owner;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginListWindow)
};

//==============================================================================
void MainWindow::showPluginListEditor()
{
	if (pluginListWindow != nullptr)
	{
		pluginListWindow->toFront (true);
		return;
	}

	pluginListWindow = std::make_unique<PluginListWindow> (*this);
}
