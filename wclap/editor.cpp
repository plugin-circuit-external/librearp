/*
    LibreArp's editor as ui.wasm.

    The original editor runs on the original's processor, which never processes audio here. The kit's bridge carries the parameters. The
    rest is the glue in this file, see sync.h: receiveFrame() brings the pattern and what the engine tells its editor, sendEdits() finds what
    the editor has changed.

    The exports at the end are called from webclap-ui.js.
*/

#include <emscripten.h>

#include <wclap_juce/editor.h>
#include <wclap_juce/editor_bridge.h>

#include "editor/MainEditor.h"
#include "sync.h"

EM_JS (void, wclap_js_send, (const void* data, int size), {
    const host = Module["webclapHost"];
    if (host && host.send) host.send (HEAPU8.slice (data, data + size));
});

namespace
{
using namespace librearp_sync;

/** Doesn't play. */
struct StandIn final : LibreArp
{
    void setStateInformation (const void*, int) override {} // the module sends the data itself, so that edits on their way don't get lost
};

/** The plugin's window: the GUI scale is a transform on the editor, the window takes the scaled size. */
struct Window final : juce::Component, private juce::ComponentListener
{
    explicit Window (juce::AudioProcessorEditor* e) : editor (e)
    {
        addAndMakeVisible (*editor);
        editor->addComponentListener (this);
        fit();
    }

    ~Window() override { editor->removeComponentListener (this); }

    void fit()
    {
        editor->setTopLeftPosition (0, 0);
        const auto bounds = editor->getBoundsInParent();
        setSize (bounds.getRight(), bounds.getBottom());
    }

    void componentMovedOrResized (juce::Component&, bool, bool) override { fit(); }

    MainEditor& get() const { return static_cast<MainEditor&> (*editor); }

    std::unique_ptr<juce::AudioProcessorEditor> editor;
};

struct App
{
    std::unique_ptr<juce::ScopedJuceInitialiser_GUI> juce;
    std::unique_ptr<StandIn> processor;
    std::unique_ptr<juce::webclap::ProcessorBridge> bridge;
    std::unique_ptr<Window> window;

    State known; // what the module has
    Settings knownSettings {};
    uint32_t generation = 0; // of the module's data, 0: none yet
    bool settingsReceived = false, outdated = false; // outdated: the editor must be made again

    double now = 0.0, startTime = -1.0, lastStatus = 0.0, lastPing = 0.0; // ms, of the page's frames
    int lastWidth = 0, lastHeight = 0;
    float shownScale = 1.0f;
    double pixelRatio = 1.0;
};

App* app = nullptr;

void sendToHost (const void* data, size_t size) { wclap_js_send (data, (int) size); }

//==============================================================================
void createWindow()
{
    auto& p = *app->processor;

    if (app->window != nullptr)
    {
        p.editorBeingDeleted (app->window->editor.get()); // as a plugin wrapper does
        app->window.reset();
    }

    app->window = std::make_unique<Window> (p.createEditorIfNeeded());
    app->window->fit(); // it takes its scale when it gets visible
    app->shownScale = p.getGlobals().getGuiScaleFactor();
    app->lastWidth = app->window->getWidth();
    app->lastHeight = app->window->getHeight();
    juce::webclap::setDesktop (app->lastWidth, app->lastHeight, app->pixelRatio);

    app->window->addToDesktop (0);
    app->window->setVisible (true);
    app->bridge->sendResize (app->lastWidth, app->lastHeight);
}

void followSize()
{
    // AudioProcessorEditor::setScaleFactor changes the transform without moving or resizing the editor
    if (const auto scale = app->processor->getGlobals().getGuiScaleFactor(); scale != app->shownScale)
    {
        app->shownScale = scale;
        app->window->fit();
    }

    const auto width = app->window->getWidth(), height = app->window->getHeight();
    if (width == app->lastWidth && height == app->lastHeight)
        return;

    app->lastWidth = width;
    app->lastHeight = height;
    app->bridge->sendResize (width, height);
}

//==============================================================================
void receiveFrame (juce::uint8 type, const juce::uint8* payload, size_t size)
{
    auto& p = *app->processor;
    std::span<const uint8_t> bytes (payload, size);

    if (type == kData)
    {
        State state;
        if (uint32_t generation = 0; state.fromFrame (bytes, generation))
        {
            LibreArpSync::setState (p, state);
            LibreArpSync::takeStop (p); // the module has done it
            app->known = LibreArpSync::getState (p);
            app->generation = generation;
            if (app->window != nullptr)
                app->window->get().patternReplaced();
        }
    }
    else if (type == kSettings)
    {
        if (Settings settings {}; take (bytes, settings))
        {
            LibreArpSync::setSettings (p, settings);
            p.getGlobals().forceSave(); // the editor reads the file when it opens
            app->knownSettings = LibreArpSync::getSettings (p);
            app->settingsReceived = true;
            app->outdated = app->window != nullptr; // it came late: the host has only now started the module
        }
    }
    else if (type == kStatus)
    {
        if (Status status {}; take (bytes, status))
        {
            LibreArpSync::setStatus (p, status);
            app->lastStatus = app->now;
        }
    }
}

//==============================================================================
void sendEdits()
{
    if (app->generation == 0)
        return;

    auto& p = *app->processor;
    if (auto state = LibreArpSync::getState (p); state != app->known)
    {
        const auto frame = state.toFrame (app->generation);
        app->bridge->sendPluginFrame (kEdit, frame.data(), frame.size());
        app->known = std::move (state);
    }

    if (const auto stop = LibreArpSync::takeStop (p); stop >= 0)
    {
        const auto withOffset = (uint8_t) stop;
        app->bridge->sendPluginFrame (kStop, &withOffset, sizeof (withOffset));
    }

    if (const auto settings = LibreArpSync::getSettings (p); app->settingsReceived && settings != app->knownSettings)
    {
        app->knownSettings = settings;
        app->bridge->sendPluginFrame (kSettings, &settings, sizeof (settings));
    }
}

void keepInTouch()
{
    if (app->now - juce::jmax (app->lastStatus, app->lastPing) > 200.0)
    {
        app->bridge->sendPluginFrame (kPing, nullptr, 0);
        app->lastPing = app->now;
    }
}
} // namespace

extern "C"
{
EMSCRIPTEN_KEEPALIVE void wclap_ui_set_screen (int width, int height)
{
    juce::webclap::setScreenSize (width, height);
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_init (double pixelRatio)
{
    if (app != nullptr)
        return 1;

    app = new App();
    app->pixelRatio = pixelRatio;
    juce::webclap::setDesktop (16, 16, pixelRatio);

    app->juce = std::make_unique<juce::ScopedJuceInitialiser_GUI>();
    app->processor = std::make_unique<StandIn>();
    app->bridge = std::make_unique<juce::webclap::ProcessorBridge> (*app->processor, sendToHost);
    app->bridge->sendStateChange = [] { return true; }; // sendEdits() does it
    app->bridge->onPluginFrame = receiveFrame;
    app->bridge->sendHello();
    return 1;
}

/** Returns the number of dirty rectangles to copy to the canvas. */
EMSCRIPTEN_KEEPALIVE int wclap_ui_frame (double timeMs)
{
    if (app == nullptr)
        return 0;

    app->now = timeMs;
    if (app->startTime < 0)
        app->startTime = timeMs;

    // Without an answer from the module after a second, it shows the defaults
    if (app->window == nullptr)
    {
        if ((app->bridge->getSnapshotsReceived() > 0 && app->settingsReceived && app->generation != 0) || timeMs - app->startTime > 1000.0)
            createWindow();
    }
    else if (std::exchange (app->outdated, false))
    {
        createWindow();
    }

    if (app->window != nullptr)
        app->window->get().handleAsyncUpdate(); // the original's processor asks for it in every block

    const auto changed = juce::webclap::tick (timeMs);

    if (app->window != nullptr)
    {
        followSize();
        sendEdits();
    }
    keepInTouch();

    app->bridge->flush();
    return changed ? (int) juce::webclap::getDirtyRects().size() : 0;
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_set_desktop (int width, int height, double pixelRatio)
{
    if (app != nullptr)
        app->pixelRatio = pixelRatio;

    juce::webclap::setDesktop (width, height, pixelRatio);
}

EMSCRIPTEN_KEEPALIVE const uint8_t* wclap_ui_framebuffer() { return juce::webclap::getFramebuffer(); }
EMSCRIPTEN_KEEPALIVE int wclap_ui_framebuffer_width()      { return juce::webclap::getFramebufferWidth(); }
EMSCRIPTEN_KEEPALIVE int wclap_ui_framebuffer_height()     { return juce::webclap::getFramebufferHeight(); }

/** x, y, width, height per rectangle, physical pixels. */
EMSCRIPTEN_KEEPALIVE const int* wclap_ui_dirty_rects()
{
    return reinterpret_cast<const int*> (juce::webclap::getDirtyRects().data());
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_mouse (int type, float x, float y, int buttons, int modifiers)
{
    juce::webclap::mouse ((juce::webclap::MouseEventType) type, x, y, buttons, modifiers);
    if (app != nullptr && app->window != nullptr)
        sendEdits();
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_wheel (float x, float y, float deltaX, float deltaY, int isSmooth, int modifiers)
{
    return juce::webclap::wheel (x, y, deltaX, deltaY, isSmooth != 0, modifiers) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_key (int isDown, int keyCode, int textCharacter, int modifiers)
{
    const auto used = juce::webclap::key (isDown != 0, keyCode, (juce::juce_wchar) textCharacter, modifiers);
    if (app != nullptr && app->window != nullptr)
        sendEdits();
    return used ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_focus (int hasFocus) { juce::webclap::focus (hasFocus != 0); }

EMSCRIPTEN_KEEPALIVE void wclap_ui_clipboard (const char* utf8)
{
    juce::webclap::setClipboardText (juce::String::fromUTF8 (utf8));
}

/** A protocol frame from the DSP side (relayed by the host). */
EMSCRIPTEN_KEEPALIVE void wclap_ui_receive (const uint8_t* data, int size)
{
    if (app != nullptr)
        app->bridge->receive (data, (size_t) size);
}

/** Parameter list as JSON, for test hosts that have no DSP module to ask. Not part of the protocol. */
EMSCRIPTEN_KEEPALIVE const char* wclap_ui_describe()
{
    static std::string json;

    if (app == nullptr)
        return "[]";

    juce::Array<juce::var> list;

    for (auto* parameter : app->processor->getParameters())
    {
        auto* object = new juce::DynamicObject();
        object->setProperty ("id", (juce::int64) juce::webclap::ProcessorBridge::clapIdFor (*parameter));
        object->setProperty ("name", parameter->getName (64));
        object->setProperty ("value", parameter->getValue());
        object->setProperty ("text", parameter->getCurrentValueAsText());
        list.add (juce::var (object));
    }

    json = juce::JSON::toString (juce::var (list), true).toStdString();
    return json.c_str();
}

/** Display text for a normalised value, for the same test hosts. */
EMSCRIPTEN_KEEPALIVE const char* wclap_ui_value_text (uint32_t clapId, double value)
{
    static std::string text;

    if (app == nullptr)
        return "";

    if (auto* parameter = app->bridge->findParameter (clapId))
        text = parameter->getText ((float) value, 32).toStdString();
    else
        text.clear();

    return text.c_str();
}
}
