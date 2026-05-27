/*
  ==============================================================================
	PluginChain.h
	A linear ordered chain of VST3/AU plugin instances processed offline.
	Wraps AudioProcessorGraph internally for automatic latency compensation.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

//==============================================================================
/**
	Holds the description of one plugin slot in the chain plus its saved state
	and a static parameter snapshot (paramIndex -> normalised 0..1 value).
*/
struct PluginChainSlot
{
	PluginDescription description;
	MemoryBlock       savedState;                          // plugin preset state bytes
	std::map<int, float> parameterValues;                  // static param snapshot
	String            displayName;                         // user-visible label

	std::unique_ptr<XmlElement> toXml() const
	{
		auto xml = std::make_unique<XmlElement> ("Slot");
		xml->setAttribute ("displayName", displayName);
		xml->addChildElement (description.createXml().release());

		if (savedState.getSize() > 0)
		{
			auto* stateEl = xml->createNewChildElement ("State");
			stateEl->addTextElement (savedState.toBase64Encoding());
		}

		auto* paramsEl = xml->createNewChildElement ("Params");
		for (auto& [idx, val] : parameterValues)
		{
			auto* p = paramsEl->createNewChildElement ("P");
			p->setAttribute ("i", idx);
			p->setAttribute ("v", val);
		}
		return xml;
	}

	static PluginChainSlot fromXml (const XmlElement& xml)
	{
		PluginChainSlot slot;
		slot.displayName = xml.getStringAttribute ("displayName");

		if (auto* descXml = xml.getChildByName ("PLUGIN"))
			slot.description.loadFromXml (*descXml);

		if (auto* stateEl = xml.getChildByName ("State"))
		{
			if (auto* text = stateEl->getFirstChildElement())
				slot.savedState.fromBase64Encoding (text->getText());
		}

		if (auto* paramsEl = xml.getChildByName ("Params"))
		{
			for (auto* p : paramsEl->getChildIterator())
				slot.parameterValues[p->getIntAttribute ("i")] = (float) p->getDoubleAttribute ("v");
		}
		return slot;
	}
};

//==============================================================================
/**
	A linear chain of audio plugins processed in series.

	Usage:
	  1. addPlugin() / removePlugin() to build the chain
	  2. prepareToPlay() once before rendering
	  3. processBlock() per audio block
	  4. reset() when switching files
*/
class PluginChain
{
public:
	//==========================================================================
	PluginChain();
	~PluginChain();

	//==========================================================================
	// Slot management (call before prepareToPlay)
	int  getNumPlugins() const;
	const PluginChainSlot& getSlot (int index) const;
	PluginChainSlot&       getSlot (int index);

	/** Appends a pre-instantiated plugin. Takes ownership. */
	void addPlugin (std::unique_ptr<AudioPluginInstance> instance,
					PluginChainSlot                       slotInfo);

	/** Removes the plugin at index. Must call prepareToPlay again after. */
	void removePlugin (int index);

	/** Moves a plugin from one index to another. */
	void movePlugin (int fromIndex, int toIndex);

	/** Removes all plugins. */
	void clear();

	/** Returns the raw AudioPluginInstance* for parameter editing (may be null). */
	AudioPluginInstance* getPluginInstance (int index) const;

	//==========================================================================
	// Rendering API
	void prepareToPlay (double sampleRate, int maxBlockSize);
	void releaseResources();
	void reset();

	/** Process a block in-place. Buffer must have at least 2 channels.
		Returns the total latency in samples introduced by all plugins. */
	void processBlock (AudioBuffer<float>& buffer, MidiBuffer& midi);

	double getSampleRate()   const { return currentSampleRate; }
	int    getBlockSize()    const { return currentBlockSize; }
	int    getTotalLatencySamples() const;

	/** Returns the maximum tail length (seconds) across all plugins. */
	double getMaxTailLengthSeconds() const;

	//==========================================================================
	// State persistence
	std::unique_ptr<XmlElement> createXml() const;
	void restoreFromXml (const XmlElement& xml,
						 AudioPluginFormatManager& formatManager,
						 KnownPluginList& knownPlugins);

	//==========================================================================
	/** Listener notified when the chain structure changes. */
	struct Listener
	{
		virtual ~Listener() = default;
		virtual void chainChanged() = 0;
	};
	void addListener    (Listener* l) { listeners.add (l); }
	void removeListener (Listener* l) { listeners.remove (l); }

private:
	//==========================================================================
	struct Entry
	{
		std::unique_ptr<AudioPluginInstance> instance;
		PluginChainSlot                      slot;
	};

	std::vector<Entry> entries;

	double currentSampleRate = 44100.0;
	int    currentBlockSize  = 512;
	bool   isPrepared        = false;

	ListenerList<Listener> listeners;

	void applyStaticParameters (int entryIndex);
	void notifyChanged();

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginChain)
};
