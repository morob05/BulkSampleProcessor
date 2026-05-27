/*
  ==============================================================================
	MainWindow.h
	Application main window for the JUCE Bulk Audio FX Processor.
	Top area: graph editor / automation tabs.
	Bottom: batch file queue + render controls.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "../Engine/PluginChain.h"
#include "../Engine/NodePluginGraph.h"
#include "../Engine/ParameterAutomation.h"
#include "../Engine/BatchProcessor.h"
#include "BatchQueuePanel.h"
#include "AutomationPanel.h"
#include "AutomationUIController.h"
#include "GraphEditorPanel2.h"
#include "PluginWindow.h"
#include "../Engine/ChainAudioSource.h"
#include "../Engine/PatchModel.h"
#include "../Engine/PatchSerializer.h"
#include "../Engine/PatchConverter.h"

//==============================================================================
class MainWindow : public DocumentWindow,
				   public MenuBarModel
{
public:
	//==========================================================================
	MainWindow (AudioPluginFormatManager& formatManager,
				KnownPluginList&          knownPlugins);
	~MainWindow() override;

	//==========================================================================
	void closeButtonPressed() override;

	//==========================================================================
	// MenuBarModel
	StringArray getMenuBarNames() override;
	PopupMenu   getMenuForIndex (int index, const String& name) override;
	void        menuItemSelected (int itemID, int topLevelMenuIndex) override;

	//==========================================================================
	/** Saves the current chain preset to a file (legacy .bfxchain XML). */
	void savePreset();
	/** Loads a chain preset from a file (legacy .bfxchain XML). */
	void loadPreset();
	/** Opens the plugin list / scanner dialog. */
	void showPluginListEditor();

	// ---- BSPatch persistence ----
	void savePatch();
	void savePatchAs();
	void loadPatch();
	void newPatch();

private:
	//==========================================================================
	NodePluginGraph               nodeGraph;
	ParameterAutomationController automation;
	BatchProcessor                batchProcessor;

	// Automation controller now keyed directly to nodeGraph node UIDs.
	AutomationUIController        automationController { nodeGraph, automation };

	AudioPluginFormatManager& formatManager;
	KnownPluginList&          knownPlugins;

	std::unique_ptr<BatchQueuePanel>   queuePanel;
	std::unique_ptr<AutomationPanel>   automationPanel;
	std::unique_ptr<GraphEditorPanel2> graphPanel;

	// Content component: graph fills the top area, batch queue docked at bottom
	class ContentComponent : public Component
	{
	public:
		ContentComponent (BatchQueuePanel&   queue_,
						  AutomationPanel&   auto_,
						  GraphEditorPanel2& graph_)
			: queuePanel (queue_), autoPanel (auto_), graphPanel (graph_)
		{
			addAndMakeVisible (queuePanel);
			tabs.addTab ("Graph",      juce::Colours::darkgrey, &graphPanel, false);
			tabs.addTab ("Automation", juce::Colours::darkgrey, &autoPanel,  false);
			addAndMakeVisible (tabs);
			setSize (1100, 780);
		}

		void resized() override
		{
			auto area  = getLocalBounds();
			int queueH = 280;
			queuePanel.setBounds (area.removeFromBottom (queueH));
			tabs.setBounds (area);
		}

	private:
		BatchQueuePanel&   queuePanel;
		AutomationPanel&   autoPanel;
		GraphEditorPanel2& graphPanel;
		juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };
	};

	std::unique_ptr<ContentComponent> content;

	class PluginListWindow;
	std::unique_ptr<PluginListWindow> pluginListWindow;

	// Live-preview audio stream — feeds the graph so plugin UIs animate.
	AudioFormatManager          audioFileFormats;
	AudioDeviceManager          deviceManager;
	ChainAudioSource            chainSource  { nodeGraph };
	AudioSourcePlayer           sourcePlayer;

	// Keeps plugin editor windows alive for graph nodes
	juce::OwnedArray<PluginWindow> graphPluginWindows;

	// Current patch file path (empty = unsaved)
	juce::File currentPatchFile;

	// Last used render options (persisted inside .bspatch)
	RenderOptions currentRenderOptions;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainWindow)
};
