#include "sender.hpp"

#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {
unsigned integer(const std::string& text, const char* name, unsigned maximum) {
    size_t used = 0;
    unsigned long value = 0;
    try {
        value = std::stoul(text, &used);
    } catch (...) {
        throw std::runtime_error(std::string("Invalid ") + name + ": " + text);
    }
    if (used != text.size() || text.find('-') != std::string::npos || value > maximum)
        throw std::runtime_error(std::string("Invalid ") + name + ": " + text);
    return unsigned(value);
}

double parse_fps(const std::string& text) {
    size_t used = 0;
    double value = 0;
    try {
        value = std::stod(text, &used);
    } catch (const std::logic_error&) {
        throw std::runtime_error("Invalid FPS: " + text);
    }
    if (used != text.size())
        throw std::runtime_error("Invalid FPS: " + text);
    frame_sender::frame_interval_ns(value);
    return value;
}

void usage() {
    std::cout << "FrameSender " FRAME_SENDER_VERSION
                 " - low-latency, center-crop-only Windows frame sender\n\n"
              << "frame_sender --host RECEIVER_IPV4 [options]\n\n"
              << "  --audio                 send default output audio on UDP 39572\n"
              << "  --sync-resolution       follow Receiver's capture size (default)\n"
              << "  --no-sync-resolution    use a fixed crop; supports older Receivers\n"
              << "  --size PIXELS           manual square crop (default 320)\n"
              << "  --width PIXELS          manual crop width, 1..1024\n"
              << "  --height PIXELS         manual crop height, 1..1024\n"
              << "  --output INDEX          desktop output from --list-outputs\n"
              << "  --capture METHOD        dxgi (default), wgc, or gdi\n"
              << "  --list-capture-methods  describe capture methods and exit\n"
              << "  --pixel-format FORMAT  bgra (default), rgb24, rgb565 or jpeg98\n"
              << "  --fps FPS               send cap; 0 = new frames (GDI polls at 60)\n"
              << "  --port PORT             Receiver frame port (default 5000)\n"
              << "  --send-buffer-mib MIB   UDP queue, 1..16 (default 2)\n"
              << "  --benchmark --help      measure transport options locally (use as first option)\n"
              << "  --list-outputs          list displays and exit\n"
              << "  --self-test             verify wire encoding and exit\n"
              << "  --version               show the software version\n"
              << "  --help                  show this text\n\n";
    for (const auto& info : frame_sender::capture_methods)
        std::cout << "  " << info.name << ": " << info.description << '\n';
}

} // namespace

frame_sender::Options frame_sender::parse_arguments(int argc, char** argv) {
    Options options;
    auto next = [&](int& index, const char* name) -> std::string {
        if (++index >= argc)
            throw std::runtime_error(std::string("Missing value after ") + name);
        return argv[index];
    };
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--host")
            options.host = next(i, "--host");
        else if (argument == "--port")
            options.port = uint16_t(integer(next(i, "--port"), "port", 65535));
        else if (argument == "--size") {
            auto size = uint16_t(integer(next(i, "--size"), "size", 1024));
            options.width = options.height = size;
        } else if (argument == "--width")
            options.width = uint16_t(integer(next(i, "--width"), "width", 1024));
        else if (argument == "--height")
            options.height = uint16_t(integer(next(i, "--height"), "height", 1024));
        else if (argument == "--output")
            options.output = integer(next(i, "--output"), "output", 1024);
        else if (argument == "--capture") {
            const auto name = next(i, "--capture");
            const auto method = frame_sender::parse_capture_method(name);
            if (!method)
                throw std::runtime_error("Unknown capture method: " + name + "; choose dxgi, wgc, or gdi");
            options.capture_method = *method;
        } else if (argument == "--pixel-format") {
            const auto format = next(i, "--pixel-format");
            if (format == "bgra")
                options.pixel_format = frame_sender::PixelFormat::bgra;
            else if (format == "rgb24")
                options.pixel_format = frame_sender::PixelFormat::rgb24;
            else if (format == "rgb565")
                options.pixel_format = frame_sender::PixelFormat::rgb565;
            else if (format == "jpeg98")
                options.pixel_format = frame_sender::PixelFormat::jpeg98;
            else
                throw std::runtime_error("Unknown pixel format: " + format + "; choose bgra, rgb24, rgb565 or jpeg98");
        } else if (argument == "--fps")
            options.fps = parse_fps(next(i, "--fps"));
        else if (argument == "--send-buffer-mib")
            options.send_buffer_mib = int(integer(next(i, "--send-buffer-mib"), "send buffer", 16));
        else if (argument == "--audio")
            options.audio = true;
        else if (argument == "--sync-resolution")
            options.sync_resolution = true;
        else if (argument == "--no-sync-resolution")
            options.sync_resolution = false;
        else if (argument == "--list-outputs")
            options.list_outputs = true;
        else if (argument == "--list-capture-methods")
            options.list_capture_methods = true;
        else if (argument == "--self-test")
            options.self_test = true;
        else if (argument == "--version") {
            std::cout << "FrameSender " FRAME_SENDER_VERSION "\n";
            std::exit(0);
        } else if (argument == "--help" || argument == "-h") {
            usage();
            std::exit(0);
        } else
            throw std::runtime_error("Unknown option: " + argument);
    }
    if (options.host.empty() || !options.port || !options.width || !options.height ||
        !options.send_buffer_mib)
        throw std::runtime_error("Host, port, crop size, and send buffer must be nonzero");
    return options;
}
