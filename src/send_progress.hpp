#pragma once

#include "receiver_stats_wire.hpp"
#include <atomic>
#include <chrono>
#include <mutex>

namespace frame_sender {

enum class VideoSendStage { starting, waiting_for_crop, waiting_for_first_frame, frames_sent_locally };

// UI snapshot written by the capture worker, except for reset before starting.
// "Sent" means all UDP fragments were accepted by the local socket for at least
// one frame in this session. It says nothing about delivery or decoding.
class VideoSendProgress {
    using Clock = std::chrono::steady_clock;
    std::atomic<VideoSendStage> stage_{VideoSendStage::starting};
    mutable std::mutex mutex_;
    std::optional<receiver_stats_wire::Sample> receiver_;
    Clock::time_point receiver_at_;

  public:
    void reset() {
        stage_.store(VideoSendStage::starting, std::memory_order_relaxed);
        std::lock_guard lock(mutex_);
        receiver_.reset();
    }
    void capture_ready(bool automatic_crop) {
        stage_.store(automatic_crop ? VideoSendStage::waiting_for_crop :
                     VideoSendStage::waiting_for_first_frame, std::memory_order_relaxed);
    }
    void crop_ready() {
        stage_.store(VideoSendStage::waiting_for_first_frame, std::memory_order_relaxed);
    }
    void first_frame_sent() {
        stage_.store(VideoSendStage::frames_sent_locally, std::memory_order_relaxed);
    }
    VideoSendStage stage() const { return stage_.load(std::memory_order_relaxed); }
    void publish_receiver(const receiver_stats_wire::Sample& sample, Clock::time_point now = Clock::now()) {
        std::lock_guard lock(mutex_);
        receiver_ = sample;
        receiver_at_ = now;
    }
    std::optional<receiver_stats_wire::Sample> receiver(Clock::time_point now = Clock::now()) const {
        std::lock_guard lock(mutex_);
        if (!receiver_ || now - receiver_at_ >= std::chrono::nanoseconds(receiver_stats_wire::freshness_ns))
            return {};
        return receiver_;
    }
};

} // namespace frame_sender
