#include <catch2/catch_test_macros.hpp>

#include "component/RendererQueue.hpp"

using component::HaltWatch;
using component::QueueCommand;
using component::QueueEntry;
using component::RendererQueue;
using component::RendererSnapshot;
using upnp::TransportState;

namespace {

std::vector<QueueEntry> threeTracks() {
    return {{"http://s/1", "<m1/>", "One"}, {"http://s/2", "<m2/>", "Two"},
            {"http://s/3", "<m3/>", "Three"}};
}

RendererSnapshot snap(TransportState state, const std::string& uri) { return {state, uri}; }

} // namespace

TEST_CASE("replace starts playing the chosen entry", "[adapter][queue][renderer]") {
    RendererQueue queue;
    CHECK(queue.replace(threeTracks(), 1) == QueueCommand::play(1));
    CHECK(queue.active());
    CHECK(queue.currentIndex() == 1u);

    CHECK(queue.replace({}, 0) == QueueCommand::none());
    CHECK_FALSE(queue.active());
    CHECK(queue.replace(threeTracks(), 7) == QueueCommand::none());
}

TEST_CASE("gapless: queue next once playing, follow the renderer's advance",
          "[adapter][queue][renderer]") {
    RendererQueue queue;
    queue.replace(threeTracks());

    // Before our URI shows up nothing happens.
    CHECK(queue.onPoll(snap(TransportState::Stopped, "")) == QueueCommand::none());
    CHECK(queue.onPoll(snap(TransportState::Transitioning, "http://s/1")) ==
          QueueCommand::setNext(1));
    // Sent once only.
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://s/1")) == QueueCommand::none());

    // Renderer moved to track 2 by itself: follow and queue track 3.
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://s/2")) == QueueCommand::setNext(2));
    CHECK(queue.currentIndex() == 1u);
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://s/3")) == QueueCommand::none());
    CHECK(queue.currentIndex() == 2u);

    // End of the last track: nothing more to do, queue stays for Previous.
    CHECK(queue.onPoll(snap(TransportState::Stopped, "http://s/3")) == QueueCommand::none());
    CHECK(queue.active());
}

TEST_CASE("without SetNext: push the next entry when the renderer stops",
          "[adapter][queue][renderer]") {
    RendererQueue queue;
    queue.setNextSupported(false);
    queue.replace(threeTracks());

    // A STOPPED before the entry ever played must not skip it.
    CHECK(queue.onPoll(snap(TransportState::Stopped, "http://s/1")) == QueueCommand::none());
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://s/1")) == QueueCommand::none());
    CHECK(queue.onPoll(snap(TransportState::Stopped, "http://s/1")) == QueueCommand::play(1));
    CHECK(queue.currentIndex() == 1u);
    // The old URI lingering while stopped is not a takeover.
    CHECK(queue.onPoll(snap(TransportState::Stopped, "http://s/1")) == QueueCommand::none());
    CHECK(queue.active());
}

TEST_CASE("a renderer fault on SetNext falls back to stop-and-push",
          "[adapter][queue][renderer]") {
    RendererQueue queue;
    queue.replace(threeTracks());
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://s/1")) == QueueCommand::setNext(1));
    queue.setNextSupported(false); // controller saw fault 401/602
    CHECK(queue.onPoll(snap(TransportState::Stopped, "http://s/1")) == QueueCommand::play(1));
}

TEST_CASE("user stop does not auto-advance until resumed", "[adapter][queue][renderer]") {
    RendererQueue queue;
    queue.setNextSupported(false);
    queue.replace(threeTracks());
    queue.onPoll(snap(TransportState::Playing, "http://s/1"));
    queue.userStopped();
    CHECK(queue.onPoll(snap(TransportState::Stopped, "http://s/1")) == QueueCommand::none());
    queue.userResumed();
    queue.onPoll(snap(TransportState::Playing, "http://s/1"));
    CHECK(queue.onPoll(snap(TransportState::Stopped, "http://s/1")) == QueueCommand::play(1));
}

TEST_CASE("someone else playing on the renderer deactivates the queue",
          "[adapter][queue][renderer]") {
    RendererQueue queue;
    queue.replace(threeTracks());
    queue.onPoll(snap(TransportState::Playing, "http://s/1"));
    CHECK(queue.onPoll(snap(TransportState::Playing, "file://C:/local.flac")) ==
          QueueCommand::none());
    CHECK_FALSE(queue.active());
    CHECK(queue.onPoll(snap(TransportState::Stopped, "")) == QueueCommand::none());
    CHECK(queue.userNext() == QueueCommand::none());
}

TEST_CASE("user next and previous", "[adapter][queue][renderer]") {
    RendererQueue queue;
    queue.replace(threeTracks());
    CHECK(queue.userPrevious(0.5) == QueueCommand::seekToStart()); // first entry
    CHECK(queue.userNext() == QueueCommand::play(1));
    CHECK(queue.userPrevious(10.0) == QueueCommand::seekToStart());
    CHECK(queue.userPrevious(1.0) == QueueCommand::play(0));
    CHECK(queue.userPrevious(std::nullopt) == QueueCommand::seekToStart());
    queue.userNext();
    queue.userNext();
    CHECK(queue.currentIndex() == 2u);
    CHECK(queue.userNext() == QueueCommand::none()); // end of queue
}

TEST_CASE("a renderer that never echoes our URI falls back to state-only advancing",
          "[adapter][queue][renderer]") {
    RendererQueue queue;
    queue.replace(threeTracks());
    // First report already differs (e.g. a proxied URL): not a takeover.
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://renderer/proxy?id=1")) ==
          QueueCommand::none());
    CHECK(queue.active());
    CHECK(queue.ignoresUris());
    CHECK_FALSE(queue.nextSupported());
    CHECK(queue.onPoll(snap(TransportState::Stopped, "http://renderer/proxy?id=1")) ==
          QueueCommand::play(1));
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://renderer/proxy?id=2")) ==
          QueueCommand::none());
    CHECK(queue.active());

    // A new queue re-learns: clear() resets the URI heuristics.
    queue.setNextSupported(true);
    queue.replace(threeTracks());
    CHECK_FALSE(queue.ignoresUris());
}

TEST_CASE("after our URI was echoed, a foreign URI is a takeover",
          "[adapter][queue][renderer]") {
    RendererQueue queue;
    queue.replace(threeTracks());
    queue.onPoll(snap(TransportState::Playing, "http://s/1"));
    queue.onPoll(snap(TransportState::Playing, "http://elsewhere/x"));
    CHECK_FALSE(queue.active());
    CHECK_FALSE(queue.ignoresUris());
}

TEST_CASE("adjacent entries with the same URI advance by stop-and-push",
          "[adapter][queue][renderer]") {
    // Codex review on #35: [A, A, B] with SetNext never reached B.
    RendererQueue queue;
    queue.replace({{"http://s/a", "", "A"}, {"http://s/a", "", "A again"},
                   {"http://s/b", "", "B"}});

    // No SetNext for the identical second A.
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://s/a")) == QueueCommand::none());
    // First A ends: push the second A.
    CHECK(queue.onPoll(snap(TransportState::Stopped, "http://s/a")) == QueueCommand::play(1));
    CHECK(queue.currentIndex() == 1u);
    // Second A plays: B differs, so it can be queued gaplessly.
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://s/a")) == QueueCommand::setNext(2));
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://s/b")) == QueueCommand::none());
    CHECK(queue.currentIndex() == 2u);
}

TEST_CASE("a prequeued track that ends between polls still advances",
          "[adapter][queue][renderer]") {
    // Codex review on #35: B shorter than the poll interval stalled the queue.
    RendererQueue queue;
    queue.replace(threeTracks());
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://s/1")) == QueueCommand::setNext(1));
    // Next poll: the renderer already played B and stopped on it.
    CHECK(queue.onPoll(snap(TransportState::Stopped, "http://s/2")) == QueueCommand::play(2));
    CHECK(queue.currentIndex() == 2u);
}

TEST_CASE("a renderer that reports no URI advances by stop-and-push",
          "[adapter][queue][renderer]") {
    // Codex review on #35: empty TrackURI kept prequeueing and replayed B.
    RendererQueue queue;
    queue.replace(threeTracks());
    CHECK(queue.onPoll(snap(TransportState::Playing, "")) == QueueCommand::none());
    CHECK(queue.onPoll(snap(TransportState::Stopped, "")) == QueueCommand::play(1));
    CHECK(queue.onPoll(snap(TransportState::Playing, "")) == QueueCommand::none());
    CHECK(queue.onPoll(snap(TransportState::Stopped, "")) == QueueCommand::play(2));
}

TEST_CASE("a stale URI while TRANSITIONING is not mistaken for a rewriting renderer",
          "[adapter][queue][renderer]") {
    // foo_upnp 0.99.49 (docs/10): after SetAVTransportURI + Play it reports
    // TRANSITIONING with the previous track's URI for one poll.
    RendererQueue queue;
    queue.onPoll(snap(TransportState::Stopped, "http://127.0.0.1/fail"));
    queue.replace(threeTracks());
    CHECK(queue.onPoll(snap(TransportState::Transitioning, "http://127.0.0.1/fail")) ==
          QueueCommand::none());
    CHECK_FALSE(queue.ignoresUris());
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://s/1")) == QueueCommand::setNext(1));
    CHECK(queue.active());
    CHECK(queue.nextSupported());
}

TEST_CASE("a renderer that keeps playing its own track rejects the entry",
          "[adapter][queue][renderer]") {
    // foo_upnp answers SetAVTransportURI + Play with OK while it plays its
    // local playlist, then carries on with the local track.
    RendererQueue queue;
    queue.onPoll(snap(TransportState::Playing, "http://127.0.0.1/fail"));
    queue.replace(threeTracks());
    for (int i = 0; i < RendererQueue::kRejectPolls - 1; ++i) {
        CHECK(queue.onPoll(snap(TransportState::Playing, "http://127.0.0.1/fail")) ==
              QueueCommand::none());
        CHECK(queue.active());
    }
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://127.0.0.1/fail")) ==
          QueueCommand::none());
    CHECK_FALSE(queue.active());
    CHECK(queue.rejected());
    CHECK_FALSE(queue.ignoresUris());

    // A later Play To starts clean.
    queue.onPoll(snap(TransportState::Stopped, "http://127.0.0.1/fail"));
    queue.replace(threeTracks());
    CHECK_FALSE(queue.rejected());
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://s/1")) == QueueCommand::setNext(1));
}

TEST_CASE("a renderer that switches late from its old track is not rejected",
          "[adapter][queue][renderer]") {
    RendererQueue queue;
    queue.onPoll(snap(TransportState::Playing, "http://other/old"));
    queue.replace(threeTracks());
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://other/old")) ==
          QueueCommand::none());
    CHECK(queue.onPoll(snap(TransportState::Playing, "http://s/1")) == QueueCommand::setNext(1));
    CHECK(queue.active());
    CHECK_FALSE(queue.rejected());
}

TEST_CASE("the old track coming back after ours played is a takeover, not a rejection",
          "[adapter][queue][renderer]") {
    RendererQueue queue;
    queue.onPoll(snap(TransportState::Stopped, "http://127.0.0.1/fail"));
    queue.replace(threeTracks());
    queue.onPoll(snap(TransportState::Playing, "http://s/1"));
    queue.onPoll(snap(TransportState::Playing, "http://127.0.0.1/fail"));
    CHECK_FALSE(queue.active());
    CHECK_FALSE(queue.rejected());
}

TEST_CASE("HaltWatch reports a Pause the renderer ignored", "[adapter][queue][renderer]") {
    HaltWatch watch;
    CHECK(watch.onPoll(TransportState::Playing) == HaltWatch::Kind::None); // nothing pending

    watch.expect(HaltWatch::Kind::Pause);
    for (int i = 0; i < HaltWatch::kPolls - 1; ++i) {
        CHECK(watch.onPoll(TransportState::Playing) == HaltWatch::Kind::None);
    }
    CHECK(watch.onPoll(TransportState::Playing) == HaltWatch::Kind::Pause);
    CHECK(watch.onPoll(TransportState::Playing) == HaltWatch::Kind::None); // reported once
}

TEST_CASE("HaltWatch stays quiet when the renderer obeys or is slow",
          "[adapter][queue][renderer]") {
    HaltWatch watch;
    watch.expect(HaltWatch::Kind::Stop);
    CHECK(watch.onPoll(TransportState::Playing) == HaltWatch::Kind::None);
    CHECK(watch.onPoll(TransportState::Stopped) == HaltWatch::Kind::None);
    CHECK(watch.onPoll(TransportState::Playing) == HaltWatch::Kind::None);
    CHECK(watch.onPoll(TransportState::Playing) == HaltWatch::Kind::None);
    CHECK(watch.onPoll(TransportState::Playing) == HaltWatch::Kind::None);

    watch.expect(HaltWatch::Kind::Pause);
    watch.cancel();
    for (int i = 0; i < HaltWatch::kPolls; ++i) {
        CHECK(watch.onPoll(TransportState::Playing) == HaltWatch::Kind::None);
    }
}
