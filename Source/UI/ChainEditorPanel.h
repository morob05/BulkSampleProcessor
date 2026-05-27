/*
  ==============================================================================
	ChainEditorPanel.h
	Left panel: shows the current plugin chain, lets the user add / remove /
	reorder plugins and edit their parameters.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "../Engine/PluginChain.h"

class ChainEditorPanel : public Component,
						 public PluginChain::Listener,
						 private ListBoxModel
{
public:
	//==========================================================================
	/** Set by MainWindow to be notified when plugin editor windows open/close.
		Called with the current number of open editor windows. */
	std::function<void(int)> onEditorCountChanged;

	/** Called when the user selects a different row in the chain list.
		Passed the selected slot index, or -1 when nothing is selected. */
	std::function<void(int)> onPluginSelected;

	//==========================================================================
	explicit ChainEditorPanel (PluginChain& chain,
							   AudioPluginFormatManager& formatManager,
							   KnownPluginList& knownPlugins);
	~ChainEditorPanel() override;

	//==========================================================================
	void resized() override;
	void paint   (Graphics& g) override;

	//==========================================================================
	// PluginChain::Listener
	void chainChanged() override;

private:
	//==========================================================================
	// ListBoxModel
	int  getNumRows() override;
	void paintListBoxItem (int rowNumber, Graphics& g, int w, int h, bool selected) override;
	void listBoxItemClicked (int row, const MouseEvent&) override;
	Component* refreshComponentForRow (int row, bool selected, Component* existing) override;

	//==========================================================================
	void addPluginClicked();
	void removeSelectedPlugin();
	void openEditorForSelected();
	void moveSelectedUp();
	void moveSelectedDown();

	//==========================================================================
	PluginChain&              chain;
	AudioPluginFormatManager& formatManager;
	KnownPluginList&          knownPlugins;

	ListBox   listBox  { "Chain", this };
	TextButton addBtn      { "Add Plugin..." };
	TextButton removeBtn   { "Remove" };
	TextButton editBtn     { "Edit Params..." };
	TextButton automationBtn { "Automation..." };
	TextButton moveUpBtn   { "Up" };
	TextButton moveDownBtn { "Down" };

	// Open editor windows
	OwnedArray<DocumentWindow> editorWindows;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChainEditorPanel)
};
