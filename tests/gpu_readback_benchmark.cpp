// Standalone Windows benchmark using synthetic D3D11 textures and localhost.
// g++ -std=c++20 -O3 -static tests/gpu_readback_benchmark.cpp -ld3d11 -lws2_32 -o gpu_bench.exe
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "../src/udp_frames.hpp"
#include "../src/gpu_readback.hpp"
#include <cstdlib>
#include <stdexcept>
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

using namespace frame_sender;
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
static void check(bool ok, const char* detail) {
    if (!ok) throw std::runtime_error(detail);
}

static void run(ID3D11Device* device, ID3D11DeviceContext* ctx, int width, int repetitions,
                PixelFormat format = PixelFormat::bgra, bool low_latency = false) {
    // A centered subregion, distinct textures and a nonzero origin like both GPU backends.
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = width + 64;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    std::array<ComPtr<ID3D11Texture2D>, 4> sources;
    std::array<CapturedFrame, 4> reference;
    for (unsigned i = 0; i < sources.size(); ++i) {
        std::vector<uint8_t> image(desc.Width * desc.Height * 4);
        for (size_t j = 0; j < image.size(); ++j) image[j] = uint8_t((j * 17 + i * 41 + j / 37) % 251);
        D3D11_SUBRESOURCE_DATA init{image.data(), desc.Width * 4, 0};
        check(SUCCEEDED(device->CreateTexture2D(&desc, &init, &sources[i])), "source");
        reference[i].format = format;
        reference[i].width = reference[i].height = uint16_t(width);
        read_pixels(reference[i], image.data() + (32 * desc.Width + 32) * 4, desc.Width * 4, false);
    }
    desc.Width = desc.Height = width;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    check(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)), "staging");
    D3D11_BOX box{32,32,0,UINT(width + 32),UINT(width + 32),1};
    SOCKET rx = socket(AF_INET, SOCK_DGRAM, 0), tx = socket(AF_INET, SOCK_DGRAM, 0);
    int capacity = 8 << 20, timeout = 2000;
    check(!setsockopt(rx,SOL_SOCKET,SO_RCVBUF,(char*)&capacity,sizeof capacity), "rcvbuf");
    check(!setsockopt(rx,SOL_SOCKET,SO_RCVTIMEO,(char*)&timeout,sizeof timeout), "timeout");
    capacity = 2 << 20;
    check(!setsockopt(tx,SOL_SOCKET,SO_SNDBUF,(char*)&capacity,sizeof capacity), "sndbuf");
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int len = sizeof addr;
    check(!bind(rx,(sockaddr*)&addr,len) && !getsockname(rx,(sockaddr*)&addr,&len), "bind");
    check(!connect(tx,(sockaddr*)&addr,len), "connect");
    u_long nonblock = 1;
    check(!ioctlsocket(tx,FIONBIO,&nonblock), "nonblocking");
    UdpFrameWriter writer(tx);
    std::atomic<int> completed{0};
    Clock::time_point received;
    constexpr int warmup = 20;
    const int total = warmup + repetitions * 2;
    std::thread reader([&] {
        std::array<uint8_t,2048> packet{};
        for (int seq = 0; seq < total; ++seq) {
            const auto& expected = reference[(seq / 2) % 4];
            auto result = send_frame_fragments(expected, 77, seq, [&](auto h, auto pixels) {
                int n = recv(rx, reinterpret_cast<char*>(packet.data()), int(packet.size()), 0);
                check(n == int(h.size() + pixels.size()), "packet length or timeout");
                check(!std::memcmp(h.data(), packet.data(), h.size()) &&
                      !std::memcmp(pixels.data(), packet.data() + h.size(), pixels.size()), "packet mismatch");
                return size_t(n);
            });
            check(result.complete, "incomplete");
            received = Clock::now();
            completed.store(seq + 1);
            completed.notify_one();
        }
    });
    CapturedFrame scratch;
    scratch.format = format;
    scratch.width = scratch.height = uint16_t(width);
    std::vector<double> submit[2], arrival[2], prep[2];
    unsigned pitch = 0;
    for (int seq = 0; seq < total; ++seq) {
        const bool direct = (seq & 1) != ((seq / 2) & 1);
        const auto start = Clock::now();
        ctx->CopySubresourceRegion(staging.Get(),0,0,0,0,sources[(seq / 2) % 4].Get(),0,&box);
        const auto mapped = Clock::now();
        GpuReadback readback;
        if (direct) {
            check(SUCCEEDED(readback.map(ctx, staging.Get(), scratch, low_latency)), "map");
        } else {
            D3D11_MAPPED_SUBRESOURCE m{};
            check(SUCCEEDED(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&m)), "map");
            pitch = m.RowPitch;
            read_pixels(scratch, m.pData, pitch, false);
            ctx->Unmap(staging.Get(),0);
        }
        const auto view = readback.view(scratch);
        const bool borrowed = view.pixels.data() != scratch.pixels.data();
        const auto ready = Clock::now();
        auto result = writer.write(view,77,seq);
        readback.release();
        const auto sent = Clock::now();
        check(result.complete, "submission failed");
        check(borrowed == (direct && format == PixelFormat::bgra && pitch == unsigned(width * 4)),
              "unexpected mapping path");
        completed.wait(seq);
        if (seq >= warmup) {
            prep[direct].push_back(std::chrono::duration<double,std::micro>(ready - mapped).count());
            submit[direct].push_back(std::chrono::duration<double,std::micro>(sent - start).count());
            arrival[direct].push_back(std::chrono::duration<double,std::micro>(received - start).count());
        }
    }
    reader.join();
    closesocket(tx);
    closesocket(rx);
    auto percentile = [](auto& v, int p) {
        std::sort(v.begin(), v.end());
        return v[(v.size() * p - 1) / 100];
    };
    for (int i : {0,1}) {
        const char* method = i ? (low_latency ? "direct-low-latency" : "direct") : "copy";
        std::printf("%d,%u,%s,%d,%.2f,%.2f,%.2f,%.2f,%.2f\n",width,pitch,method,repetitions,
                    percentile(prep[i],50),percentile(submit[i],50),percentile(submit[i],95),
                    percentile(arrival[i],50),percentile(arrival[i],95));
        std::fflush(stdout);
    }
}

int main(int argc,char** argv) {
    WSADATA data{};
    check(!WSAStartup(MAKEWORD(2,2),&data), "startup");
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    const bool verify = argc > 1 && std::strcmp(argv[1], "--verify") == 0;
    for (auto driver : {D3D_DRIVER_TYPE_HARDWARE,D3D_DRIVER_TYPE_WARP}) {
        if (verify && driver != D3D_DRIVER_TYPE_WARP) continue;
        HRESULT hr = D3D11CreateDevice(nullptr,driver,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context);
        if (SUCCEEDED(hr)) {
            std::fprintf(stderr,"D3D11 %s\n", driver==D3D_DRIVER_TYPE_HARDWARE?"hardware":"WARP");
            break;
        }
        std::fprintf(stderr,"D3D11 failed: %08lx\n",static_cast<unsigned long>(hr));
    }
    check(device.Get()!=nullptr, "no D3D11");
    std::puts("width,pitch,method,frames,map_to_ready_p50_us,submit_p50_us,submit_p95_us,arrival_p50_us,arrival_p95_us");
    if (verify) {
        for (bool low_latency : {false, true})
            for (auto format : {PixelFormat::bgra, PixelFormat::rgb24})
                for (int width : {64, 65}) run(device.Get(), context.Get(), width, 4, format, low_latency);
    } else {
        const int repeats = argc > 1 ? std::atoi(argv[1]) : 300;
        check(repeats > 0 && repeats <= 10000, "expected 1 to 10000 repetitions");
        for (int width : {320, 640, 960}) run(device.Get(), context.Get(), width, repeats);
    }
    WSACleanup();
}
