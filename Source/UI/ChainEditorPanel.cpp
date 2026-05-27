/*
  ==============================================================================
	ChainEditorPanel.cpp
  ==============================================================================
*/

#include "ChainEditorPanel.h"

//==============================================================================
ChainEditorPanel::ChainEditorPanel (PluginChain&              chain_,
									AudioPluginFormatManager& fmt,
									KnownPluginList&          known)
	: chain (chain_), formatManager (fmt), knownPlugins (known)
{
	chain.addListener (this);

	addAndMakeVisible (listBox);
	listBox.setRowHeight (28);

	addAndMakeVisible (addBtn);
	addBtn.onClick = [this] { addPluginClicked(); };

	addAndMakeVisible (removeBtn);
	removeBtn.onClick = [this] { removeSelectedPlugin(); };

	addAndMakeVisible (editBtn);
	editBtn.onClick = [this] { openEditorForSelected(); };

	addAndMakeVisible (moveUpBtn);
	moveUpBtn.onClick = [this] { moveSelectedUp(); };

	addAndMakeVisible (moveDownBtn);
	moveDownBtn.onClick = [this] { moveSelectedDown(); };

	addAndMakeVisible (automationBtn);
	automationBtn.onClick = [this]
	{
		if (onPluginSelected)
			onPluginSelected (listBox.getSelectedRow());
	};
}

ChainEditorPanel::~ChainEditorPanel()
{
	chain.removeListener (this);
}

//==============================================================================
void ChainEditorPanel::resized()
{
	auto area = getLocalBounds().reduced (4);

	// Button row at the bottom
	auto btnRow = area.removeFromBottom (32).reduced (0, 2);
	int  btnW   = btnRow.getWidth() / 6;

	addBtn       .setBounds (btnRow.removeFromLeft (btnW));
	removeBtn    .setBounds (btnRow.removeFromLeft (btnW));
	editBtn      .setBounds (btnRow.removeFromLeft (btnW));
	automationBtn.setBounds (btnRow.removeFromLeft (btnW));
	moveUpBtn    .setBounds (btnRow.removeFromLeft (btnW));
	moveDownBtn  .setBounds (btnRow);

	listBox.setBounds (area);
}

void ChainEditorPanel::paint (Graphics& g)
{
	g.fillAll (getLookAndFeel().findColour (ResizableWindow::backgroundColourId).darker (0.15f));
	g.setColour (Colours::white.withAlpha (0.15f));
	g.drawRect (getLocalBounds());

	if (chain.getNumPlugins() == 0)
	{
		g.setColour (Colours::white.withAlpha (0.35f));
		g.setFont (14.0f);
		g.drawText ("No plugins in chain.\nClick \"Add Plugin...\" to begin.",
					getLocalBounds().reduced (8), Justification::centred, true);
	}
}

//==============================================================================
void ChainEditorPanel::chainChanged()
{
	listBox.updateContent();
	repaint();
}

//==============================================================================
int ChainEditorPanel::getNumRows()
{
	return chain.getNumPlugins();
}

void ChainEditorPanel::paintListBoxItem (int row, Graphics& g,
										  int w, int h, bool selected)
{
	if (selected)
		g.fillAll (getLookAndFeel().findColour (TextEditor::highlightColourId));

	if (row < 0 || row >= chain.getNumPlugins()) return;

	auto& slot = chain.getSlot (row);
	String label = String (row + 1) + ".  " + slot.displayName;

	g.setColour (selected ? Colours::white
						   : getLookAndFeel().findColour (ListBox::textColourId));
	g.setFont (14.0f);
	g.drawText (label, 8, 0, w - 8, h, Justification::centredLeft, true);
}

void ChainEditorPanel::listBoxItemClicked (int row, const MouseEvent&)
{
	if (onPluginSelected)
		onPluginSelected (row);
}

Component* ChainEditorPanel::refreshComponentForRow (int, bool, Component* existing)
{
	return existing; // no custom row components needed
}

//==============================================================================
// Returns true if the token contains at least one digit (e.g. "1176", "la-2a", "el7", "88rs")
static bool isModelWord (const String& w)
{
	for (auto c : w)
		if (c >= '0' && c <= '9') return true;
	return false;
}

static void tokenize (const String& name, StringArray& modelWords, StringArray& textWords)
{
	// Strip UAD/UADx prefix before tokenizing
	String s = name;
	if (s.startsWithIgnoreCase ("uadx ")) s = s.substring (5);
	else if (s.startsWithIgnoreCase ("uad ")) s = s.substring (4);

	// Ignore these words entirely — they add noise without discriminating between plugins
	static const char* skip[] = { "collection", "bundle", "and", "the", "for",
								   "of", "in", "mk", "se", "sr", "jr", "sp" };

	StringArray tokens = StringArray::fromTokens (s.toLowerCase(), " -", "");
	for (const auto& t : tokens)
	{
		if (t.length() < 2) continue;
		bool skipped = false;
		for (auto* k : skip)
			if (t == k) { skipped = true; break; }
		if (skipped) continue;

		if (isModelWord (t))
			modelWords.add (t);
		else
			textWords.add (t);
	}
}

static bool isUadPluginAuthorized (const String& pluginName, const StringArray& authorizedCoreNames)
{
	StringArray pModel, pText;
	tokenize (pluginName, pModel, pText);

	for (const auto& auth : authorizedCoreNames)
	{
		StringArray aModel, aText;
		tokenize (auth, aModel, aText);

		// --- Model-word check ---
		// If both sides have model words, at least one must match (prefix-wise).
		// If they both have model words and none match, it is definitely a different plugin.
		bool modelConflict = false;
		bool modelHit      = false;
		if (pModel.size() > 0 && aModel.size() > 0)
		{
			modelConflict = true;
			for (const auto& pm : pModel)
				for (const auto& am : aModel)
					if (pm.startsWith (am) || am.startsWith (pm))
						modelHit = true;
			if (! modelHit)
				continue;   // Different model numbers → definitely not a match
		}

		// --- Text-word check ---
		// Count how many text words are shared.
		int shared = 0;
		for (const auto& pt : pText)
			if (aText.contains (pt)) ++shared;

		int minSize = jmin (pText.size(), aText.size());
		if (minSize == 0)
		{
			// No text words on one side — rely on model match alone
			if (modelHit) return true;
			continue;
		}

		// Require at least 75% of the smaller side's text words to match
		if ((float) shared / (float) minSize >= 0.75f)
			return true;
	}
	return false;
}

static StringArray loadUadAuthorizedCoreNames()
{
	// Look for the profile file relative to the executable, or next to it
	auto exeDir = File::getSpecialLocation (File::currentExecutableFile).getParentDirectory();
	File profileFile;

	// Walk up from exe to find the project-level "UAD System Profile" folder
	File dir = exeDir;
	for (int i = 0; i < 8; ++i)
	{
		auto candidate = dir.getChildFile ("UAD System Profile").getChildFile ("UADSystemProfile.txt");
		if (candidate.existsAsFile()) { profileFile = candidate; break; }
		dir = dir.getParentDirectory();
	}

	StringArray coreNames;
	if (! profileFile.existsAsFile())
		return coreNames;  // file not found — no filter applied

	StringArray lines;
	profileFile.readLines (lines);

	for (const auto& line : lines)
	{
		if (line.contains ("Authorized for all devices"))
		{
			// e.g. "UAD SSL 4000 E Channel Strip Collection: Authorized for all devices"
			String name = line.upToFirstOccurrenceOf (":", false, false).trim();
			// Strip "UAD " prefix
			if (name.startsWithIgnoreCase ("UAD "))
				name = name.substring (4);
			coreNames.add (name.toLowerCase());
		}
	}
	return coreNames;
}

void ChainEditorPanel::addPluginClicked()
{
	auto allTypes = knownPlugins.getTypes();

	if (allTypes.isEmpty())
	{
		AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon,
			"No Plugins", "No plugins found. Use Plugins > Manage Plugin List to scan.");
		return;
	}

	// Filter out unauthorized UAD plugins if a profile file is available
	auto authorizedUadNames = loadUadAuthorizedCoreNames();

	// originalTypes holds the unmodified PluginDescriptions used for loading.
	// types holds display-modified copies (prefix stripped) used only for the menu.
	Array<PluginDescription> originalTypes;
	Array<PluginDescription> types;

	for (const auto& desc : allTypes)
	{
		bool isUad = desc.manufacturerName.containsIgnoreCase ("Universal Audio");
		if (isUad && authorizedUadNames.size() > 0)
		{
			if (! isUadPluginAuthorized (desc.name, authorizedUadNames))
				continue;
		}

		originalTypes.add (desc);

		auto displayCopy = desc;
		if (isUad)
		{
			if (displayCopy.name.startsWithIgnoreCase ("UADx "))
				displayCopy.name = displayCopy.name.substring (5);
			else if (displayCopy.name.startsWithIgnoreCase ("UAD "))
				displayCopy.name = displayCopy.name.substring (4);
		}
		types.add (displayCopy);
	}

	PopupMenu menu;
	KnownPluginList::addToMenu (menu, types, KnownPluginList::sortByManufacturer);

	menu.showMenuAsync (PopupMenu::Options().withTargetComponent (addBtn),
		[this, types, originalTypes] (int result)
		{
			if (result == 0) return;

			int index = KnownPluginList::getIndexChosenByMenu (types, result);
			if (index < 0 || index >= originalTypes.size()) return;

			// Use the original (unmodified) description to load the plugin
			const auto& originalDesc = originalTypes.getReference (index);
			// Use the display copy for the visible name in the chain list
			const auto& displayDesc  = types.getReference (index);

			String err;
			auto instance = formatManager.createPluginInstance (originalDesc, 44100.0, 512, err);

			if (instance == nullptr)
			{
				AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon,
					"Plugin Load Failed", err);
				return;
			}

			PluginChainSlot slot;
			slot.description = originalDesc;
			slot.displayName = displayDesc.name.upToFirstOccurrenceOf (":", false, false).trim();

			chain.addPlugin (std::move (instance), std::move (slot));
		});
}

void ChainEditorPanel::removeSelectedPlugin()
{
	int row = listBox.getSelectedRow();
	if (row >= 0 && row < chain.getNumPlugins())
		chain.removePlugin (row);
}

void ChainEditorPanel::openEditorForSelected()
{
	int row = listBox.getSelectedRow();
	if (row < 0 || row >= chain.getNumPlugins()) return;

	auto* instance = chain.getPluginInstance (row);
	if (instance == nullptr || ! instance->hasEditor()) return;

	auto* editor = instance->createEditorAndMakeActive();
	if (editor == nullptr) return;

	auto displayName = chain.getSlot (row).displayName;

	struct PluginEditorWindow : public DocumentWindow
	{
		OwnedArray<DocumentWindow>&   ownerList;
		std::function<void(int)>&     countChanged;

		PluginEditorWindow (const String& name,
							OwnedArray<DocumentWindow>& list,
							std::function<void(int)>& cb)
			: DocumentWindow (name, Colours::darkgrey, DocumentWindow::closeButton),
			  ownerList (list), countChanged (cb)
		{}

		void closeButtonPressed() override
		{
			ownerList.removeObject (this); // deletes this
			if (countChanged) countChanged (ownerList.size());
		}
	};

	auto* win = new PluginEditorWindow (displayName, editorWindows, onEditorCountChanged);
	win->setContentOwned (editor, true);
	win->setResizable (true, false);
	win->setUsingNativeTitleBar (true);
	win->centreWithSize (editor->getWidth(), editor->getHeight());
	win->setVisible (true);
	editorWindows.add (win);

	if (onEditorCountChanged) onEditorCountChanged (editorWindows.size());
}

void ChainEditorPanel::moveSelectedUp()
{
	int row = listBox.getSelectedRow();
	if (row > 0)
	{
		chain.movePlugin (row, row - 1);
		listBox.selectRow (row - 1);
	}
}

void ChainEditorPanel::moveSelectedDown()
{
	int row = listBox.getSelectedRow();
	if (row >= 0 && row < chain.getNumPlugins() - 1)
	{
		chain.movePlugin (row, row + 1);
		listBox.selectRow (row + 1);
	}
}
