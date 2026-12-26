/*
    LibreArp as module.wasm: the original's processor, wrapped by the kit's plugin.cpp. LIBREARP_HEADLESS leaves out the editor, which is
    ui.wasm (editor.cpp). sync.h lists what the two exchange.
*/

#include "sync.h"

#include <wclap_juce/plugin.h>

#include <clap/plugin-features.h>

#include <atomic>

namespace
{
using namespace librearp_sync;

/** Runs on the main thread, while the audio thread may be processing. */
struct Page final : wclap_juce::PageExtension
{
    void receive (juce::AudioProcessor& processor, std::uint8_t type, const void* payload, std::size_t size) override
    {
        auto& p = static_cast<LibreArp&> (processor);
        std::span<const uint8_t> bytes (static_cast<const uint8_t*> (payload), size);

        if (type == kEdit)
        {
            noticeLoadedState (p);
            State state;
            if (uint32_t from = 0; state.fromFrame (bytes, from) && from == generation)
            {
                const auto old = LibreArpSync::getState (p);
                if (state.notes != old.notes || state.session != old.session)
                    pageEditedState = true;
                LibreArpSync::setState (p, state);
            }
        }
        else if (type == kStop)
        {
            if (uint8_t withOffset = 0; take (bytes, withOffset))
            {
                if (withOffset != 0)
                {
                    p.resetPatternOffset();
                    pageEditedState = true;
                }
                p.stopAll();
            }
        }
        else if (type == kSettings)
        {
            if (Settings settings {}; take (bytes, settings))
            {
                LibreArpSync::setSettings (p, settings);
                lastSettings = juce::Time::getMillisecondCounter();
                saveSettings = true;
            }
        }
        else if (type == kPing)
        {
            // Without audio, nothing else gives the page its answer. The kit runs update() after this, the latency is always 0
            processor.updateHostDisplay (juce::AudioProcessor::ChangeDetails().withLatencyChanged (true));
        }
    }

    void opened() override { justOpened = needsData = true; }

    void update (juce::AudioProcessor& processor, const Sender& send) override
    {
        auto& p = static_cast<LibreArp&> (processor);
        noticeLoadedState (p);

        if (std::exchange (justOpened, false))
        {
            // Another LibreArp may have changed them, and the original reads them whenever an editor opens
            auto& globals = p.getGlobals();
            if (saveSettings.exchange (false))
                globals.save();
            else if (globals.getSettingsFile().existsAsFile())
                globals.load();
            const auto settings = LibreArpSync::getSettings (p);
            send (kSettings, &settings, sizeof (settings));
        }

        const auto status = LibreArpSync::getStatus (p);
        send (kStatus, &status, sizeof (status)); // also unchanged: the page has to know that somebody is there

        if (std::exchange (needsData, false))
        {
            const auto frame = LibreArpSync::getState (p).toFrame (generation);
            send (kData, frame.data(), frame.size());
        }
    }

    bool needsMainThread (juce::AudioProcessor&) const noexcept override { return saveSettings; }

    void runMainThread (juce::AudioProcessor& processor) override
    {
        if (saveSettings && juce::Time::getMillisecondCounter() - lastSettings > 1000)
        {
            saveSettings = false;
            static_cast<LibreArp&> (processor).getGlobals().save();
        }
    }

private:
    void noticeLoadedState (LibreArp& p)
    {
        if (const auto loaded = p.numStatesLoaded.load(); loaded != numStatesLoaded)
        {
            numStatesLoaded = loaded;
            ++generation;
            needsData = true;
        }
    }

    uint32_t generation = 1, numStatesLoaded = 0;
    juce::uint32 lastSettings = 0;
    std::atomic<bool> saveSettings { false };
    bool justOpened = false, needsData = false;
};
} // namespace

std::unique_ptr<wclap_juce::PageExtension> wclap_juce::createPageExtension() { return std::make_unique<Page>(); }

const wclap_juce::PluginInfo& wclap_juce::getPluginInfo()
{
    static const char* const features[] = { CLAP_PLUGIN_FEATURE_NOTE_EFFECT, "arpeggiator", nullptr };

    static const PluginInfo info {
        "io.gitlab.librearp.librearp",
        "LibreArp",
        "The LibreArp contributors",
        "https://librearp.gitlab.io",
        JucePlugin_VersionString,
        "Pattern-based arpeggio generator",
        features,
        "/ui/index.html",
        EditorState::DEFAULT_WIDTH,
        EditorState::DEFAULT_HEIGHT
    };

    return info;
}
