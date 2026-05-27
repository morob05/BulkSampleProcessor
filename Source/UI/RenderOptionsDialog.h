/*
  ==============================================================================
	RenderOptionsDialog.h
	A modal dialog for editing RenderOptions before starting a batch render.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "../Engine/AudioFileRenderer.h"

//==============================================================================
class RenderOptionsDialog  : public Component
{
public:
	//==========================================================================
	explicit RenderOptionsDialog (RenderOptions& opts)
		: options (opts)
	{
		setSize (380, 310);

		auto addLabel = [this] (Label& lbl, const String& text)
		{
			lbl.setText (text, dontSendNotification);
			lbl.setJustificationType (Justification::centredRight);
			addAndMakeVisible (lbl);
		};

		// Output format
		addLabel (formatLabel, "Output format:");
		formatBox.addItem ("WAV",  1);
		formatBox.addItem ("AIFF", 2);
		switch (options.outputFormat)
		{
			case RenderOptions::OutputFormat::AIFF: formatBox.setSelectedId (2, dontSendNotification); break;
			default:                                formatBox.setSelectedId (1, dontSendNotification); break;
		}
		addAndMakeVisible (formatBox);

		// Bit depth
		addLabel (bitDepthLabel, "Bit depth:");
		bitDepthBox.addItem ("16-bit",       1);
		bitDepthBox.addItem ("24-bit",       2);
		bitDepthBox.addItem ("32-bit float", 3);
		if      (options.bitDepth == 16) bitDepthBox.setSelectedId (1, dontSendNotification);
		else if (options.bitDepth == 32) bitDepthBox.setSelectedId (3, dontSendNotification);
		else                             bitDepthBox.setSelectedId (2, dontSendNotification);
		addAndMakeVisible (bitDepthBox);

		// Sample rate
		addLabel (sampleRateLabel, "Sample rate:");
		sampleRateBox.addItem ("Keep source",  1);
		sampleRateBox.addItem ("44 100 Hz",    2);
		sampleRateBox.addItem ("48 000 Hz",    3);
		sampleRateBox.addItem ("88 200 Hz",    4);
		sampleRateBox.addItem ("96 000 Hz",    5);
		sampleRateBox.addItem ("192 000 Hz",   6);
		{
			int srId = 1;
			if      (options.outputSampleRate == 44100.0)  srId = 2;
			else if (options.outputSampleRate == 48000.0)  srId = 3;
			else if (options.outputSampleRate == 88200.0)  srId = 4;
			else if (options.outputSampleRate == 96000.0)  srId = 5;
			else if (options.outputSampleRate == 192000.0) srId = 6;
			sampleRateBox.setSelectedId (srId, dontSendNotification);
		}
		addAndMakeVisible (sampleRateBox);

		// Tail detection
		addLabel (tailLabel, "Tail detection:");
		tailToggle.setToggleState (options.enableTailDetection, dontSendNotification);
		addAndMakeVisible (tailToggle);

		// Headroom
		addLabel (headroomLabel, "Headroom:");
		headroomBox.addItem ("Off",     1);
		headroomBox.addItem ("-0.1 dB", 2);
		headroomBox.addItem ("-0.5 dB", 3);
		headroomBox.addItem ("-1.0 dB", 4);
		headroomBox.addItem ("-3.0 dB", 5);
		{
			int hrId = 2;
			if      (options.headroomDb == 0.0)  hrId = 1;
			else if (options.headroomDb == -0.5) hrId = 3;
			else if (options.headroomDb == -1.0) hrId = 4;
			else if (options.headroomDb == -3.0) hrId = 5;
			headroomBox.setSelectedId (hrId, dontSendNotification);
		}
		addAndMakeVisible (headroomBox);

		// Filename suffix
		addLabel (suffixLabel, "Filename suffix:");
		suffixEditor.setText (options.outputSuffix, dontSendNotification);
		suffixEditor.setInputRestrictions (64);
		addAndMakeVisible (suffixEditor);

		// OK / Cancel buttons
		addAndMakeVisible (okBtn);
		okBtn.onClick = [this]
		{
			applyToOptions();
			if (onConfirmed) onConfirmed();
			if (auto* dw = findParentComponentOfClass<DialogWindow>())
				dw->exitModalState (1);
		};

		addAndMakeVisible (cancelBtn);
		cancelBtn.onClick = [this]
		{
			if (auto* dw = findParentComponentOfClass<DialogWindow>())
				dw->exitModalState (0);
		};
	}

	//==========================================================================
	/** Set this before launching — called when the user clicks OK (after options are applied). */
	std::function<void()> onConfirmed;

	//==========================================================================
	void resized() override
	{
		auto area   = getLocalBounds().reduced (16);
		const int   rowH  = 30;
		const int   gap   = 6;
		const int   lblW  = 150;

		auto makeRow = [&] (Label& lbl, Component& ctrl)
		{
			auto row = area.removeFromTop (rowH);
			lbl .setBounds (row.removeFromLeft (lblW));
			row .removeFromLeft (8);
			ctrl.setBounds (row);
			area.removeFromTop (gap);
		};

		makeRow (formatLabel,     formatBox);
		makeRow (bitDepthLabel,   bitDepthBox);
		makeRow (sampleRateLabel, sampleRateBox);
		makeRow (tailLabel,       tailToggle);
		makeRow (headroomLabel,   headroomBox);
		makeRow (suffixLabel,     suffixEditor);

		// OK / Cancel row
		auto btnRow = area.removeFromTop (rowH);
		cancelBtn.setBounds (btnRow.removeFromRight (90));
		btnRow.removeFromRight (8);
		okBtn    .setBounds (btnRow.removeFromRight (90));
	}

	//==========================================================================
	/** Call this after the dialog is closed with OK to write values back. */
	void applyToOptions()
	{
		switch (formatBox.getSelectedId())
		{
			case 2:  options.outputFormat = RenderOptions::OutputFormat::AIFF; break;
			default: options.outputFormat = RenderOptions::OutputFormat::WAV;  break;
		}

		switch (bitDepthBox.getSelectedId())
		{
			case 1:  options.bitDepth = 16; break;
			case 3:  options.bitDepth = 32; break;
			default: options.bitDepth = 24; break;
		}

		const double srValues[] = { 0.0, 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
		int srIdx = jlimit (0, 5, headroomBox.getSelectedId() - 1); // default guard
		srIdx = jlimit (0, 5, sampleRateBox.getSelectedId() - 1);
		options.outputSampleRate = srValues[srIdx];

		options.enableTailDetection = tailToggle.getToggleState();

		const double hrValues[] = { 0.0, -0.1, -0.5, -1.0, -3.0 };
		int hrIdx = jlimit (0, 4, headroomBox.getSelectedId() - 1);
		options.headroomDb = hrValues[hrIdx];

		options.outputSuffix = suffixEditor.getText();
	}

private:
	//==========================================================================
	RenderOptions& options;

	Label     formatLabel, bitDepthLabel, sampleRateLabel,
			  tailLabel, headroomLabel, suffixLabel;

	ComboBox  formatBox, bitDepthBox, sampleRateBox, headroomBox;
	ToggleButton tailToggle { "" };
	TextEditor   suffixEditor;
	TextButton   okBtn { "OK" }, cancelBtn { "Cancel" };

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RenderOptionsDialog)
};
