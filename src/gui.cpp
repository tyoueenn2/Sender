#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <commctrl.h>
#include <ws2tcpip.h>
#include "sender.hpp"
#include "lan_discovery.hpp"
#include "remote_shortcuts.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <future>
#include <mutex>
#include <optional>
#include <sstream>
#include <streambuf>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

#ifdef _MSC_VER
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

namespace {
enum ControlId {
    title = 100, subtitle, host_label, host, discover, port_label, port, display_label, display,
    refresh, method_label, method, description, automatic, width_label, width,
    height_label, height, format_label, pixel_format, fps_label, fps, start, stop, status, status_hint, log_label, activity,
    remote_toggle, remote_key_label, remote_key, remote_test, remote_message
};

std::wstring wide(const std::string_view value) {
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0);
    std::wstring result(size_t(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), int(value.size()), result.data(), size);
    return result;
}

std::string narrow(const std::wstring& value) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0, nullptr, nullptr);
    std::string result(size_t(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring fps_text(double fps) {
    std::wostringstream out;
    out << std::setprecision(std::numeric_limits<double>::max_digits10) << fps;
    return out.str();
}

std::filesystem::path settings_path() {
    const auto size = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (!size) return {};
    std::wstring directory(size, L'\0');
    const auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", directory.data(), size);
    if (!length || length >= size) return {};
    directory.resize(length);
    return std::filesystem::path(directory) / "FrameSender" / "settings.txt";
}

// Both capture and control threads write here. The UI drains it on its timer;
// neither thread sends synchronous window messages or touches a UI control.
class LogBuffer : public std::streambuf {
    std::mutex mutex_;
    std::string pending_;
    static constexpr size_t limit = 64 * 1024;

    std::streamsize xsputn(const char* data, std::streamsize count) override {
        if (count <= 0) return 0;
        std::lock_guard lock(mutex_);
        const size_t size = size_t(count);
        pending_.append(data + (size > limit ? size - limit : 0), std::min(size, limit));
        if (pending_.size() > limit)
            pending_.erase(0, pending_.size() - limit);
        return count;
    }
    int_type overflow(int_type value) override {
        if (!traits_type::eq_int_type(value, traits_type::eof())) {
            const char c = traits_type::to_char_type(value);
            xsputn(&c, 1);
        }
        return traits_type::not_eof(value);
    }
    int sync() override { return 0; }

  public:
    std::string take() {
        std::lock_guard lock(mutex_);
        return std::exchange(pending_, {});
    }
};

class Window {
    HWND hwnd_ = nullptr;
    HFONT font_ = nullptr, title_font_ = nullptr;
    UINT dpi_ = 96;
    std::vector<frame_sender::DisplayInfo> displays_;
    std::future<std::vector<lan_discovery::Endpoint>> discovery_;
    std::vector<lan_discovery::Endpoint> receivers_;
    std::thread worker_;
    std::atomic<bool> stop_{false}, finished_{false};
    frame_sender::VideoSendProgress send_progress_;
    std::optional<frame_sender::VideoSendStage> displayed_stage_;
    bool displaying_receiver_stats_ = false;
    int result_ = 0;
    bool closing_ = false;
    bool self_test_ = false;
    std::filesystem::path settings_file_;
    std::optional<frame_sender::Options> pending_settings_;
    static constexpr int first_hotkey = 0x4500;
    std::unique_ptr<remote_shortcuts::Client> remote_;
    std::array<bool, size_t(remote_shortcuts::Action::capture) + 1> hotkeys_{};
    std::array<uint8_t, size_t(remote_shortcuts::Action::capture) + 1> wait_release_{};
    int current_model_key_ = -1;
    bool hotkey_conflict_ = false;
    std::wstring last_remote_status_;
    LogBuffer buffer_;
    std::streambuf* original_out_ = nullptr;
    std::streambuf* original_error_ = nullptr;

    int scale(int value) const { return MulDiv(value, int(dpi_), 96); }
    HWND control(int id) const { return GetDlgItem(hwnd_, id); }
    void text(int id, const wchar_t* value) { SetWindowTextW(control(id), value); }
    void show_feedback(const wchar_t* summary, const wchar_t* hint = L"") {
        text(status, summary);
        text(status_hint, hint);
    }
    void show_receiver_stats() {
        const auto sample = send_progress_.receiver();
        if (!sample) {
            if (std::exchange(displaying_receiver_stats_, false)) {
                displayed_stage_.reset();
                show_sender_progress();
            }
            return;
        }
        using namespace receiver_stats_wire;
        const auto& s = *sample;
        const wchar_t* state = s.flags & error ? L"Receiver error"
                             : s.flags & model_loading ? L"Loading model"
                             : !(s.flags & video_live) ? L"Waiting for video"
                             : !(s.flags & model_ready) ? L"Waiting for model"
                             : !(s.flags & mouse_ready) ? L"Waiting for mouse"
                             : s.flags & active ? L"Assisting"
                             : s.flags & armed ? L"Armed" : L"Mouse control off";
        std::wostringstream out;
        out << std::fixed << std::setprecision(1) << L"Receiver   " << s.width << L"x" << s.height
            << L"   Video " << s.video_mfps / 1000. << L" FPS   Detection " << s.detection_mfps / 1000.
            << L" FPS   " << state << L"\r\n";
        if (s.capture_p95_us != unavailable)
            out << L"Capture p95 " << s.capture_p95_us / 1000. << L" ms   ";
        if (s.inference_p95_us != unavailable)
            out << L"Inference p95 " << s.inference_p95_us / 1000. << L" ms   ";
        if (!(s.flags & video_live) && s.last_frame_us != unavailable)
            out << L"Last frame " << s.last_frame_us / 1000 << L" ms ago   ";
        out << s.completed << L" received   " << s.incomplete << L" incomplete   " << s.stale << L" stale";
        const auto summary = out.str();
        if (value(status_hint) != summary)
            text(status_hint, summary.c_str());
        displaying_receiver_stats_ = true;
    }
    void show_sender_progress() {
        const auto stage = send_progress_.stage();
        if (displayed_stage_ == stage) return;
        displayed_stage_ = stage;
        using frame_sender::VideoSendStage;
        switch (stage) {
        case VideoSendStage::starting:
            show_feedback(L"Starting sender...");
            break;
        case VideoSendStage::waiting_for_crop:
            show_feedback(L"Waiting for Receiver's crop",
                L"Start Video Preview or a UDP session on Receiver. Its allowed Sender IPv4 must match this PC.");
            break;
        case VideoSendStage::waiting_for_first_frame:
            show_feedback(L"Waiting to send the first frame",
                L"If it stays here, try updating the desktop on the selected display.");
            break;
        case VideoSendStage::frames_sent_locally:
            show_feedback(L"Frames sent locally",
                L"UDP does not confirm delivery. Check the video preview in Receiver.");
            break;
        }
    }
    bool checked() const { return SendMessageW(control(automatic), BM_GETCHECK, 0, 0) == BST_CHECKED; }
    std::wstring value(int id) const {
        const HWND field = control(id);
        std::wstring result(size_t(GetWindowTextLengthW(field)) + 1, L'\0');
        const int length = GetWindowTextW(field, result.data(), int(result.size()));
        result.resize(size_t(length));
        return result;
    }
    void add(int id, const wchar_t* class_name, const wchar_t* caption, DWORD style = 0, DWORD ex = 0) {
        if (!CreateWindowExW(ex, class_name, caption, WS_CHILD | WS_VISIBLE | style,
            0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr))
            throw std::runtime_error("Could not create a window control");
    }
    void append_log(std::string_view message) {
        std::wstring lines;
        for (const wchar_t c : wide(message)) {
            if (c == L'\n') lines += L'\r';
            lines += c;
        }
        const HWND log = control(activity);
        if (GetWindowTextLengthW(log) + lines.size() > 48 * 1024)
            SetWindowTextW(log, L"");
        SendMessageW(log, EM_SETSEL, WPARAM(-1), LPARAM(-1));
        SendMessageW(log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(lines.c_str()));
        SendMessageW(log, EM_SCROLLCARET, 0, 0);
    }
    void fonts() {
        const HFONT old = font_, old_title = title_font_;
        font_ = CreateFontW(-MulDiv(10, int(dpi_), 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH, L"Segoe UI");
        title_font_ = CreateFontW(-MulDiv(19, int(dpi_), 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH, L"Segoe UI");
        for (int id = title; id <= remote_message; ++id)
            SendMessageW(control(id), WM_SETFONT, reinterpret_cast<WPARAM>(id == title ? title_font_ : font_), TRUE);
        if (old) DeleteObject(old);
        if (old_title) DeleteObject(old_title);
    }
    void layout() {
        RECT rect{};
        GetClientRect(hwnd_, &rect);
        const int w = MulDiv(rect.right, 96, int(dpi_));
        const int h = MulDiv(rect.bottom, 96, int(dpi_));
        auto place = [&](int id, int x, int y, int width, int height) {
            MoveWindow(control(id), scale(x), scale(y), scale(width), scale(height), TRUE);
        };
        place(title, 24, 16, w - 48, 36);
        place(subtitle, 24, 58, w - 48, 24);
        place(host_label, 24, 98, w - 200, 22);
        place(host, 24, 122, w - 320, 220);
        place(discover, w - 280, 122, 120, 28);
        place(port_label, w - 144, 98, 120, 22);
        place(port, w - 144, 122, 120, 28);
        place(display_label, 24, 166, w - 48, 22);
        place(display, 24, 190, w - 160, 220);
        place(refresh, w - 120, 189, 96, 30);
        place(method_label, 24, 234, w - 48, 22);
        place(method, 24, 258, w - 48, 180);
        place(description, 24, 294, w - 48, 56);
        place(automatic, 24, 356, w - 48, 26);
        place(width_label, 24, 394, 110, 22);
        place(width, 24, 418, 110, 28);
        place(height_label, 150, 394, 110, 22);
        place(height, 150, 418, 110, 28);
        place(format_label, 276, 394, w - 478, 22);
        place(pixel_format, 276, 418, w - 478, 110);
        place(fps_label, w - 184, 394, 160, 22);
        place(fps, w - 184, 418, 160, 28);
        place(start, 24, 466, 140, 36);
        place(stop, 176, 466, 88, 36);
        place(status, 280, 473, w - 304, 28);
        place(status_hint, 24, 510, w - 48, 48);
        place(remote_toggle, 24, 558, 241, 30);
        place(remote_key_label, 273, 562, 90, 22);
        place(remote_key, 365, 558, w - 389, 28);
        place(remote_message, 24, 595, w - 168, 40);
        place(remote_test, w - 138, 591, 114, 30);
        place(log_label, 24, 636, w - 48, 22);
        place(activity, 24, 660, w - 48, std::max(45, h - 684));
    }
    void method_description() {
        const auto index = SendMessageW(control(method), CB_GETCURSEL, 0, 0);
        if (index >= 0 && size_t(index) < frame_sender::capture_methods.size())
            text(description, wide(frame_sender::capture_methods[size_t(index)].description).c_str());
    }
    void enable_settings(bool enable) {
        for (int id : {host, discover, port, display, refresh, method, automatic, pixel_format, fps})
            EnableWindow(control(id), enable);
        EnableWindow(control(width), enable && !checked());
        EnableWindow(control(height), enable && !checked());
        EnableWindow(control(start), enable && !displays_.empty());
        EnableWindow(control(stop), worker_.joinable() && !closing_ && !stop_.load());
    }
    void select_receiver(size_t index) {
        if (index >= receivers_.size()) return;
        const auto& endpoint = receivers_[index];
        if (remote_ && value(host) != wide(endpoint.ip))
            disable_shortcuts(L"Receiver address changed. Pair with the new Receiver to use shortcuts.");
        text(host, wide(endpoint.ip).c_str());
        text(port, std::to_wstring(endpoint.port).c_str());
        show_feedback(L"Receiver found",
            L"Check the address and port, then click Start sending.");
        append_log("Selected Receiver " + endpoint.ip + ":" + std::to_string(endpoint.port) + "\n");
    }
    void discover_receivers() {
        if (worker_.joinable() || discovery_.valid()) return;
        discovery_ = std::async(std::launch::async, [] { return lan_discovery::find_receivers(); });
        enable_settings(false);
        show_feedback(L"Searching for Receivers...",
            L"Discovery looks for open Receiver apps on the local network.");
        append_log("Searching the local network for Receiver apps...\n");
    }
    void no_receiver_found() {
        show_feedback(L"No Receiver found",
            L"Open Receiver with UDP video on the same network. Check that its firewall allows "
            L"inbound UDP 39570, or enter the IPv4 address and video port manually.");
    }
    void refresh_displays() {
        const bool had_display = !displays_.empty();
        std::wstring previous;
        const auto selected = SendMessageW(control(display), CB_GETCURSEL, 0, 0);
        if (selected >= 0 && size_t(selected) < displays_.size())
            previous = displays_[size_t(selected)].device_name;
        try {
            displays_ = frame_sender::display_choices();
            SendMessageW(control(display), CB_RESETCONTENT, 0, 0);
            int select = 0;
            for (size_t i = 0; i < displays_.size(); ++i) {
                SendMessageW(control(display), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(displays_[i].label.c_str()));
                if (displays_[i].device_name == previous) select = int(i);
            }
            SendMessageW(control(display), CB_SETCURSEL, WPARAM(select), 0);
            if (displays_.empty())
                show_feedback(L"No attached display", L"Connect a display, then click Refresh.");
            else if (!had_display)
                show_feedback(L"Ready", L"Find a Receiver or enter its IPv4 address and UDP port.");
        } catch (const std::exception& error) {
            displays_.clear();
            SendMessageW(control(display), CB_RESETCONTENT, 0, 0);
            show_feedback(L"Display lookup failed", L"Check Activity, then click Refresh to try again.");
            append_log(std::string(error.what()) + "\n");
        }
        enable_settings(true);
    }
    void restore_settings() {
        if (settings_file_.empty()) return;
        std::ifstream file(settings_file_);
        if (!file) return;
        int version = 0, saved_port = 0, saved_method = 0, synced = 0;
        int saved_width = 0, saved_height = 0, format = 0;
        double saved_fps = 0;
        std::string ip, device;
        IN_ADDR address{};
        if (!(file >> version >> std::quoted(ip) >> saved_port >> std::quoted(device) >> saved_method >>
              synced >> saved_width >> saved_height >> saved_fps >> format) ||
            version != 1 || InetPtonA(AF_INET, ip.c_str(), &address) != 1 ||
            saved_port < 1 || saved_port > 65535 || saved_method < 0 ||
            size_t(saved_method) >= frame_sender::capture_methods.size() ||
            (synced != 0 && synced != 1) || saved_width < 1 || saved_width > 1024 ||
            saved_height < 1 || saved_height > 1024 || (saved_fps != 0 &&
            (!std::isfinite(saved_fps) || saved_fps < 1e-9 || saved_fps > 1000)) ||
            (format != 1 && format != 2)) {
            append_log("Saved settings could not be read. Using defaults.\n");
            return;
        }
        text(host, wide(ip).c_str());
        text(port, std::to_wstring(saved_port).c_str());
        text(width, std::to_wstring(saved_width).c_str());
        text(height, std::to_wstring(saved_height).c_str());
        text(fps, fps_text(saved_fps).c_str());
        SendMessageW(control(method), CB_SETCURSEL, WPARAM(saved_method), 0);
        SendMessageW(control(pixel_format), CB_SETCURSEL, format == 1 ? 1 : 0, 0);
        SendMessageW(control(automatic), BM_SETCHECK, synced ? BST_CHECKED : BST_UNCHECKED, 0);
        const auto monitor = wide(device);
        const auto found = std::find_if(displays_.begin(), displays_.end(),
            [&](const auto& candidate) { return candidate.device_name == monitor; });
        if (found != displays_.end()) {
            SendMessageW(control(display), CB_SETCURSEL, WPARAM(found - displays_.begin()), 0);
            show_feedback(L"Last settings restored", L"Click Start sending to reconnect.");
        } else if (!displays_.empty()) {
            SendMessageW(control(display), CB_SETCURSEL, WPARAM(-1), 0);
            show_feedback(L"Choose a display", L"The display used last time is unavailable.");
        }
        method_description();
        enable_settings(true);
    }
    void save_working_settings() {
        if (!pending_settings_ || send_progress_.stage() != frame_sender::VideoSendStage::frames_sent_locally)
            return;
        const auto saved = std::exchange(pending_settings_, std::nullopt);
        if (settings_file_.empty()) return;
        const auto selected = SendMessageW(control(display), CB_GETCURSEL, 0, 0);
        if (selected < 0 || size_t(selected) >= displays_.size()) return;
        auto temporary = settings_file_;
        temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
        try {
            std::filesystem::create_directories(settings_file_.parent_path());
            std::ofstream file(temporary, std::ios::trunc);
            file << 1 << ' ' << std::quoted(saved->host) << ' ' << saved->port << ' '
                 << std::quoted(narrow(displays_[size_t(selected)].device_name)) << ' '
                 << int(saved->capture_method) << ' ' << saved->sync_resolution << ' '
                 << saved->width << ' ' << saved->height << ' '
                 << std::setprecision(std::numeric_limits<double>::max_digits10) << saved->fps << ' '
                 << int(saved->pixel_format) << '\n';
            file.close();
            if (!file || !MoveFileExW(temporary.c_str(), settings_file_.c_str(),
                                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                throw std::runtime_error("Could not save last settings");
        } catch (const std::exception& error) {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            append_log(std::string(error.what()) + "\n");
        }
    }
    frame_sender::Options options() const {
        auto address = narrow(value(host));
        // Windows can display the selected dropdown row before its edit text is replaced.
        for (const auto& receiver : receivers_)
            if (address == receiver.ip + ":" + std::to_string(receiver.port)) {
                address = receiver.ip;
                break;
            }
        IN_ADDR ipv4{};
        if (InetPtonA(AF_INET, address.c_str(), &ipv4) != 1)
            throw std::runtime_error("Enter a Receiver IPv4 address, for example 192.168.1.10.");
        const auto selected_display = SendMessageW(control(display), CB_GETCURSEL, 0, 0);
        const auto selected_method = SendMessageW(control(method), CB_GETCURSEL, 0, 0);
        if (selected_display < 0 || size_t(selected_display) >= displays_.size())
            throw std::runtime_error("Select an attached display, or click Refresh.");
        if (selected_method < 0 || size_t(selected_method) >= frame_sender::capture_methods.size())
            throw std::runtime_error("Select a capture method.");
        // Use the CLI parser, so the GUI has exactly the same option bounds.
        std::vector<std::string> args{"frame_sender", "--host", address,
            "--port", narrow(value(port)), "--output", std::to_string(displays_[size_t(selected_display)].index),
            "--capture", std::string(frame_sender::capture_methods[size_t(selected_method)].name),
            "--fps", narrow(value(fps)), checked() ? "--sync-resolution" : "--no-sync-resolution",
            "--pixel-format", SendMessageW(control(pixel_format), CB_GETCURSEL, 0, 0) == 1 ? "rgb24" : "bgra"};
        if (!checked())
            args.insert(args.end(), {"--width", narrow(value(width)), "--height", narrow(value(height))});
        std::vector<char*> argv;
        for (auto& arg : args) argv.push_back(arg.data());
        return frame_sender::parse_arguments(int(argv.size()), argv.data());
    }
    void start_sender() {
        if (worker_.joinable() || discovery_.valid()) return;
        try {
            const auto settings = options();
            stop_.store(false);
            finished_.store(false);
            send_progress_.reset();
            pending_settings_ = settings;
            displayed_stage_.reset();
            SetWindowTextW(control(activity), L"");
            buffer_.take();
            original_out_ = std::cout.rdbuf(&buffer_);
            original_error_ = std::cerr.rdbuf(&buffer_);
            try {
                worker_ = std::thread([this, settings] {
                    result_ = frame_sender::run_sender(settings, stop_, &send_progress_);
                    finished_.store(true, std::memory_order_release);
                });
            } catch (...) {
                restore_streams();
                throw;
            }
            enable_settings(false);
            show_sender_progress();
        } catch (const std::exception& error) {
            show_feedback(L"Check settings", wide(error.what()).c_str());
            append_log(std::string(error.what()) + "\n");
        }
    }
    void request_stop() {
        if (!worker_.joinable()) return;
        stop_.store(true, std::memory_order_relaxed);
        EnableWindow(control(stop), FALSE);
        show_feedback(L"Stopping...");
    }
    void restore_streams() {
        if (original_out_) std::cout.rdbuf(std::exchange(original_out_, nullptr));
        if (original_error_) std::cerr.rdbuf(std::exchange(original_error_, nullptr));
    }
    void remote_status(std::wstring status_text) {
        if (status_text != last_remote_status_) {
            last_remote_status_ = std::move(status_text);
            text(remote_message, last_remote_status_.c_str());
        }
    }
    void clear_hotkeys() {
        for (size_t i = 0; i < hotkeys_.size(); ++i) {
            if (!hotkeys_[i]) continue;
            UnregisterHotKey(hwnd_, first_hotkey + int(i));
            hotkeys_[i] = false;
        }
        current_model_key_ = -1;
        wait_release_.fill(0);
        hotkey_conflict_ = false;
    }
    void disable_shortcuts(const wchar_t* message = L"Receiver shortcuts are off.") {
        clear_hotkeys();
        remote_.reset();
        SendMessageW(control(remote_toggle), BM_SETCHECK, BST_UNCHECKED, 0);
        EnableWindow(control(remote_key), TRUE);
        EnableWindow(control(remote_test), FALSE);
        remote_status(message);
    }
    void toggle_shortcuts() {
        if (SendMessageW(control(remote_toggle), BM_GETCHECK, 0, 0) != BST_CHECKED) {
            disable_shortcuts();
            return;
        }
        const auto key = remote_shortcuts::parse_key(narrow(value(remote_key)));
        if (!key) {
            disable_shortcuts(L"Paste the pairing key from Receiver's shortcut setup first.");
            return;
        }
        const auto destination = narrow(value(host));
        in_addr address{};
        if (inet_pton(AF_INET, destination.c_str(), &address) != 1 ||
            (ntohl(address.s_addr) >> 24) >= 224 || !ntohl(address.s_addr)) {
            disable_shortcuts(L"Enter Receiver's unicast IPv4 address.");
            return;
        }
        try {
            remote_ = std::make_unique<remote_shortcuts::Client>(*key, destination);
            EnableWindow(control(remote_key), FALSE);
            remote_status(L"Waiting for Receiver to confirm pairing...");
        } catch (const std::exception&) {
            disable_shortcuts(L"Could not start Receiver shortcuts. Check the network and try again.");
        }
    }
    void register_hotkeys(int model_key) {
        if (current_model_key_ == model_key) return;
        clear_hotkeys();
        current_model_key_ = model_key;
        auto reg = [&](remote_shortcuts::Binding binding) {
            const auto action = size_t(binding.action);
            hotkeys_[action] = RegisterHotKey(hwnd_, first_hotkey + int(action),
                MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, binding.key) != FALSE;
            hotkey_conflict_ |= !hotkeys_[action];
            if (GetAsyncKeyState(binding.key) & 0x8000)
                wait_release_[action] = binding.key;
        };
        for (const auto binding : remote_shortcuts::fixed_bindings) reg(binding);
        if (model_key) reg({remote_shortcuts::Action::next_model, uint8_t(model_key)});
    }
    void trigger_shortcut(remote_shortcuts::Action action) {
        if (remote_ && remote_->trigger(action))
            remote_status(L"Waiting for Receiver to confirm the shortcut...");
        else if (remote_ && !remote_->command_pending())
            remote_status(L"Shortcut not sent. Receiver is not connected.");
    }
    void poll_shortcuts() {
        if (!remote_) return;
        try {
            remote_->poll();
        } catch (const std::exception&) {
            disable_shortcuts(L"Receiver shortcut link stopped. Check the network and pair again.");
            return;
        }
        const bool connected = remote_->connected();
        EnableWindow(control(remote_test), connected);
        if (connected)
            register_hotkeys(remote_->state().model_key);
        else
            clear_hotkeys();
        for (auto& key : wait_release_)
            if (key && !(GetAsyncKeyState(key) & 0x8000))
                key = 0;
        if (remote_->command_pending()) return;
        std::wstring message;
        if (remote_->command_timed_out()) {
            message = L"Shortcut not confirmed by Receiver.";
        } else if (!connected) {
            message = L"Waiting for Receiver to confirm pairing...";
        } else if (const auto& reply = remote_->result(); reply) {
            using remote_shortcuts::Action;
            if (reply->outcome != remote_shortcuts::Outcome::applied)
                message = L"Shortcut blocked by Receiver. Check its setup status.";
            else if (reply->action == Action::disarm || reply->action == Action::arm)
                message = remote_->state().flags & remote_shortcuts::armed
                    ? L"Receiver confirmed. Assistance is armed."
                    : L"Receiver confirmed. Assistance is off.";
            else if (reply->action == Action::show_status)
                message = remote_->state().flags & remote_shortcuts::armed
                    ? L"Receiver status: assistance is armed."
                    : L"Receiver status: assistance is off.";
            else if (reply->action == Action::test)
                message = L"Receiver acknowledged the shortcut test.";
            else if (reply->action == Action::next_model)
                message = L"Receiver accepted the model switch. Check Receiver for load progress.";
            else
                message = L"Receiver applied the shortcut.";
        } else {
            message = L"Receiver connected. Ctrl+Alt+A arms; Ctrl+Alt+F10 disarms.";
        }
        if (connected && hotkey_conflict_) message += L" Some shortcuts are in use by another app.";
        remote_status(std::move(message));
    }
    void tick() {
        poll_shortcuts();
        if (discovery_.valid() && discovery_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                receivers_ = discovery_.get();
                const auto previous = value(host);
                SendMessageW(control(host), CB_RESETCONTENT, 0, 0);
                for (const auto& receiver : receivers_) {
                    const auto label = wide(receiver.ip + ":" + std::to_string(receiver.port));
                    SendMessageW(control(host), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
                }
                text(host, previous.c_str());
                if (receivers_.size() == 1)
                    select_receiver(0);
                else if (receivers_.empty()) {
                    no_receiver_found();
                    append_log("No Receiver found. Open an updated Receiver on the same LAN with UDP "
                               "video selected, and allow inbound UDP 39570 through its firewall.\n");
                } else {
                    show_feedback(L"Receivers found", L"Choose an address from the Receiver IPv4 list.");
                    enable_settings(true);
                    SendMessageW(control(host), CB_SHOWDROPDOWN, TRUE, 0);
                }
            } catch (const std::exception& error) {
                show_feedback(L"Discovery failed", L"Check Activity or enter the IPv4 address and video port manually.");
                append_log(std::string(error.what()) + "\n");
            }
            enable_settings(true);
        }
        const auto messages = buffer_.take();
        if (!messages.empty())
            append_log(messages);
        save_working_settings();
        if (worker_.joinable() && !stop_.load(std::memory_order_relaxed)) {
            show_sender_progress();
            show_receiver_stats();
        }
        if (worker_.joinable() && finished_.load(std::memory_order_acquire)) {
            worker_.join();
            displaying_receiver_stats_ = false;
            save_working_settings();
            pending_settings_.reset();
            restore_streams();
            append_log(buffer_.take());
            if (closing_) {
                DestroyWindow(hwnd_);
                return;
            }
            enable_settings(true);
            if (result_ == 0)
                show_feedback(L"Stopped");
            else
                show_feedback(L"Sender failed", L"Check Activity for the error before trying again.");
        }
    }
    void create() {
        dpi_ = GetDpiForWindow(hwnd_);
        add(title, L"STATIC", L"FrameSender");
        add(subtitle, L"STATIC", L"Send an exact desktop crop to your Receiver.");
        add(host_label, L"STATIC", L"Receiver &IPv4");
        add(host, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL);
        text(host, L"127.0.0.1");
        add(discover, L"BUTTON", L"&Find Receiver", WS_TABSTOP | BS_PUSHBUTTON);
        add(port_label, L"STATIC", L"UDP &port");
        add(port, L"EDIT", L"5000", WS_TABSTOP | ES_NUMBER, WS_EX_CLIENTEDGE);
        add(display_label, L"STATIC", L"&Display");
        add(display, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL);
        add(refresh, L"BUTTON", L"&Refresh", WS_TABSTOP | BS_PUSHBUTTON);
        add(method_label, L"STATIC", L"&Capture method");
        add(method, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST);
        add(description, L"STATIC", L"");
        add(automatic, L"BUTTON", L"Follow Receiver's crop &automatically", WS_TABSTOP | BS_AUTOCHECKBOX);
        add(width_label, L"STATIC", L"Crop &width");
        add(width, L"EDIT", L"320", WS_TABSTOP | ES_NUMBER, WS_EX_CLIENTEDGE);
        add(height_label, L"STATIC", L"Crop &height");
        add(height, L"EDIT", L"320", WS_TABSTOP | ES_NUMBER, WS_EX_CLIENTEDGE);
        add(format_label, L"STATIC", L"Pixel fo&rmat");
        add(pixel_format, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL);
        SendMessageW(control(pixel_format), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"BGRA"));
        SendMessageW(control(pixel_format), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"RGB24"));
        SendMessageW(control(pixel_format), CB_SETCURSEL, 0, 0);
        add(fps_label, L"STATIC", L"Max &FPS (0 = auto)");
        add(fps, L"EDIT", L"0", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
        add(start, L"BUTTON", L"&Start sending", WS_TABSTOP | BS_DEFPUSHBUTTON);
        add(stop, L"BUTTON", L"S&top", WS_TABSTOP | BS_PUSHBUTTON);
        add(status, L"STATIC", L"Ready");
        add(status_hint, L"STATIC", L"");
        add(log_label, L"STATIC", L"Activity");
        add(activity, L"EDIT", L"", WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
            WS_EX_CLIENTEDGE);
        add(remote_toggle, L"BUTTON", L"Control Receiver from this PC", WS_TABSTOP | BS_AUTOCHECKBOX);
        add(remote_key_label, L"STATIC", L"Pairing &key");
        add(remote_key, L"EDIT", L"", WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
        add(remote_test, L"BUTTON", L"Test shortcuts", WS_TABSTOP | BS_PUSHBUTTON);
        add(remote_message, L"STATIC", L"Receiver shortcuts are off.");
        EnableWindow(control(remote_test), FALSE);
        SendMessageW(control(remote_key), EM_SETLIMITTEXT, 64, 0);
        SendMessageW(control(host), CB_LIMITTEXT, 21, 0);
        for (int id : {port, width, height})
            SendMessageW(control(id), EM_SETLIMITTEXT, 16, 0);
        SendMessageW(control(fps), EM_SETLIMITTEXT, 24, 0);
        SendMessageW(control(activity), EM_SETLIMITTEXT, 64 * 1024, 0);
        SendMessageW(control(automatic), BM_SETCHECK, BST_CHECKED, 0);
        for (const auto* name : {L"DXGI Desktop Duplication", L"Windows Graphics Capture", L"GDI BitBlt"})
            SendMessageW(control(method), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        SendMessageW(control(method), CB_SETCURSEL, 0, 0);
        fonts();
        layout();
        method_description();
        refresh_displays();
        if (!self_test_) {
            settings_file_ = settings_path();
            restore_settings();
        }
        append_log("Click Find Receiver or enter its IPv4 address, then click Start sending.\n"
                   "Automatic crop waits for Receiver to load its model.\n");
        if (!SetTimer(hwnd_, 1, 30, nullptr))
            throw std::runtime_error("Could not create the UI update timer");
    }

  public:
    explicit Window(bool self_test) : self_test_(self_test) {}
    // Called by the native entry point's --self-test, without starting capture or UDP.
    bool self_test_feedback() {
        if (SendMessageW(control(remote_toggle), BM_GETCHECK, 0, 0) != BST_UNCHECKED ||
            IsWindowEnabled(control(remote_test)) || remote_) return false;
        SendMessageW(control(remote_toggle), BM_SETCHECK, BST_CHECKED, 0);
        toggle_shortcuts();
        if (SendMessageW(control(remote_toggle), BM_GETCHECK, 0, 0) != BST_UNCHECKED ||
            value(remote_message).find(L"pairing key") == std::wstring::npos || remote_) return false;
        no_receiver_found();
        if (value(status) != L"No Receiver found" ||
            value(status_hint).find(L"manually") == std::wstring::npos ||
            value(host) != L"127.0.0.1" || value(port) != L"5000")
            return false;
        receivers_ = {{"192.0.2.10", 5001}};
        select_receiver(0);
        if (value(status) != L"Receiver found" || value(host) != L"192.0.2.10" || value(port) != L"5001")
            return false;
        SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(host, CBN_EDITCHANGE),
                     reinterpret_cast<LPARAM>(control(host)));
        if (value(status) != L"Manual destination") return false;
        send_progress_.capture_ready(true);
        show_sender_progress();
        if (value(status) != L"Waiting for Receiver's crop") return false;
        send_progress_.crop_ready();
        show_sender_progress();
        if (value(status) != L"Waiting to send the first frame") return false;
        send_progress_.first_frame_sent();
        show_sender_progress();
        if (value(status) != L"Frames sent locally" ||
            value(status_hint).find(L"does not confirm delivery") == std::wstring::npos)
            return false;
        using namespace receiver_stats_wire;
        send_progress_.publish_receiver(
            Sample{{7, 2}, model_ready | video_live | mouse_ready, 320, 320, 64000, 62000, 5600, 1500,
                   7600, 105, 2, 1});
        show_receiver_stats();
        if (value(status_hint).find(L"Video 64.0 FPS") == std::wstring::npos ||
            value(status_hint).find(L"Detection 62.0 FPS") == std::wstring::npos ||
            value(status_hint).find(L"2 incomplete") == std::wstring::npos)
            return false;
        send_progress_.reset();
        show_receiver_stats();
        return value(status) == L"Starting sender...";
    }
    ~Window() {
        stop_.store(true);
        if (worker_.joinable()) worker_.join();
        restore_streams();
        if (font_) DeleteObject(font_);
        if (title_font_) DeleteObject(title_font_);
    }
    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
        Window* self = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, wp, lp);
        try {
            switch (message) {
            case WM_CREATE: self->create(); return 0;
            case WM_SIZE: if (wp != SIZE_MINIMIZED) self->layout(); return 0;
            case WM_DPICHANGED: {
                self->dpi_ = HIWORD(wp);
                const auto* rect = reinterpret_cast<const RECT*>(lp);
                SetWindowPos(hwnd, nullptr, rect->left, rect->top, rect->right - rect->left,
                             rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
                self->fonts(); self->layout(); return 0;
            }
            case WM_GETMINMAXINFO: {
                auto* limits = reinterpret_cast<MINMAXINFO*>(lp);
                limits->ptMinTrackSize = {self->scale(656), self->scale(755)};
                return 0;
            }
            case WM_COMMAND:
                if (LOWORD(wp) == remote_toggle && HIWORD(wp) == BN_CLICKED) self->toggle_shortcuts();
                if (LOWORD(wp) == remote_test && HIWORD(wp) == BN_CLICKED)
                    self->trigger_shortcut(remote_shortcuts::Action::test);
                if (LOWORD(wp) == start && HIWORD(wp) == BN_CLICKED) self->start_sender();
                if (LOWORD(wp) == stop && HIWORD(wp) == BN_CLICKED) self->request_stop();
                if (LOWORD(wp) == discover && HIWORD(wp) == BN_CLICKED) self->discover_receivers();
                if (LOWORD(wp) == host && HIWORD(wp) == CBN_SELCHANGE) {
                    const auto index = SendMessageW(self->control(host), CB_GETCURSEL, 0, 0);
                    if (index >= 0) self->select_receiver(size_t(index));
                }
                if (LOWORD(wp) == host && HIWORD(wp) == CBN_EDITCHANGE && self->remote_)
                    self->disable_shortcuts(L"Receiver address changed. Pair with the new Receiver to use shortcuts.");
                if ((LOWORD(wp) == host && HIWORD(wp) == CBN_EDITCHANGE) ||
                    (LOWORD(wp) == port && HIWORD(wp) == EN_CHANGE)) {
                    if (!self->worker_.joinable() && !self->discovery_.valid() && self->control(status))
                        self->show_feedback(L"Manual destination", L"Check the IPv4 address and video port, then click Start sending.");
                }
                if (LOWORD(wp) == refresh && HIWORD(wp) == BN_CLICKED && !self->worker_.joinable() && !self->discovery_.valid()) self->refresh_displays();
                if (LOWORD(wp) == method && HIWORD(wp) == CBN_SELCHANGE) self->method_description();
                if (LOWORD(wp) == automatic && HIWORD(wp) == BN_CLICKED)
                    self->enable_settings(!self->worker_.joinable() && !self->discovery_.valid());
                return 0;
            case WM_HOTKEY:
                if (wp >= first_hotkey && wp - first_hotkey < self->hotkeys_.size()) {
                    const auto index = wp - first_hotkey;
                    const auto action = remote_shortcuts::Action(index);
                    const bool right_alt = (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;
                    // AltGr can look like Ctrl+Alt on Windows. Do not treat it as an arm gesture.
                    if (self->hotkeys_[index] && !self->wait_release_[index] && !right_alt &&
                        (action != remote_shortcuts::Action::arm ||
                         ((GetAsyncKeyState(VK_LMENU) & 0x8000) &&
                          GetTickCount() - DWORD(GetMessageTime()) < 200)))
                        self->trigger_shortcut(action);
                }
                return 0;
            case WM_TIMER: self->tick(); return 0;
            case WM_CLOSE:
                if (self->worker_.joinable()) {
                    self->closing_ = true;
                    self->request_stop();
                    self->enable_settings(false);
                } else DestroyWindow(hwnd);
                return 0;
            case WM_DESTROY:
                self->clear_hotkeys();
                self->remote_.reset();
                KillTimer(hwnd, 1);
                PostQuitMessage(0);
                return 0;
            }
        } catch (const std::exception& error) {
            MessageBoxW(hwnd, wide(error.what()).c_str(), L"FrameSender", MB_OK | MB_ICONERROR);
            if (message == WM_CREATE) return -1;
        }
        return DefWindowProcW(hwnd, message, wp, lp);
    }
};
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command_line, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    WNDCLASSW wc{};
    wc.lpfnWndProc = Window::procedure;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = L"FrameSenderWindow";
    if (!RegisterClassW(&wc)) return 1;
    const bool self_test = std::wstring_view(command_line) == L"--self-test";
    Window state(self_test);
    const UINT dpi = GetDpiForSystem();
    const HWND hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, L"FrameSender",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(656, int(dpi), 96),
        MulDiv(802, int(dpi), 96), nullptr, nullptr, instance, &state);
    if (!hwnd) return 1;
    // CI verifies native controls and defaults without starting capture/networking.
    if (self_test) {
        const bool valid = GetDlgItem(hwnd, start) && GetDlgItem(hwnd, activity) &&
            GetDlgItem(hwnd, discover) && IsWindowEnabled(GetDlgItem(hwnd, discover)) &&
            (GetWindowLongPtrW(GetDlgItem(hwnd, host), GWL_STYLE) & CBS_DROPDOWN) == CBS_DROPDOWN &&
            SendDlgItemMessageW(hwnd, method, CB_GETCOUNT, 0, 0) == 3 &&
            SendDlgItemMessageW(hwnd, pixel_format, CB_GETCOUNT, 0, 0) == 2 &&
            SendDlgItemMessageW(hwnd, pixel_format, CB_GETCURSEL, 0, 0) == 0 &&
            SendDlgItemMessageW(hwnd, automatic, BM_GETCHECK, 0, 0) == BST_CHECKED &&
            !IsWindowEnabled(GetDlgItem(hwnd, width)) && !IsWindowEnabled(GetDlgItem(hwnd, stop)) &&
            state.self_test_feedback();
        DestroyWindow(hwnd);
        return valid ? 0 : 1;
    }
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    MSG message{};
    int result;
    while ((result = int(GetMessageW(&message, nullptr, 0, 0))) > 0) {
        if (!IsDialogMessageW(hwnd, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return result < 0 ? 1 : int(message.wParam);
}
