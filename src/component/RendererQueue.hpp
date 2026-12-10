#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "upnp/AVTransportClient.hpp"

namespace component {

// One track pushed to a renderer: the resource URL chosen against the
// renderer's Sink list and its DIDL-Lite metadata (ADR-018 §7, §8).
struct QueueEntry {
    std::string uri;
    std::string metadata;
    std::string title;
};

// What one poll of the renderer reported.
struct RendererSnapshot {
    upnp::TransportState state = upnp::TransportState::Unknown;
    std::string trackUri;
};

// What the controller must send to the renderer next.
struct QueueCommand {
    enum class Type {
        None,
        PlayEntry,   // SetAVTransportURI(entries[index]) + Play
        SetNext,     // SetNextAVTransportURI(entries[index])
        SeekToStart, // Seek REL_TIME 0:00:00 (Previous late in a track)
    };
    Type type = Type::None;
    size_t index = 0;

    static QueueCommand none() { return {}; }
    static QueueCommand play(size_t i) { return {Type::PlayEntry, i}; }
    static QueueCommand setNext(size_t i) { return {Type::SetNext, i}; }
    static QueueCommand seekToStart() { return {Type::SeekToStart, 0}; }
    bool operator==(const QueueCommand& o) const { return type == o.type && index == o.index; }
};

// The control point's play queue (ADR-018 §6). Pure state machine: the
// caller polls the renderer, feeds each snapshot to onPoll and executes
// the returned command. No I/O, no threads; main-thread owned.
//
// Advancing:
//   - SetNextAVTransportURI supported: once the current entry is seen
//     playing, the next entry is queued on the renderer; when the
//     renderer reports the next entry's URI, the queue follows it and
//     queues the one after (gapless).
//   - Not supported (or rejected): when the renderer stops after having
//     played the current entry, and the user did not press Stop, the
//     next entry is pushed with PlayEntry.
// If the renderer starts playing a URI that is neither the current nor
// the queued entry, someone else took it over (e.g. the Windows user
// played a local playlist): the queue goes inactive and stops driving.
// Exception: until the renderer has once echoed one of our URIs, a
// mismatch is taken to mean it rewrites URIs (proxies, re-encodes); the
// queue then ignores URIs, stops using SetNext (its advance could not be
// recognized) and advances on stop only.
// A foreign URI only counts while the renderer reports PLAYING: some
// renderers still report the old URI while TRANSITIONING.
// If the renderer keeps playing the URI it reported before our PlayEntry
// for kRejectPolls polls, without the entry ever being seen playing, it
// did not take the entry (foo_upnp does this while it plays or pauses
// its own playlist, see docs/10): the queue goes inactive and rejected()
// says why.
class RendererQueue {
public:
    // Replaces the queue and returns PlayEntry(start). Empty entries or an
    // out-of-range start clear the queue and return None.
    QueueCommand replace(std::vector<QueueEntry> entries, size_t start = 0);
    void clear();

    QueueCommand onPoll(const RendererSnapshot& snapshot);

    // Transport buttons while the queue is active.
    QueueCommand userNext();
    // Restarts the track when more than restartThreshold seconds in,
    // otherwise goes to the previous entry.
    QueueCommand userPrevious(std::optional<double> relTime, double restartThreshold = 3.0);
    void userStopped();
    void userResumed();

    // Called when SetNextAVTransportURI turned out to be unsupported
    // (SCPD lacks it, or the renderer faulted it).
    void setNextSupported(bool supported);
    bool nextSupported() const { return nextSupported_; }
    bool ignoresUris() const { return ignoreUris_; }

    // True when the queue went inactive because the renderer kept playing
    // what it played before instead of the entry we pushed.
    bool rejected() const { return rejected_; }

    static constexpr int kRejectPolls = 3;

    bool active() const { return active_; }
    const std::vector<QueueEntry>& entries() const { return entries_; }
    std::optional<size_t> currentIndex() const;

private:
    QueueCommand playIndex(size_t index);

    std::vector<QueueEntry> entries_;
    size_t current_ = 0;
    bool active_ = false;
    bool sawPlaying_ = false;   // current entry was seen PLAYING/TRANSITIONING
    bool userStopped_ = false;
    bool nextQueued_ = false;   // SetNext sent for current_ + 1
    bool nextSupported_ = true;
    bool uriEchoed_ = false;    // renderer reported one of our URIs verbatim
    bool ignoreUris_ = false;   // renderer rewrites URIs; use state only
    bool rejected_ = false;
    int foreignPolls_ = 0;      // consecutive PLAYING polls still on previousUri_
    std::string lastSeenUri_;   // last TrackURI any poll reported
    std::string previousUri_;   // lastSeenUri_ when PlayEntry was issued
};

// Notices when a renderer answers Pause or Stop with success but keeps
// playing (foo_upnp 0.99.49 does, see docs/10), so the UI can say so
// instead of looking paused. Pure; main-thread owned.
class HaltWatch {
public:
    enum class Kind { None, Pause, Stop };
    static constexpr int kPolls = 3;

    // A Pause or Stop was sent and the renderer answered without a fault.
    void expect(Kind kind) {
        pending_ = kind;
        polls_ = 0;
    }
    void cancel() { pending_ = Kind::None; }

    // Feed each poll after the command. Returns the command once, when
    // the renderer was still PLAYING on kPolls consecutive polls.
    Kind onPoll(upnp::TransportState state) {
        if (pending_ == Kind::None) return Kind::None;
        if (state != upnp::TransportState::Playing) {
            pending_ = Kind::None;
            return Kind::None;
        }
        if (++polls_ < kPolls) return Kind::None;
        const Kind ignored = pending_;
        pending_ = Kind::None;
        return ignored;
    }

private:
    Kind pending_ = Kind::None;
    int polls_ = 0;
};

} // namespace component
