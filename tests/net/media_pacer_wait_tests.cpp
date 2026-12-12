#include "../../src/net/src/media_pacer_wait.h"
#include "redclaw/net/video_frame_transport.h"

#include <gtest/gtest.h>
#include <atomic>
#include <future>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace redclaw::net;
using namespace std::chrono_literals;

class PacerWait : public testing::TestWithParam<MediaPacerWait::Mode> {};

TEST_P(PacerWait, StaleNotificationCannotGrantCreditOrSendEarly) {
    MediaPacerWait wait(GetParam());
    std::mutex mutex;
    std::unique_lock lock(mutex);
    wait.notify();
    const auto begin = MediaPacerWait::Clock::now();
    EXPECT_FALSE(wait.wait_for(lock, 20ms, [] { return false; }));
    EXPECT_GE(MediaPacerWait::Clock::now() - begin, 20ms);
    // A predicate made true before the waiter starts must not be lost.
    EXPECT_TRUE(wait.wait_for(lock, 5s, [] { return true; }));
}

TEST_P(PacerWait, PredicateChangeAtUnlockCancelsLongWaitRepeatedly) {
    MediaPacerWait wait(GetParam());
    std::mutex mutex;
    for (unsigned generation = 0; generation < 16; ++generation) {
        bool cancelled = false;
        std::promise<void> locked;
        auto result = std::async(std::launch::async, [&] {
            std::unique_lock lock(mutex);
            locked.set_value();
            return wait.wait_for(lock, 2s, [&] { return cancelled; });
        });
        locked.get_future().wait();
        { std::lock_guard lock(mutex); cancelled = true; }
        wait.notify();
        EXPECT_EQ(result.wait_for(500ms), std::future_status::ready);
        EXPECT_TRUE(result.get());
    }
}

TEST_P(PacerWait, UnrelatedWakeStormDoesNotExtendOriginalDeadline) {
    MediaPacerWait wait(GetParam());
    std::mutex mutex;
    std::jthread producer([&](std::stop_token stop) {
        while (!stop.stop_requested()) {
            { std::lock_guard lock(mutex); wait.notify(); }
            std::this_thread::sleep_for(1ms);
        }
    });
    std::unique_lock lock(mutex);
    const auto begin = MediaPacerWait::Clock::now();
    EXPECT_FALSE(wait.wait_for(lock, 50ms, [] { return false; }));
    const auto elapsed = MediaPacerWait::Clock::now() - begin;
    lock.unlock();
    producer.request_stop();
    EXPECT_GE(elapsed, 50ms);
    EXPECT_LT(elapsed, 500ms);
}

INSTANTIATE_TEST_SUITE_P(Backends, PacerWait, testing::Values(
    MediaPacerWait::Mode::kAutomatic, MediaPacerWait::Mode::kConditionVariable));

PacedEncodedVideoFrame small_frame(std::uint64_t id) {
    PacedEncodedVideoFrame frame;
    frame.frame_id = id;
    frame.rate_revision = frame.codec = 1;
    frame.width = 640;
    frame.height = 360;
    frame.target_fps = 1;
    frame.target_bitrate_kbps = 1000;
    frame.keyframe = true;
    frame.payload.assign(100, 0x55);
    return frame;
}

TEST(PacerWakeLifecycle, ResetAndStopCancelLongAdmissionWait) {
    std::mutex mutex;
    std::condition_variable changed;
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start([](auto) { return MediaPacerSendResult{.accepted = true}; },
        [] { return MediaPacerTransportState{.open = false}; }, [](const auto&) {},
        {}, [&] { changed.notify_all(); }));
    pacer.update_budget(12000, 10, 0);
    for (unsigned index = 1; index <= 3; ++index) {
        ASSERT_TRUE(pacer.submit(small_frame(index)));
        { std::unique_lock lock(mutex);
          ASSERT_TRUE(changed.wait_for(lock, 1s, [&] { return pacer.telemetry().active_depth == 1; })); }
        std::this_thread::sleep_for(20ms);
        auto cancel = std::async(std::launch::async, [&] {
            if (index == 3) pacer.stop();
            else pacer.reset(false);
        });
        EXPECT_EQ(cancel.wait_for(500ms), std::future_status::ready);
        cancel.get();
        EXPECT_EQ(pacer.telemetry().active_depth, 0U);
        EXPECT_EQ(pacer.telemetry().frames_sent, 0U);
    }
}

TEST(PacerWakeLifecycle, CadenceSurvivesNotificationsAndResetAllowsNewGeneration) {
    std::mutex mutex;
    std::condition_variable changed;
    std::atomic<unsigned> sent{0};
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start([](auto) { return MediaPacerSendResult{.accepted = true}; },
        [] { return MediaPacerTransportState{.open = true}; }, [](const auto&) {},
        [&](const auto& event) {
            if (event.type == MediaPacerFrameEventType::kSent) ++sent;
            changed.notify_all();
        }, [&] { changed.notify_all(); }));
    pacer.update_budget(12000, 10, 0);
    ASSERT_TRUE(pacer.submit(small_frame(1)));
    { std::unique_lock lock(mutex);
      ASSERT_TRUE(changed.wait_for(lock, 1s, [&] { return sent == 1 && pacer.can_accept_frame(); })); }
    ASSERT_TRUE(pacer.submit(small_frame(2)));
    for (unsigned i = 0; i < 10; ++i) {
        pacer.notify_writable();
        std::this_thread::sleep_for(5ms);
    }
    EXPECT_EQ(sent, 1U); // Wakes alone must not bypass the one-second frame clock.
    pacer.reset(false);
    ASSERT_TRUE(pacer.submit(small_frame(3)));
    { std::unique_lock lock(mutex);
      EXPECT_TRUE(changed.wait_for(lock, 500ms, [&] { return sent == 2 && pacer.can_accept_frame(); })); }
    ASSERT_TRUE(pacer.submit(small_frame(4)));
    std::this_thread::sleep_for(20ms);
    auto stop = std::async(std::launch::async, [&] { pacer.stop(); });
    EXPECT_EQ(stop.wait_for(500ms), std::future_status::ready);
    stop.get();
    EXPECT_EQ(sent, 2U);
}

TEST(OptionalQualityYield, DiscardBeforeAdmissionFreesTheQueue) {
    std::mutex mutex;
    std::condition_variable changed;
    std::atomic<int> sends_entered{0};
    std::atomic<bool> release_send{false};
    struct ReleaseSend {
        std::atomic<bool>& flag;
        std::condition_variable& changed;
        ~ReleaseSend() {
            flag.store(true);
            changed.notify_all();
        }
    };
    std::vector<std::uint64_t> dropped_ids;
    DesktopMediaSendPacer pacer;
    ReleaseSend release{release_send, changed};
    ASSERT_TRUE(pacer.start(
        [&](auto) {
            const int entered = ++sends_entered;
            changed.notify_all();
            if (entered == 1) {
                return MediaPacerSendResult{.accepted = true};
            }
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return release_send.load(); });
            return MediaPacerSendResult{.accepted = true};
        },
        [] { return MediaPacerTransportState{.open = true}; },
        [](const auto&) {},
        [&](const MediaPacerFrameEvent& event) {
            if (event.type != MediaPacerFrameEventType::kDropped) {
                changed.notify_all();
                return;
            }
            std::lock_guard lock(mutex);
            dropped_ids.push_back(event.frame_id);
            changed.notify_all();
        },
        [&] { changed.notify_all(); }));
    pacer.update_budget(12000, 10, 0);
    auto startup = small_frame(1);
    startup.target_fps = 60;
    ASSERT_TRUE(pacer.submit(startup));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, 1s, [&] {
            return pacer.telemetry().frames_sent >= 1 && pacer.can_accept_frame();
        }));
    }
    auto in_flight = small_frame(2);
    in_flight.target_fps = 60;
    in_flight.optional_quality_refresh = true;
    in_flight.keyframe_refresh_generation = 4;
    ASSERT_TRUE(pacer.submit(in_flight));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, 1s, [&] { return sends_entered.load() >= 2; }));
    }
    auto queued = small_frame(3);
    queued.target_fps = 60;
    queued.optional_quality_refresh = true;
    queued.quality_still_refresh = false;
    queued.keyframe_refresh_generation = 4;
    ASSERT_TRUE(pacer.submit(queued));
    EXPECT_FALSE(pacer.can_accept_frame());
    const auto admission = pacer.admit_encode(true);
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, 1s, [&] { return !dropped_ids.empty(); }));
    }
    EXPECT_EQ(dropped_ids.front(), 3U);
    EXPECT_GE(pacer.telemetry().dependency_pending_drops, 1U);
    EXPECT_TRUE(admission.ready());
    EXPECT_TRUE(pacer.can_accept_frame());
}

TEST(OptionalQualityYield, AdmittedRecoveryStopsActiveOptionalAfterOneFragment) {
    std::mutex mutex;
    std::condition_variable changed;
    std::atomic<bool> transport_blocked{false};
    std::vector<MediaPacerFrameEvent> events;
    DesktopMediaSendPacer pacer;
    ASSERT_TRUE(pacer.start(
        [](auto) { return MediaPacerSendResult{.accepted = true}; },
        [&] { return MediaPacerTransportState{.open = !transport_blocked.load()}; },
        [&](const SentMediaTransportPacket& packet) {
            if (packet.frame_id == 2) {
                std::lock_guard lock(mutex);
                transport_blocked.store(true);
                changed.notify_all();
            }
        },
        [&](const MediaPacerFrameEvent& event) {
            std::lock_guard lock(mutex);
            events.push_back(event);
            changed.notify_all();
        },
        [&] { changed.notify_all(); }));
    pacer.update_budget(12000, 10, 0);

    auto initial = small_frame(1);
    initial.target_fps = 60;
    ASSERT_TRUE(pacer.submit(std::move(initial)));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, 1s, [&] {
            return pacer.telemetry().frames_sent >= 1 && pacer.can_accept_frame();
        }));
    }

    auto optional = small_frame(2);
    optional.optional_quality_refresh = true;
    optional.keyframe_refresh_generation = 4;
    optional.payload.assign(64 * 1024, 0x55);
    ASSERT_TRUE(pacer.submit(std::move(optional)));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, 1s, [&] { return transport_blocked.load(); }));
    }
    ASSERT_TRUE(pacer.admit_encode(true).ready());

    auto recovery = small_frame(3);
    recovery.recovery_frame = true;
    recovery.keyframe_refresh_generation = 5;
    ASSERT_TRUE(pacer.submit(std::move(recovery)));
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, 1s, [&] {
            return !events.empty() && events.back().frame_id == 2
                && events.back().type == MediaPacerFrameEventType::kDropped;
        }));
        EXPECT_EQ(events.back().reason, "optional_quality_yielded_to_recovery");
        EXPECT_EQ(events.back().sent_fragments, 1U);
        EXPECT_GT(events.back().fragment_count, 1U);
    }
    transport_blocked.store(false);
    pacer.notify_writable();
    {
        std::unique_lock lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, 1s, [&] {
            return !events.empty() && events.back().frame_id == 3
                && events.back().type == MediaPacerFrameEventType::kSent;
        }));
        EXPECT_EQ(events.back().keyframe_refresh_generation, 5U);
    }
}
} // namespace
