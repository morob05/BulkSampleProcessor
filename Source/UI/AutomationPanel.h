/*
  ==============================================================================
	AutomationPanel.h
	Panel that lists parameters of the selected graph node and provides
	per-parameter automation enable toggle and curve editing.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "../Engine/NodePluginGraph.h"
#include "AutomationUIController.h"
#include "SimpleCurveEditorComponent.h"

//==============================================================================
/**
	AutomationPanel
	---------------
	Top:        ComboBox to pick which graph plugin node to edit.
	Left side:  scrollable list of parameters for the selected node.
				Each row shows: [enabled checkbox]  [param name + value]  [Edit Curve]
	Right side: SimpleCurveEditorComponent for the currently selected parameter.
*/
class AutomationPanel : public Component,
						private ListBoxModel,
						private juce::Timer
{
public:
	//==========================================================================
	AutomationPanel (NodePluginGraph& graph_, AutomationUIController& controller_)
		: graph (graph_), controller (controller_)
	{
		// Plugin selector ComboBox
		addAndMakeVisible (pluginSelector);
		pluginSelector.onChange = [this]
		{
			activeNodeUid = (juce::uint32) pluginSelector.getSelectedId();  // ID = uid, 0 = none
			activeParam   = -1;
			curveEditor.setCurve (nullptr);
			curveLabel.setText ("No parameter selected", dontSendNotification);
			paramList.updateContent();
			paramList.deselectAllRows();
			refreshVisibility();
			repaint();
		};

		// Parameter list
		addAndMakeVisible (paramList);
		paramList.setRowHeight (28);
		paramList.setColour (ListBox::backgroundColourId, Colour (0xff1e1e2e));

		// Curve editor (right side)
		addAndMakeVisible (curveEditor);
		curveEditor.onCurveChanged = [this]
		{
			if (activeNodeUid != 0 && activeParam >= 0)
				controller.curveModified (activeNodeUid, activeParam);
			repaint();
		};

		// No plugin selected label
		addAndMakeVisible (noSelectionLabel);
		noSelectionLabel.setText ("Select a plugin above to edit automation.",
								  dontSendNotification);
		noSelectionLabel.setJustificationType (Justification::centred);
		noSelectionLabel.setColour (Label::textColourId, Colours::white.withAlpha (0.4f));

		// Selected param label above curve editor
		addAndMakeVisible (curveLabel);
		curveLabel.setFont (Font (12.0f, Font::bold));
		curveLabel.setColour (Label::textColourId, Colours::white.withAlpha (0.7f));
		curveLabel.setText ("No parameter selected", dontSendNotification);

		// "Clear curve" button
		addAndMakeVisible (clearCurveBtn);
		clearCurveBtn.setButtonText ("Clear Curve");
		clearCurveBtn.onClick = [this] { clearActiveCurve(); };

		setSize (700, 320);

		// Poll for graph changes so the ComboBox stays current
		startTimer (500);
		rebuildPluginSelector();
		refreshVisibility();
	}

	~AutomationPanel() override
	{
		stopTimer();
	}

	//==========================================================================
	/** Called externally to pre-select a specific node (e.g. from a graph click). */
	void setSelectedNode (juce::AudioProcessorGraph::NodeID nodeID)
	{
		pluginSelector.setSelectedId ((int) nodeID.uid, juce::sendNotification);
	}

	//==========================================================================
	void resized() override
	{
		auto area = getLocalBounds().reduced (4);

		// Selector at the top
		auto selectorRow = area.removeFromTop (28);
		pluginSelector.setBounds (selectorRow);
		area.removeFromTop (4);

		if (activeNodeUid == 0)
		{
			noSelectionLabel.setBounds (area);
			return;
		}

		noSelectionLabel.setBounds ({});   // hide from layout

		// Split left / right
		int listW = jmax (200, area.getWidth() / 3);
		auto listArea  = area.removeFromLeft (listW);
		area.removeFromLeft (4);
		auto rightArea = area;

		paramList.setBounds (listArea);

		// Curve label + clear button row
		auto topRow = rightArea.removeFromTop (24);
		clearCurveBtn.setBounds (topRow.removeFromRight (90));
		topRow.removeFromRight (4);
		curveLabel.setBounds (topRow);

		rightArea.removeFromTop (4);
		curveEditor.setBounds (rightArea);
	}

	void paint (Graphics& g) override
	{
		g.fillAll (getLookAndFeel().findColour (ResizableWindow::backgroundColourId)
					   .darker (0.1f));
	}

private:
	//==========================================================================
	// Timer: keep the ComboBox in sync with graph nodes
	void timerCallback() override
	{
		rebuildPluginSelector();
	}

	void rebuildPluginSelector()
	{
		auto nodes = graph.getNodes();

		// Build the expected state
		juce::StringArray newNames;
		juce::Array<int>  newIds;
		for (auto& gn : nodes)
		{
			newNames.add (gn.displayName);
			newIds.add ((int) gn.nodeID.uid);
		}

		// Check if ComboBox already matches
		if (pluginSelector.getNumItems() == newNames.size())
		{
			bool same = true;
			for (int i = 0; i < newNames.size(); ++i)
				if (pluginSelector.getItemText (i) != newNames[i]) { same = false; break; }
			if (same) return;
		}

		// Rebuild
		auto prevUid = (juce::uint32) pluginSelector.getSelectedId();
		pluginSelector.clear (juce::dontSendNotification);

		for (int i = 0; i < newNames.size(); ++i)
			pluginSelector.addItem (newNames[i], newIds[i]);

		// Restore selection if the previously selected node still exists
		bool found = false;
		for (auto& gn : nodes)
			if (gn.nodeID.uid == prevUid) { found = true; break; }

		if (found)
		{
			pluginSelector.setSelectedId ((int) prevUid, juce::dontSendNotification);
		}
		else if (activeNodeUid != 0)
		{
			// Node was removed — clear selection
			activeNodeUid = 0;
			activeParam   = -1;
			curveEditor.setCurve (nullptr);
			curveLabel.setText ("No parameter selected", dontSendNotification);
			paramList.updateContent();
			paramList.deselectAllRows();
			refreshVisibility();
			repaint();
		}
	}

	//==========================================================================
	// ListBoxModel
	juce::AudioPluginInstance* activeInstance() const
	{
		if (activeNodeUid == 0) return nullptr;
		juce::AudioProcessorGraph::NodeID id;
		id.uid = activeNodeUid;
		return graph.getPluginForNode (id);
	}

	int getNumRows() override
	{
		auto* inst = activeInstance();
		return inst ? inst->getParameters().size() : 0;
	}

	void paintListBoxItem (int row, Graphics& g, int w, int h, bool selected) override
	{
		auto* inst = activeInstance();
		if (inst == nullptr) return;

		auto& params = inst->getParameters();
		if (row >= params.size()) return;

		auto* param = params[row];

		if (selected)
			g.fillAll (getLookAndFeel().findColour (TextEditor::highlightColourId));
		else if (row % 2 == 0)
			g.fillAll (Colours::white.withAlpha (0.03f));

		const bool hasAuto   = controller.hasAutomation (activeNodeUid, row);
		const bool isEnabled = controller.isEnabled (activeNodeUid, row);

		if (hasAuto)
		{
			Colour badgeCol = isEnabled ? Colour (0xff00e676) : Colours::grey;
			g.setColour (badgeCol.withAlpha (0.85f));
			g.setFont (Font (10.0f, Font::bold));
			g.drawText ("[A]", 4, 0, 28, h, Justification::centredLeft, false);
		}

		String text   = param->getName (64);
		String valStr = String (param->getValue(), 2);
		if (auto* pv = dynamic_cast<AudioProcessorParameterWithID*> (param))
			valStr = pv->getCurrentValueAsText();

		g.setColour (selected ? Colours::white
							  : getLookAndFeel().findColour (ListBox::textColourId));
		g.setFont (12.0f);
		g.drawText (text + "  " + valStr, 36, 0, w - 40, h,
					Justification::centredLeft, true);
	}

	Component* refreshComponentForRow (int, bool, Component* existing) override { return existing; }

	void listBoxItemClicked (int row, const MouseEvent& e) override
	{
		if (e.x < 36 && controller.hasAutomation (activeNodeUid, row))
		{
			bool cur = controller.isEnabled (activeNodeUid, row);
			controller.setEnabled (activeNodeUid, row, ! cur);
			paramList.repaintRow (row);
		}
		else
		{
			selectParam (row);
		}
	}

	void listBoxItemDoubleClicked (int, const MouseEvent&) override {}

	//==========================================================================
	void selectParam (int paramIndex)
	{
		auto* inst = activeInstance();
		if (inst == nullptr) return;
		auto& params = inst->getParameters();
		if (paramIndex < 0 || paramIndex >= params.size()) return;

		activeParam = paramIndex;

		AutomationCurve& curve = controller.getCurveForEditing (activeNodeUid, activeParam);
		curveEditor.setCurve (&curve);

		String name = params[paramIndex]->getName (64);
		curveLabel.setText (name, dontSendNotification);

		repaint();
	}

	void clearActiveCurve()
	{
		if (activeNodeUid == 0 || activeParam < 0) return;
		auto& curve = controller.getCurveForEditing (activeNodeUid, activeParam);
		curve.clearPoints();
		controller.curveModified (activeNodeUid, activeParam);
		controller.setEnabled (activeNodeUid, activeParam, false);
		curveEditor.repaint();
		paramList.repaint();
	}

	//==========================================================================
	void refreshVisibility()
	{
		bool hasPlugin = (activeNodeUid != 0);
		noSelectionLabel.setVisible (! hasPlugin);
		paramList       .setVisible (hasPlugin);
		curveEditor     .setVisible (hasPlugin);
		curveLabel      .setVisible (hasPlugin);
		clearCurveBtn   .setVisible (hasPlugin);
		resized();
	}

	//==========================================================================
	NodePluginGraph&        graph;
	AutomationUIController& controller;

	juce::uint32 activeNodeUid = 0;
	int          activeParam   = -1;

	juce::ComboBox             pluginSelector;
	ListBox                    paramList    { "Params", this };
	SimpleCurveEditorComponent curveEditor;
	Label                      noSelectionLabel;
	Label                      curveLabel;
	TextButton                 clearCurveBtn;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutomationPanel)
};
