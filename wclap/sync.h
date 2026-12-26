/*
    What the editor (ui.wasm) and the engine (module.wasm) exchange, besides the parameters, which the kit's bridge carries. Both sides hold
    a complete LibreArp. The editor's never plays: it is what the editor edits and shows.

        data      module -> UI   u32 generation, Session, View, notes. When a page opens and when the host has loaded a state
        edit      UI -> module   the same, when the user has changed something. Refused if the host has loaded a state since that generation:
                                 the page gets the new one anyway
        stop      UI -> module   u8: what the original's stopAll() asks the audio thread for. 1: also sets the pattern's offset back
        settings  both           Settings, the original's global ones
        status    module -> UI   Status, about 30 times a second
        ping      UI -> module   nothing: the page wants an answer. While the host stops the audio, only its messages wake the module
*/

#pragma once

#include "LibreArp.h"

#include <wclap_juce/protocol.h>

#include <cstring>
#include <span>
#include <vector>

namespace librearp_sync
{
enum Frame : uint8_t
{
    kData = juce::webclap::protocol::firstPluginType,
    kEdit,
    kStop,
    kSettings,
    kStatus,
    kPing
};

using Bytes = std::vector<uint8_t>;

template <typename T>
void put (Bytes& bytes, const T& value)
{
    static_assert (std::is_trivially_copyable_v<T>);
    const auto* data = reinterpret_cast<const uint8_t*> (&value);
    bytes.insert (bytes.end(), data, data + sizeof (T));
}

/** False if there are fewer bytes. */
template <typename T>
bool take (std::span<const uint8_t>& bytes, T& value)
{
    static_assert (std::is_trivially_copyable_v<T>);
    if (bytes.size() < sizeof (T))
        return false;
    std::memcpy (&value, bytes.data(), sizeof (T));
    bytes = bytes.subspan (sizeof (T));
    return true;
}

struct Session
{
    int64_t loopStart, loopEnd;
    double loopReset;
    int32_t timebase, outputMidiChannel, inputMidiChannel, nonPlayingMode, userTimeSig, numerator, denominator, unused;

    bool operator== (const Session&) const = default;
};

/** What the original also saves, but nobody hears. */
struct View
{
    int64_t lastNoteLength;
    double lastNoteVelocity;
    int32_t width, height, divisor;
    float pixelsPerBeat, pixelsPerNote, offsetX, offsetY;
    int32_t unused;

    bool operator== (const View&) const = default;
};

struct Note
{
    int64_t start, end;
    double velocity, pan;
    int32_t number, unused;

    bool operator== (const Note&) const = default;
};

struct Settings
{
    int64_t minSecsBeforeUpdateCheck, lastUpdateCheckTime;
    int32_t askedForUpdateCheckConsent, checkForUpdates, foundUpdateOnLastCheck, nonPlayingMode;
    float guiScaleFactor;
    int32_t unused;

    bool operator== (const Settings&) const = default;
};

struct Status
{
    int64_t lastPosition;
    int32_t numInputNotes, numerator, denominator, wasPlaying;
};

struct State
{
    Session session {};
    View view {};
    std::vector<Note> notes;

    bool operator== (const State&) const = default;

    Bytes toFrame (uint32_t generation) const
    {
        Bytes bytes;
        bytes.reserve (sizeof (generation) + sizeof (session) + sizeof (view) + notes.size() * sizeof (Note));
        put (bytes, generation);
        put (bytes, session);
        put (bytes, view);
        for (const auto& note : notes)
            put (bytes, note);
        return bytes;
    }

    /** False if the frame is damaged. */
    bool fromFrame (std::span<const uint8_t> bytes, uint32_t& generation)
    {
        if (! take (bytes, generation) || ! take (bytes, session) || ! take (bytes, view) || bytes.size() % sizeof (Note) != 0)
            return false;
        notes.resize (bytes.size() / sizeof (Note));
        for (auto& note : notes)
            take (bytes, note);
        return true;
    }
};
} // namespace librearp_sync

/** The processor's private members, which has this struct as a friend. */
struct LibreArpSync
{
    using State = librearp_sync::State;
    using Settings = librearp_sync::Settings;

    static State getState (LibreArp& p)
    {
        State state;
        const auto& e = p.editorState;
        state.view = { e.lastNoteLength, e.lastNoteVelocity, e.width, e.height, e.divisor, e.targetPixelsPerBeat, e.targetPixelsPerNote,
            e.targetOffsetX, e.targetOffsetY, 0 };

        std::scoped_lock lock (p.pattern.getMutex());
        state.session = { p.pattern.loopStart, p.pattern.loopEnd, p.loopReset, p.pattern.getTimebase(), p.outputMidiChannel, p.inputMidiChannel,
            (int32_t) p.nonPlayingModeOverride, p.userTimeSig, p.userTimeSigNumerator, p.userTimeSigDenominator, 0 };
        state.notes.reserve (p.pattern.getNotes().size());
        for (const auto& note : p.pattern.getNotes())
            state.notes.push_back ({ note.startPoint, note.endPoint, note.data.velocity, note.data.pan, note.data.noteNumber, 0 });
        return state;
    }

    /** Main thread. The audio thread may be processing in the module. */
    static void setState (LibreArp& p, const State& state)
    {
        const auto old = getState (p);
        const auto& s = state.session;

        if (state.notes != old.notes || s.loopStart != old.session.loopStart || s.loopEnd != old.session.loopEnd || s.timebase != old.session.timebase)
        {
            ArpPattern pattern (s.timebase);
            pattern.loopStart = s.loopStart;
            pattern.loopEnd = s.loopEnd;
            pattern.getNotes().reserve (state.notes.size());
            for (const auto& from : state.notes)
            {
                ArpNote note;
                note.startPoint = from.start;
                note.endPoint = from.end;
                note.data.noteNumber = from.number;
                note.data.velocity = from.velocity;
                note.data.pan = from.pan;
                pattern.getNotes().push_back (note);
            }
            p.setPattern (pattern);
        }

        p.setLoopReset (s.loopReset);
        if (s.outputMidiChannel != old.session.outputMidiChannel)
            p.setOutputMidiChannel (s.outputMidiChannel);
        if (s.inputMidiChannel != old.session.inputMidiChannel)
        {
            const juce::ScopedLock lock (p.getCallbackLock()); // it clears the notes that the audio thread reads
            p.setInputMidiChannel (s.inputMidiChannel);
        }
        p.setNonPlayingModeOverride ((NonPlayingMode::Value) s.nonPlayingMode);
        p.setUserTimeSig (s.userTimeSig != 0);
        p.setUserTimeSigNumerator (s.numerator);
        p.setUserTimeSigDenominator (s.denominator);

        if (state.view != old.view)
        {
            const auto& v = state.view;
            auto& e = p.editorState;
            e.lastNoteLength = v.lastNoteLength;
            e.lastNoteVelocity = v.lastNoteVelocity;
            e.width = v.width;
            e.height = v.height;
            e.divisor = v.divisor;
            e.targetPixelsPerBeat = e.displayPixelsPerBeat = v.pixelsPerBeat;
            e.targetPixelsPerNote = e.displayPixelsPerNote = v.pixelsPerNote;
            e.targetOffsetX = e.displayOffsetX = v.offsetX;
            e.targetOffsetY = e.displayOffsetY = v.offsetY;
        }
    }

    //==============================================================================
    static Settings getSettings (LibreArp& p)
    {
        const auto& g = p.globals;
        return { g.getMinSecsBeforeUpdateCheck(), g.getLastUpdateCheckTime(), g.isAskedForUpdateCheckConsent(), g.isCheckForUpdatesEnabled(),
            g.isFoundUpdateOnLastCheck(), (int32_t) g.getNonPlayingMode(), g.getGuiScaleFactor(), 0 };
    }

    static void setSettings (LibreArp& p, const Settings& s)
    {
        auto& g = p.globals;
        g.setMinSecsBeforeUpdateCheck (s.minSecsBeforeUpdateCheck);
        g.setLastUpdateCheckTime (s.lastUpdateCheckTime);
        g.setAskedForUpdateCheckConsent (s.askedForUpdateCheckConsent != 0);
        g.setCheckForUpdatesEnabled (s.checkForUpdates != 0);
        g.setFoundUpdateOnLastCheck (s.foundUpdateOnLastCheck != 0);
        g.setNonPlayingMode ((NonPlayingMode::Value) s.nonPlayingMode);
        g.setGuiScaleFactor (juce::jlimit (1.0f, 3.0f, s.guiScaleFactor));
    }

    //==============================================================================
    static librearp_sync::Status getStatus (LibreArp& p)
    {
        return { p.lastPosition, p.octaveSize, p.hostTimeSigNumerator, p.hostTimeSigDenominator, p.wasPlaying };
    }

    static void setStatus (LibreArp& p, const librearp_sync::Status& s)
    {
        p.lastPosition = s.lastPosition;
        p.octaveSize = s.numInputNotes;
        p.hostTimeSigNumerator = s.numerator;
        p.hostTimeSigDenominator = s.denominator;
        p.wasPlaying = s.wasPlaying != 0;
    }

    /** The page's processor only notes that the editor has called stopAll(), and resetPatternOffset(). Returns -1 if not. */
    static int takeStop (LibreArp& p)
    {
        const auto withOffset = std::exchange (p.patternOffset, 1) == 0;
        return p.stopScheduled.exchange (false) ? (int) withOffset : -1;
    }
};
