/*
  ==============================================================================
	GraphEditorPanel2.cpp
  ==============================================================================
*/

#include "GraphEditorPanel2.h"

//==============================================================================
// UAD authorization helpers (mirrors ChainEditorPanel filtering logic)
//==============================================================================
static bool isModelWord_G (const juce::String& w)
{
	for (auto c : w)
		if (c >= '0' && c <= '9') return true;
	return false;
}

static void tokenize_G (const juce::String& name,
						 juce::StringArray& modelWords,
						 juce::StringArray& textWords)
{
	juce::String s = name;
	if (s.startsWithIgnoreCase ("uadx ")) s = s.substring (5);
	else if (s.startsWithIgnoreCase ("uad ")) s = s.substring (4);

	static const char* skip[] = { "collection", "bundle", "and", "the", "for",
								   "of", "in", "mk", "se", "sr", "jr", "sp" };

	juce::StringArray tokens = juce::StringArray::fromTokens (s.toLowerCase(), " -", "");
	for (const auto& t : tokens)
	{
		if (t.length() < 2) continue;
		bool skipped = false;
		for (auto* k : skip)
			if (t == k) { skipped = true; break; }
		if (skipped) continue;

		if (isModelWord_G (t)) modelWords.add (t);
		else                   textWords.add (t);
	}
}

static bool isUadPluginAuthorized_G (const juce::String& pluginName,
									 const juce::StringArray& authorizedCoreNames)
{
	juce::StringArray pModel, pText;
	tokenize_G (pluginName, pModel, pText);

	for (const auto& auth : authorizedCoreNames)
	{
		juce::StringArray aModel, aText;
		tokenize_G (auth, aModel, aText);

		bool modelConflict = false, modelHit = false;
		if (pModel.size() > 0 && aModel.size() > 0)
		{
			modelConflict = true;
			for (const auto& pm : pModel)
				for (const auto& am : aModel)
					if (pm.startsWith (am) || am.startsWith (pm))
						modelHit = true;
		}
		if (modelConflict && ! modelHit) continue;

		int shared = 0;
		for (const auto& pt : pText)
			if (aText.contains (pt)) ++shared;

		int minSize = juce::jmin (pText.size(), aText.size());
		if (minSize == 0)
		{
			if (modelHit) return true;
			continue;
		}
		if ((float) shared / (float) minSize >= 0.75f)
			return true;
	}
	return false;
}

static juce::StringArray loadUadAuthorizedCoreNames_G()
{
	auto exeDir = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory();
	juce::File profileFile;
	juce::File dir = exeDir;
	for (int i = 0; i < 8; ++i)
	{
		auto candidate = dir.getChildFile ("UAD System Profile").getChildFile ("UADSystemProfile.txt");
		if (candidate.existsAsFile()) { profileFile = candidate; break; }
		dir = dir.getParentDirectory();
	}

	juce::StringArray coreNames;
	if (! profileFile.existsAsFile()) return coreNames;

	juce::StringArray lines;
	profileFile.readLines (lines);
	for (const auto& line : lines)
	{
		if (line.contains ("Authorized for all devices"))
		{
			juce::String name = line.upToFirstOccurrenceOf (":", false, false).trim();
			if (name.startsWithIgnoreCase ("UAD ")) name = name.substring (4);
			coreNames.add (name.toLowerCase());
		}
	}
	return coreNames;
}

//==============================================================================
GraphEditorPanel2::GraphEditorPanel2 (NodePluginGraph&                graph_,
									  juce::AudioPluginFormatManager& fm,
									  juce::KnownPluginList&          kpl)
	: graph (graph_), formatManager (fm), knownPlugins (kpl)
{
	graph.addListener (this);
	setWantsKeyboardFocus (true);
	rebuildLayout();
}

GraphEditorPanel2::~GraphEditorPanel2()
{
	graph.removeListener (this);
}

//==============================================================================
void GraphEditorPanel2::graphChanged()
{
	rebuildLayout();
	repaint();
}

//==============================================================================
void GraphEditorPanel2::rebuildLayout()
{
	nodeRects.clear();
	pins.clear();

	// IO nodes
	{
		NodeRect nr;
		nr.nodeID = graph.getAudioInputNodeID();
		nr.bounds = { 20.0f, (float) getHeight() / 2.0f - kNodeH / 2.0f,
					  (float) kNodeW, (float) kNodeH };
		nodeRects.push_back (nr);
	}
	{
		NodeRect nr;
		nr.nodeID = graph.getAudioOutputNodeID();
		nr.bounds = { (float) getWidth() - kNodeW - 20.0f,
					  (float) getHeight() / 2.0f - kNodeH / 2.0f,
					  (float) kNodeW, (float) kNodeH };
		nodeRects.push_back (nr);
	}

	// Plugin nodes
	for (auto& gn : graph.getNodes())
	{
		NodeRect nr;
		nr.nodeID = gn.nodeID;
		nr.bounds = { gn.editorPosition.x, gn.editorPosition.y,
					  (float) kNodeW, (float) kNodeH };
		nodeRects.push_back (nr);
	}

	// Build pin locations for all nodes
	for (auto& nr : nodeRects)
	{
		bool io = isIONode (nr.nodeID);

		// Output pins (right side) — audio input node has outputs; plugin nodes have outputs
		bool hasOutputs = (nr.nodeID == graph.getAudioInputNodeID()) || !io;
		if (hasOutputs)
		{
			for (int ch = 0; ch < 2; ++ch)
			{
				PinLocation p;
				p.nodeID   = nr.nodeID;
				p.channel  = ch;
				p.isOutput = true;
				p.centre   = outputPinPos (nr.bounds, ch);
				pins.push_back (p);
			}
		}

		// Input pins (left side) — audio output node has inputs; plugin nodes have inputs
		bool hasInputs = (nr.nodeID == graph.getAudioOutputNodeID()) || !io;
		if (hasInputs)
		{
			for (int ch = 0; ch < 2; ++ch)
			{
				PinLocation p;
				p.nodeID   = nr.nodeID;
				p.channel  = ch;
				p.isOutput = false;
				p.centre   = inputPinPos (nr.bounds, ch);
				pins.push_back (p);
			}
		}
	}
}

//==============================================================================
void GraphEditorPanel2::paint (juce::Graphics& g)
{
	g.fillAll (juce::Colour (0xff1a1a1a));

	// Draw connections
	for (auto& conn : graph.getConnections())
	{
		bool sel = connectionSelected && (selectedConnection == conn);
		drawConnection (g, conn, sel);
	}

	// Draw wire being dragged
	if (draggingWire)
	{
		g.setColour (juce::Colours::cyan.withAlpha (0.7f));
		auto path = makeCurvedWire (wireSrcPin.centre, wireDragEnd);
		g.strokePath (path, juce::PathStrokeType (2.0f));
	}

	// Draw nodes
	for (auto& nr : nodeRects)
		drawNode (g, nr, isIONode (nr.nodeID));
}

void GraphEditorPanel2::drawNode (juce::Graphics& g, const NodeRect& nr, bool ioNode) const
{
	auto b = nr.bounds;

	// Background
	g.setColour (ioNode ? juce::Colour (0xff2a3a4a) : juce::Colour (0xff2e2e3e));
	g.fillRoundedRectangle (b, 6.0f);

	// Border
	g.setColour (ioNode ? juce::Colours::steelblue : juce::Colour (0xff4a4a6a));
	g.drawRoundedRectangle (b, 6.0f, 1.5f);

	// Title
	g.setColour (juce::Colours::white);
	g.setFont (juce::Font (13.0f, juce::Font::bold));
	g.drawText (nameForNode (nr.nodeID),
				b.withHeight (26.0f).withTrimmedLeft (8.0f).withTrimmedRight (8.0f),
				juce::Justification::centredLeft, true);

	// Pin labels and dots
	const juce::String chLabels[] = { "L", "R" };
	for (int ch = 0; ch < 2; ++ch)
	{
		float yPin = b.getY() + kPinRow + ch * 24.0f;

		// Output pin (right edge)
		bool hasOutput = (nr.nodeID == graph.getAudioInputNodeID()) || !isIONode (nr.nodeID);
		if (hasOutput)
		{
			auto outCentre = outputPinPos (b, ch);
			g.setColour (juce::Colours::cyan);
			g.fillEllipse (outCentre.x - 5, outCentre.y - 5, 10, 10);
			// Label sits inside the node, right-aligned, clear of the pin dot
			g.setColour (juce::Colours::lightgrey);
			g.setFont (11.0f);
			g.drawText (chLabels[ch],
						(int) b.getRight() - 22, (int) yPin - 7, 14, 14,
						juce::Justification::centredRight);
		}

		// Input pin (left edge)
		bool hasInput = (nr.nodeID == graph.getAudioOutputNodeID()) || !isIONode (nr.nodeID);
		if (hasInput)
		{
			auto inCentre = inputPinPos (b, ch);
			g.setColour (juce::Colours::orange);
			g.fillEllipse (inCentre.x - 5, inCentre.y - 5, 10, 10);
			// Label sits inside the node, left-aligned, clear of the pin dot
			g.setColour (juce::Colours::lightgrey);
			g.setFont (11.0f);
			g.drawText (chLabels[ch],
						(int) b.getX() + 10, (int) yPin - 7, 14, 14,
						juce::Justification::centredLeft);
		}
	}
}

void GraphEditorPanel2::drawConnection (juce::Graphics& g,
										 const GraphConnection& conn,
										 bool selected) const
{
	juce::Point<float> from, to;

	for (auto& p : pins)
		if (p.nodeID == conn.sourceNode && p.channel == conn.sourceChannel && p.isOutput)
			{ from = p.centre; break; }

	for (auto& p : pins)
		if (p.nodeID == conn.destNode && p.channel == conn.destChannel && !p.isOutput)
			{ to = p.centre; break; }

	if (from.isOrigin() && to.isOrigin()) return;

	const auto meta    = graph.getWireMetadata (conn);
	const auto& gs     = meta.gainStaging;
	const bool  active = gs.isActive();
	const bool  hasPair = meta.stereoGroupId >= 0;

	juce::Colour baseColour;
	if (selected)
	{
		baseColour = juce::Colours::cyan.brighter (0.4f);
	}
	else if (active)
	{
		// Mode-specific colours
		switch (gs.mode)
		{
			case GainStagingMode::RMSNormalize:  baseColour = juce::Colour (0xff2196f3); break;  // blue
			case GainStagingMode::PeakNormalize: baseColour = juce::Colour (0xffff9800); break;  // orange
			case GainStagingMode::SoftLimiter:   baseColour = juce::Colour (0xfff44336); break;  // red
			case GainStagingMode::FixedGain:     baseColour = juce::Colour (0xffbdbdbd); break;  // grey/white
			default:                             baseColour = juce::Colour (0xff00bcd4); break;
		}
	}
	else if (hasPair)
	{
		baseColour = juce::Colour (0xffffab40);  // amber — stereo paired, no gain staging
	}
	else
	{
		baseColour = juce::Colour (0xff00bcd4).withAlpha (0.85f);  // default teal
	}

	auto path = makeCurvedWire (from, to);

	// Active gain-staged wires get a subtle outer glow
	if (active && ! selected)
	{
		g.setColour (baseColour.withAlpha (0.22f));
		g.strokePath (path, juce::PathStrokeType (5.5f, juce::PathStrokeType::curved,
												   juce::PathStrokeType::rounded));
	}

	g.setColour (baseColour);
	g.strokePath (path, juce::PathStrokeType (selected ? 2.5f : 1.8f,
											   juce::PathStrokeType::curved,
											   juce::PathStrokeType::rounded));

	// Draw mode badge at midpoint of active gain-staged wires
	if (active)
	{
		auto mid = path.getPointAlongPath (path.getLength() * 0.5f);
		g.setColour (baseColour);
		g.fillEllipse (mid.x - 5.0f, mid.y - 5.0f, 10.0f, 10.0f);
		g.setColour (juce::Colours::white);
		g.setFont (juce::Font (7.0f, juce::Font::bold));

		juce::String badge;
		switch (gs.mode)
		{
			case GainStagingMode::RMSNormalize:  badge = "R"; break;
			case GainStagingMode::PeakNormalize: badge = "P"; break;
			case GainStagingMode::SoftLimiter:   badge = "L"; break;
			case GainStagingMode::FixedGain:     badge = "G"; break;
			default: break;
		}
		g.drawText (badge, (int) mid.x - 5, (int) mid.y - 5, 10, 10, juce::Justification::centred);
	}
}

juce::Path GraphEditorPanel2::makeCurvedWire (juce::Point<float> from,
											   juce::Point<float> to) const
{
	float dx = juce::jmax (50.0f, std::abs (to.x - from.x) * 0.5f);
	juce::Path p;
	p.startNewSubPath (from);
	p.cubicTo (from.x + dx, from.y,
			   to.x   - dx, to.y,
			   to.x,        to.y);
	return p;
}

//==============================================================================
juce::Point<float> GraphEditorPanel2::outputPinPos (const juce::Rectangle<float>& b, int ch) const
{
	return { b.getRight(), b.getY() + kPinRow + ch * 24.0f };
}

juce::Point<float> GraphEditorPanel2::inputPinPos (const juce::Rectangle<float>& b, int ch) const
{
	return { b.getX(), b.getY() + kPinRow + ch * 24.0f };
}

juce::String GraphEditorPanel2::nameForNode (juce::AudioProcessorGraph::NodeID id) const
{
	if (id == graph.getAudioInputNodeID())  return "Audio Input";
	if (id == graph.getAudioOutputNodeID()) return "Audio Output";

	for (auto& gn : graph.getNodes())
		if (gn.nodeID == id)
			return gn.displayName;

	return "Unknown";
}

bool GraphEditorPanel2::isIONode (juce::AudioProcessorGraph::NodeID id) const
{
	return id == graph.getAudioInputNodeID() || id == graph.getAudioOutputNodeID();
}

juce::Rectangle<float> GraphEditorPanel2::rectForNode (
	juce::AudioProcessorGraph::NodeID id) const
{
	for (auto& nr : nodeRects)
		if (nr.nodeID == id)
			return nr.bounds;
	return {};
}

const GraphEditorPanel2::PinLocation* GraphEditorPanel2::pinAt (juce::Point<float> pos) const
{
	for (auto& p : pins)
		if (p.centre.getDistanceFrom (pos) <= (float) kPinR)
			return &p;
	return nullptr;
}

bool GraphEditorPanel2::hitTestConnection (juce::Point<float> pos,
											GraphConnection&   outConn) const
{
	for (auto& conn : graph.getConnections())
	{
		juce::Point<float> from, to;
		for (auto& p : pins)
		{
			if (p.nodeID == conn.sourceNode && p.channel == conn.sourceChannel && p.isOutput)
				from = p.centre;
			if (p.nodeID == conn.destNode && p.channel == conn.destChannel && !p.isOutput)
				to = p.centre;
		}
		if (from.isOrigin() && to.isOrigin()) continue;

		// Sample points along the bezier and find minimum distance
		float dx = juce::jmax (50.0f, std::abs (to.x - from.x) * 0.5f);
		float minDist = 1e9f;
		for (int t = 0; t <= 20; ++t)
		{
			float u  = t / 20.0f;
			float u2 = u * u, u3 = u2 * u;
			float v  = 1.0f - u, v2 = v * v, v3 = v2 * v;

			juce::Point<float> cp1 { from.x + dx, from.y };
			juce::Point<float> cp2 { to.x - dx,   to.y   };

			float bx = v3 * from.x + 3 * v2 * u * cp1.x + 3 * v * u2 * cp2.x + u3 * to.x;
			float by = v3 * from.y + 3 * v2 * u * cp1.y + 3 * v * u2 * cp2.y + u3 * to.y;

			minDist = juce::jmin (minDist, pos.getDistanceFrom ({ bx, by }));
		}

		if (minDist < 8.0f)
		{
			outConn = conn;
			return true;
		}
	}
	return false;
}

//==============================================================================
void GraphEditorPanel2::mouseDown (const juce::MouseEvent& e)
{
	grabKeyboardFocus();
	auto pos = e.position;

	// Right-click → node context menu, wire context menu, or add-plugin menu on empty space
	if (e.mods.isRightButtonDown())
	{
		for (auto& nr : nodeRects)
		{
			if (nr.bounds.contains (pos))
			{
				if (isIONode (nr.nodeID)) return; // can't remove IO nodes
				const auto nodeID = nr.nodeID;
				juce::PopupMenu m;
				m.addItem (1, "Remove Plugin");
				m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (
					juce::Rectangle<int> ((int) getScreenX() + (int) pos.x,
										  (int) getScreenY() + (int) pos.y, 1, 1)),
					[this, nodeID] (int result)
					{
						if (result == 1)
							graph.removeNode (nodeID);
					});
				return;
			}
		}

		// Right-click on a wire → wire context menu
		GraphConnection hitConn;
		if (hitTestConnection (pos, hitConn))
		{
			auto screenPos = juce::Point<float> ((float) getScreenX() + pos.x,
			                                         (float) getScreenY() + pos.y);
			showWireContextMenu (hitConn, screenPos);
			return;
		}

		showAddPluginMenu (pos);
		return;
	}

	// Check pin click (start wire drag)
	if (auto* pin = pinAt (pos))
	{
		if (pin->isOutput)
		{
			draggingWire = true;
			wireSrcPin   = *pin;
			wireDragEnd  = pos;
			startTimer (30);
			return;
		}
	}

	// Check node click (start node drag)
	// Iterate in reverse so topmost node gets priority
	for (int i = (int) nodeRects.size() - 1; i >= 0; --i)
	{
		if (nodeRects[i].bounds.contains (pos))
		{
			draggingNode = true;
			dragNodeID   = nodeRects[i].nodeID;
			dragOffset   = pos - nodeRects[i].bounds.getTopLeft();
			connectionSelected = false;
			repaint();
			return;
		}
	}

	// Check connection click
	GraphConnection hit;
	if (hitTestConnection (pos, hit))
	{
		connectionSelected = true;
		selectedConnection = hit;
		repaint();
		return;
	}

	connectionSelected = false;
	repaint();
}

void GraphEditorPanel2::mouseDrag (const juce::MouseEvent& e)
{
	auto pos = e.position;

	if (draggingWire)
	{
		wireDragEnd = pos;
		return; // timer repaints
	}

	if (draggingNode)
	{
		auto newTopLeft = pos - dragOffset;

		// Keep node inside panel
		newTopLeft.x = juce::jlimit (0.0f, (float) getWidth()  - kNodeW, newTopLeft.x);
		newTopLeft.y = juce::jlimit (0.0f, (float) getHeight() - kNodeH, newTopLeft.y);

		graph.setNodePosition (dragNodeID, newTopLeft);
		rebuildLayout();
		repaint();
	}
}

void GraphEditorPanel2::mouseUp (const juce::MouseEvent& e)
{
	if (draggingWire)
	{
		stopTimer();
		draggingWire = false;

		// Check if we dropped on an input pin
		if (auto* pin = pinAt (e.position))
		{
			if (!pin->isOutput && pin->nodeID != wireSrcPin.nodeID)
			{
				GraphConnection c;
				c.sourceNode    = wireSrcPin.nodeID;
				c.sourceChannel = wireSrcPin.channel;
				c.destNode      = pin->nodeID;
				c.destChannel   = pin->channel;
				graph.addConnectionWithStereoPair (c);
			}
		}
		repaint();
	}

	draggingNode = false;
}

void GraphEditorPanel2::mouseDoubleClick (const juce::MouseEvent& e)
{
	auto pos = e.position;
	for (auto& nr : nodeRects)
	{
		if (nr.bounds.contains (pos) && !isIONode (nr.nodeID))
		{
			openPluginWindow (nr.nodeID);
			return;
		}
	}
}

bool GraphEditorPanel2::keyPressed (const juce::KeyPress& key)
{
	if (connectionSelected &&
		(key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey))
	{
		graph.removeConnection (selectedConnection);
		connectionSelected = false;
		return true;
	}
	return false;
}

//==============================================================================
void GraphEditorPanel2::openPluginWindow (juce::AudioProcessorGraph::NodeID nodeID)
{
	if (onOpenPluginEditor)
		if (auto* node = graph.getNodeForID (nodeID))
			onOpenPluginEditor (node);
}

//==============================================================================
void GraphEditorPanel2::showAddPluginMenu (juce::Point<float> position)
{
	auto allTypes = knownPlugins.getTypes();
	if (allTypes.isEmpty()) return;

	auto authorizedUadNames = loadUadAuthorizedCoreNames_G();

	juce::Array<juce::PluginDescription> originalTypes, displayTypes;

	for (const auto& desc : allTypes)
	{
		bool isUad = desc.manufacturerName.containsIgnoreCase ("Universal Audio");
		if (isUad && authorizedUadNames.size() > 0)
			if (! isUadPluginAuthorized_G (desc.name, authorizedUadNames))
				continue;

		originalTypes.add (desc);
		auto displayCopy = desc;
		if (isUad)
		{
			if (displayCopy.name.startsWithIgnoreCase ("UADx "))
				displayCopy.name = displayCopy.name.substring (5);
			else if (displayCopy.name.startsWithIgnoreCase ("UAD "))
				displayCopy.name = displayCopy.name.substring (4);
		}
		displayTypes.add (displayCopy);
	}

	juce::PopupMenu menu;
	juce::KnownPluginList::addToMenu (menu, displayTypes, juce::KnownPluginList::sortByManufacturer);

	menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (
		juce::Rectangle<int> ((int) getScreenX() + (int) position.x,
							  (int) getScreenY() + (int) position.y, 1, 1)),
		[this, position, originalTypes, displayTypes] (int result)
		{
			if (result <= 0) return;

			int idx = juce::KnownPluginList::getIndexChosenByMenu (displayTypes, result);
			if (idx < 0 || idx >= originalTypes.size()) return;

			const auto& originalDesc = originalTypes.getReference (idx);
			const auto& displayDesc  = displayTypes .getReference (idx);

			juce::String err;
			if (auto instance = formatManager.createPluginInstance (
					originalDesc, 44100.0, 512, err))
			{
				juce::String displayName = displayDesc.name
					.upToFirstOccurrenceOf (":", false, false).trim();
				graph.addPlugin (std::move (instance), originalDesc, displayName, position);
			}
			else
			{
				juce::AlertWindow::showMessageBoxAsync (
					juce::MessageBoxIconType::WarningIcon,
					"Could not load plugin", err);
			}
		});
}

//==============================================================================
void GraphEditorPanel2::showWireContextMenu (const GraphConnection& conn, juce::Point<float> screenPos)
{
	const auto meta = graph.getWireMetadata (conn);
	const auto& gs  = meta.gainStaging;

	// ---- Gain Staging submenu -----------------------------------------------
	// Quick presets
	juce::PopupMenu gainMenu;
	gainMenu.addItem (100, "Off",        true, ! gs.enabled || gs.mode == GainStagingMode::Off);
	gainMenu.addSeparator();
	gainMenu.addItem (101, "-18 dB RMS (default)", true,
		gs.enabled && gs.mode == GainStagingMode::RMSNormalize && gs.targetLevelDb == -18.0f);
	gainMenu.addItem (102, "-12 dB RMS",  true,
		gs.enabled && gs.mode == GainStagingMode::RMSNormalize && gs.targetLevelDb == -12.0f);
	gainMenu.addItem (103, "-6 dB RMS",   true,
		gs.enabled && gs.mode == GainStagingMode::RMSNormalize && gs.targetLevelDb == -6.0f);
	gainMenu.addItem (104, "Peak Normalize", true,
		gs.enabled && gs.mode == GainStagingMode::PeakNormalize);
	gainMenu.addItem (105, "Soft Limiter",   true,
		gs.enabled && gs.mode == GainStagingMode::SoftLimiter);

	// ---- Advanced submenu ---------------------------------------------------
	juce::PopupMenu stereoMenu;
	stereoMenu.addItem (200, "Linked",      true, gs.stereoMode == GainStagingStereoMode::Linked);
	stereoMenu.addItem (201, "Independent", true, gs.stereoMode == GainStagingStereoMode::Independent);

	juce::PopupMenu posMenu;
	posMenu.addItem (210, "Pre-Plugin",  true, gs.applyPosition == GainStagingApplyPosition::PrePlugin);
	posMenu.addItem (211, "Post-Plugin", true, gs.applyPosition == GainStagingApplyPosition::PostPlugin);

	juce::PopupMenu trimMenu;
	trimMenu.addItem (220, "+6 dB",   true, gs.gainOffsetDb ==  6.0f);
	trimMenu.addItem (221, "+3 dB",   true, gs.gainOffsetDb ==  3.0f);
	trimMenu.addItem (222, "0 dB",    true, gs.gainOffsetDb ==  0.0f);
	trimMenu.addItem (223, "-3 dB",   true, gs.gainOffsetDb == -3.0f);
	trimMenu.addItem (224, "-6 dB",   true, gs.gainOffsetDb == -6.0f);

	juce::PopupMenu advMenu;
	advMenu.addSubMenu ("Stereo Mode",    stereoMenu);
	advMenu.addSubMenu ("Apply Position", posMenu);
	advMenu.addSubMenu ("Manual Gain Trim", trimMenu);

	// ---- Root menu ----------------------------------------------------------
	juce::PopupMenu m;
	m.addItem (1, "Remove Wire");
	m.addSeparator();
	m.addSubMenu ("Gain Staging", gainMenu);
	m.addSubMenu ("Advanced",     advMenu);

	const GraphConnection connCopy = conn;
	m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (juce::Rectangle<int> ((int)screenPos.x, (int)screenPos.y, 1, 1)),
		[this, connCopy] (int result)
		{
			if (result == 0) return;

			if (result == 1)
			{
				if (connectionSelected && selectedConnection == connCopy)
					connectionSelected = false;
				graph.removeConnection (connCopy);
				return;
			}

			auto updated = graph.getWireMetadata (connCopy);
			auto& gs2    = updated.gainStaging;

			// Quick gain presets
			if (result == 100) { gs2.enabled = false;  gs2.mode = GainStagingMode::Off; }
			if (result == 101) { gs2.enabled = true; gs2.mode = GainStagingMode::RMSNormalize;  gs2.targetLevelDb = -18.0f; }
			if (result == 102) { gs2.enabled = true; gs2.mode = GainStagingMode::RMSNormalize;  gs2.targetLevelDb = -12.0f; }
			if (result == 103) { gs2.enabled = true; gs2.mode = GainStagingMode::RMSNormalize;  gs2.targetLevelDb =  -6.0f; }
			if (result == 104) { gs2.enabled = true; gs2.mode = GainStagingMode::PeakNormalize; }
			if (result == 105) { gs2.enabled = true; gs2.mode = GainStagingMode::SoftLimiter;   }

			// Stereo mode
			if (result == 200) gs2.stereoMode = GainStagingStereoMode::Linked;
			if (result == 201) gs2.stereoMode = GainStagingStereoMode::Independent;

			// Apply position
			if (result == 210) gs2.applyPosition = GainStagingApplyPosition::PrePlugin;
			if (result == 211) gs2.applyPosition = GainStagingApplyPosition::PostPlugin;

			// Manual trim
			if (result == 220) gs2.gainOffsetDb =  6.0f;
			if (result == 221) gs2.gainOffsetDb =  3.0f;
			if (result == 222) gs2.gainOffsetDb =  0.0f;
			if (result == 223) gs2.gainOffsetDb = -3.0f;
			if (result == 224) gs2.gainOffsetDb = -6.0f;

			graph.setWireMetadata (connCopy, updated);

			// Apply gain settings to the stereo partner wire only if both wires share
			// the same source node AND the same destination node (true stereo pair).
			// If the wires fan out to different destinations, leave partner untouched.
			BULK_LOG ("GainStaging: clicked wire stereoGroupId=" + juce::String (updated.stereoGroupId)
				+ " src=" + juce::String (connCopy.sourceNode.uid)
				+ " ch=" + juce::String (connCopy.sourceChannel)
				+ " dst=" + juce::String (connCopy.destNode.uid));

			if (updated.stereoGroupId >= 0)
			{
				for (auto& c : graph.getConnections())
				{
					if (c == connCopy) continue;
					auto partnerMeta = graph.getWireMetadata (c);
					BULK_LOG ("  candidate wire src=" + juce::String (c.sourceNode.uid)
						+ " ch=" + juce::String (c.sourceChannel)
						+ " dst=" + juce::String (c.destNode.uid)
						+ " stereoGroupId=" + juce::String (partnerMeta.stereoGroupId));
					if (partnerMeta.stereoGroupId != updated.stereoGroupId) continue;

					const bool sameSource = (c.sourceNode == connCopy.sourceNode);
					const bool sameDest   = (c.destNode   == connCopy.destNode);

					if (sameSource && sameDest)
					{
						partnerMeta.gainStaging = updated.gainStaging;
						graph.setWireMetadata (c, partnerMeta);
						BULK_LOG ("  -> propagated gain to partner wire ch=" + juce::String (c.sourceChannel));
					}
				}
			}

			repaint();
		});
}

//==============================================================================
void GraphEditorPanel2::resized()
{
	rebuildLayout();
}
