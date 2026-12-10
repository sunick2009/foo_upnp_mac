#include "component/RendererQueue.hpp"

namespace component {

namespace {

bool isPlayingLike(upnp::TransportState state) {
    return state == upnp::TransportState::Playing ||
           state == upnp::TransportState::Transitioning;
}

bool isStoppedLike(upnp::TransportState state) {
    return state == upnp::TransportState::Stopped ||
           state == upnp::TransportState::NoMediaPresent;
}

} // namespace

QueueCommand RendererQueue::replace(std::vector<QueueEntry> entries, size_t start) {
    if (entries.empty() || start >= entries.size()) {
        clear();
        return QueueCommand::none();
    }
    entries_ = std::move(entries);
    active_ = true;
    uriEchoed_ = false;
    ignoreUris_ = false;
    rejected_ = false;
    return playIndex(start);
}

void RendererQueue::clear() {
    uriEchoed_ = false;
    ignoreUris_ = false;
    rejected_ = false;
    entries_.clear();
    current_ = 0;
    active_ = false;
    sawPlaying_ = false;
    userStopped_ = false;
    nextQueued_ = false;
}

std::optional<size_t> RendererQueue::currentIndex() const {
    if (!active_) return std::nullopt;
    return current_;
}

QueueCommand RendererQueue::playIndex(size_t index) {
    current_ = index;
    previousUri_ = lastSeenUri_;
    foreignPolls_ = 0;
    sawPlaying_ = false;
    userStopped_ = false;
    nextQueued_ = false;
    return QueueCommand::play(index);
}

QueueCommand RendererQueue::onPoll(const RendererSnapshot& snapshot) {
    lastSeenUri_ = snapshot.trackUri;
    if (!active_) return QueueCommand::none();

    const bool hasNext = current_ + 1 < entries_.size();
    if (!ignoreUris_ && snapshot.trackUri.empty() &&
        snapshot.state == upnp::TransportState::Playing) {
        // Playing without reporting a URI: advances cannot be seen, so
        // use the same state-only fallback as for rewritten URIs (Codex
        // review on #35).
        ignoreUris_ = true;
        nextSupported_ = false;
        nextQueued_ = false;
    }
    const std::string& uri = ignoreUris_ ? std::string() : snapshot.trackUri;

    if (!uri.empty() && uri == entries_[current_].uri) uriEchoed_ = true;

    if (!uri.empty() && uri != entries_[current_].uri) {
        if (hasNext && nextQueued_ && uri == entries_[current_ + 1].uri) {
            // The renderer advanced on its own (SetNext / gapless). It only
            // reaches the prequeued URI by playing it, even if it already
            // stopped between two polls (a short track): count it as
            // played so the stopped branch pushes the next one.
            ++current_;
            uriEchoed_ = true;
            sawPlaying_ = true;
            nextQueued_ = false;
            foreignPolls_ = 0;
        } else if (snapshot.state != upnp::TransportState::Playing) {
            // Stale URI while stopped or TRANSITIONING (before our
            // SetAVTransportURI took effect; foo_upnp reports the old
            // track while TRANSITIONING): wait for the next poll.
            foreignPolls_ = 0;
            return QueueCommand::none();
        } else if (uri == previousUri_ && !sawPlaying_) {
            // Still playing what it played before our PlayEntry, and the
            // entry was never seen playing. Give the renderer a few polls
            // to switch; after that it did not take the entry.
            if (++foreignPolls_ >= kRejectPolls) {
                active_ = false;
                rejected_ = true;
            }
            return QueueCommand::none();
        } else if (!uriEchoed_) {
            // Never seen our URI echoed: assume the renderer rewrites URIs.
            ignoreUris_ = true;
            nextSupported_ = false;
            nextQueued_ = false;
            sawPlaying_ = true;
            return QueueCommand::none();
        } else {
            // Playing something we did not push: hand control back.
            active_ = false;
            return QueueCommand::none();
        }
    } else {
        foreignPolls_ = 0;
    }

    if (isPlayingLike(snapshot.state)) {
        sawPlaying_ = true;
        // Adjacent entries with the same URI cannot be told apart in a
        // poll, so a gapless advance would go unnoticed: let that one
        // boundary use the stop-and-push path instead.
        if (nextSupported_ && !nextQueued_ && current_ + 1 < entries_.size() &&
            entries_[current_ + 1].uri != entries_[current_].uri) {
            nextQueued_ = true;
            return QueueCommand::setNext(current_ + 1);
        }
        return QueueCommand::none();
    }

    if (isStoppedLike(snapshot.state) && sawPlaying_ && !userStopped_) {
        // The current entry ended (or the renderer gave up on it).
        if (current_ + 1 < entries_.size()) return playIndex(current_ + 1);
        sawPlaying_ = false; // end of queue; stays active for Previous
    }
    return QueueCommand::none();
}

QueueCommand RendererQueue::userNext() {
    if (!active_ || current_ + 1 >= entries_.size()) return QueueCommand::none();
    return playIndex(current_ + 1);
}

QueueCommand RendererQueue::userPrevious(std::optional<double> relTime,
                                         double restartThreshold) {
    if (!active_) return QueueCommand::none();
    if ((relTime && *relTime > restartThreshold) || current_ == 0) {
        return QueueCommand::seekToStart();
    }
    return playIndex(current_ - 1);
}

void RendererQueue::userStopped() { userStopped_ = true; }

void RendererQueue::userResumed() { userStopped_ = false; }

void RendererQueue::setNextSupported(bool supported) {
    nextSupported_ = supported;
    if (!supported) nextQueued_ = false;
}

} // namespace component
