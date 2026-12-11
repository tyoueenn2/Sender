#include "../src/send_progress.hpp"
#include <iostream>

int main() {
    using frame_sender::VideoSendProgress;
    using frame_sender::VideoSendStage;
    VideoSendProgress progress;
    const auto expect = [&](VideoSendStage stage, const char* description) {
        if (progress.stage() == stage)
            return true;
        std::cerr << description << '\n';
        return false;
    };
    if (!expect(VideoSendStage::starting, "A new session starts before capture is ready")) return 1;
    progress.capture_ready(true);
    if (!expect(VideoSendStage::waiting_for_crop, "Automatic crop must wait for Receiver's crop size")) return 1;
    progress.crop_ready();
    if (!expect(VideoSendStage::waiting_for_first_frame, "An available crop does not imply a frame was sent")) return 1;
    progress.first_frame_sent();
    if (!expect(VideoSendStage::frames_sent_locally, "A complete local send is a separate stage")) return 1;
    progress.reset();
    if (!expect(VideoSendStage::starting, "A restart must clear the previous session's send status")) return 1;
    progress.capture_ready(false);
    if (!expect(VideoSendStage::waiting_for_first_frame, "Manual crop does not wait for Receiver to send a size")) return 1;
    using namespace receiver_stats_wire;
    const Query query{0x0102030405060708ull, 42};
    constexpr std::array<uint8_t, query_size> query_bytes{
        'U', 'V', 'I', 'Q', 1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 0, 0, 0, 0, 0, 0, 0, 42};
    if (encode(query) != query_bytes || !parse_query(query_bytes, query.session)) return 1;
    const Sample sample{query, model_ready | video_live, 320, 320, 91400, 89000, 5000, 2100, 7500, 125, 2, 3};
    auto bytes = encode(sample);
    const auto decoded = parse_sample(bytes, query);
    if (!decoded || decoded->width != 320 || decoded->detection_mfps != 89000 ||
        decoded->capture_p95_us != 5000 || decoded->incomplete != 2 ||
        parse_sample(bytes, {query.session, query.token + 1})) return 1;
    bytes.back() = 1;
    if (parse_sample(bytes, query)) return 1;
    const auto now = std::chrono::steady_clock::now();
    progress.publish_receiver(*decoded, now);
    if (!progress.receiver(now) || progress.receiver(now + std::chrono::nanoseconds(freshness_ns))) return 1;
    progress.reset();
    if (progress.receiver(now)) return 1;
    return 0;
}
