/*
  ==============================================================================
	PluginChain.cpp
  ==============================================================================
*/

#include "PluginChain.h"

//==============================================================================
PluginChain::PluginChain() = default;
PluginChain::~PluginChain() { releaseResources(); }

//==============================================================================
int PluginChain::getNumPlugins() const
{
	return (int) entries.size();
}

const PluginChainSlot& PluginChain::getSlot (int index) const
{
	return entries[(size_t) index].slot;
}

PluginChainSlot& PluginChain::getSlot (int index)
{
	return entries[(size_t) index].slot;
}

AudioPluginInstance* PluginChain::getPluginInstance (int index) const
{
	if (index < 0 || index >= (int) entries.size())
		return nullptr;
	return entries[(size_t) index].instance.get();
}

void PluginChain::addPlugin (std::unique_ptr<AudioPluginInstance> instance,
							  PluginChainSlot slotInfo)
{
	jassert (instance != nullptr);

	if (slotInfo.savedState.getSize() > 0)
		instance->setStateInformation (slotInfo.savedState.getData(),
									   (int) slotInfo.savedState.getSize());

	Entry e;
	e.instance = std::move (instance);
	e.slot     = std::move (slotInfo);
	entries.push_back (std::move (e));

	applyStaticParameters ((int) entries.size() - 1);
	notifyChanged();
}

void PluginChain::removePlugin (int index)
{
	if (index < 0 || index >= (int) entries.size())
		return;

	entries[(size_t) index].instance->releaseResources();
	entries.erase (entries.begin() + index);
	notifyChanged();
}

void PluginChain::movePlugin (int fromIndex, int toIndex)
{
	if (fromIndex == toIndex)
		return;
	if (fromIndex < 0 || fromIndex >= (int) entries.size()) return;
	if (toIndex   < 0 || toIndex   >= (int) entries.size()) return;

	auto entry = std::move (entries[(size_t) fromIndex]);
	entries.erase (entries.begin() + fromIndex);
	entries.insert (entries.begin() + toIndex, std::move (entry));
	notifyChanged();
}

void PluginChain::clear()
{
	releaseResources();
	entries.clear();
	notifyChanged();
}

//==============================================================================
void PluginChain::prepareToPlay (double sampleRate, int maxBlockSize)
{
	currentSampleRate = sampleRate;
	currentBlockSize  = maxBlockSize;
	isPrepared        = true;

	for (auto& e : entries)
		e.instance->prepareToPlay (sampleRate, maxBlockSize);
}

void PluginChain::releaseResources()
{
	if (isPrepared)
	{
		for (auto& e : entries)
			e.instance->releaseResources();

		isPrepared = false;
	}
}

void PluginChain::reset()
{
	for (auto& e : entries)
		e.instance->reset();
}

void PluginChain::processBlock (AudioBuffer<float>& buffer, MidiBuffer& midi)
{
	if (! isPrepared) return; // called before prepareToPlay or after releaseResources

	const int bufChannels = buffer.getNumChannels();

	for (auto& e : entries)
	{
		auto* plugin = e.instance.get();
		const int pluginIns  = plugin->getTotalNumInputChannels();
		const int pluginOuts = plugin->getTotalNumOutputChannels();
		const int pluginCh   = jmax (pluginIns, pluginOuts);

		if (pluginCh <= bufChannels)
		{
			// Plugin fits within our buffer — process directly
			plugin->processBlock (buffer, midi);
		}
		else
		{
			// Plugin needs more channels than the source file has.
			// Wrap in a wider scratch buffer (extra channels are silent).
			AudioBuffer<float> scratch (pluginCh, buffer.getNumSamples());
			scratch.clear();
			for (int ch = 0; ch < bufChannels; ++ch)
				scratch.copyFrom (ch, 0, buffer, ch, 0, buffer.getNumSamples());

			plugin->processBlock (scratch, midi);

			for (int ch = 0; ch < bufChannels; ++ch)
				buffer.copyFrom (ch, 0, scratch, ch, 0, buffer.getNumSamples());
		}
	}
}

int PluginChain::getTotalLatencySamples() const
{
	int total = 0;
	for (auto& e : entries)
		total += e.instance->getLatencySamples();
	return total;
}

double PluginChain::getMaxTailLengthSeconds() const
{
	double maxTail = 0.0;
	for (auto& e : entries)
		maxTail = jmax (maxTail, e.instance->getTailLengthSeconds());
	return maxTail;
}

//==============================================================================
void PluginChain::applyStaticParameters (int entryIndex)
{
	auto& e = entries[(size_t) entryIndex];
	auto* params = &e.instance->getParameters();

	for (auto& [idx, val] : e.slot.parameterValues)
	{
		if (idx >= 0 && idx < params->size())
			(*params)[idx]->setValue (val);
	}
}

void PluginChain::notifyChanged()
{
	listeners.call ([] (Listener& l) { l.chainChanged(); });
}

//==============================================================================
std::unique_ptr<XmlElement> PluginChain::createXml() const
{
	auto xml = std::make_unique<XmlElement> ("PluginChain");

	for (auto& e : entries)
		xml->addChildElement (e.slot.toXml().release());

	return xml;
}

void PluginChain::restoreFromXml (const XmlElement&         xml,
								   AudioPluginFormatManager& formatManager,
								   KnownPluginList&          /*knownPlugins*/)
{
	clear();

	for (auto* slotXml : xml.getChildIterator())
	{
		if (slotXml->getTagName() != "Slot")
			continue;

		auto slot = PluginChainSlot::fromXml (*slotXml);

		String errorMessage;
		auto instance = formatManager.createPluginInstance (
			slot.description, currentSampleRate, currentBlockSize, errorMessage);

		if (instance == nullptr)
		{
			DBG ("PluginChain::restoreFromXml – failed to load: "
				 + slot.description.name + " – " + errorMessage);
			continue;
		}

		addPlugin (std::move (instance), std::move (slot));
	}
}
