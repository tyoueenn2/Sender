// Windows loopback benchmark. No remote traffic, display capture or input injection.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "udp_frames.hpp"
#include "readback.hpp"
#include "transport_codec.hpp"
#ifdef UVF_FULL_RECEIVER
#include "receiver/protocol.hpp"
#endif
#include <chrono>
#include <cmath>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <random>
#include <string>

using namespace frame_sender;
using Clock = std::chrono::steady_clock;
using Buffer = std::vector<uint8_t>;
static double ms(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double,std::milli>(b-a).count();
}
static double percentile(std::vector<double> values, double p) {
    std::sort(values.begin(), values.end());
    return values.at(size_t(std::ceil(p * values.size())) - 1);
}

struct Socket {
    SOCKET fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ~Socket() { closesocket(fd); }
    void option(int key, int value) {
        if (setsockopt(fd,SOL_SOCKET,key,reinterpret_cast<char*>(&value),sizeof(value)))
            throw std::runtime_error("UDP socket setup failed");
    }
};
struct Loopback {
    Socket rx, tx;
#ifdef UVF_FULL_RECEIVER
    receiver::Reassembler assembler;
    std::shared_ptr<const receiver::Frame> result;
#else
    uvf::Decoder decoder;
    Buffer packed, decoded;
#endif
    Loopback() {
        sockaddr_in addr{};
        addr.sin_family=AF_INET;
        addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        int len=sizeof(addr);
        rx.option(SO_RCVBUF,8*1024*1024);
        rx.option(SO_RCVTIMEO,100);
        tx.option(SO_SNDBUF,2*1024*1024);
        if (bind(rx.fd,reinterpret_cast<sockaddr*>(&addr),len) ||
            getsockname(rx.fd,reinterpret_cast<sockaddr*>(&addr),&len) ||
            connect(tx.fd,reinterpret_cast<sockaddr*>(&addr),len))
            throw std::runtime_error("Cannot create UDP loopback");
        u_long nonblocking=1;
        if (ioctlsocket(tx.fd,FIONBIO,&nonblocking)) throw std::runtime_error("Nonblocking UDP unavailable");
#ifdef UVF_FULL_RECEIVER
        assembler.reset(1);
#else
        packed.reserve(uvf::max_payload);
        decoded.resize(3*1024*1024);
#endif
    }

    struct Receipt { bool ok=false; double decode=0; Clock::time_point end{}; };
    Receipt receive(uint32_t seq, unsigned side, PixelFormat mode) {
        std::array<uint8_t,1400> p{};
#ifndef UVF_FULL_RECEIVER
        std::array<bool,4096> seen{};
        size_t received=0;
#else
        (void)side; (void)mode;
        result.reset();
#endif
        const auto deadline=Clock::now()+std::chrono::milliseconds(500);
        while (Clock::now()<deadline) {
            int n=recv(rx.fd,reinterpret_cast<char*>(p.data()),int(p.size()),0);
            if (n<=48) return {};
            if (cursor_protocol::u32(p.data()+16)!=seq) continue;
            const auto start=Clock::now();
#ifdef UVF_FULL_RECEIVER
            result=assembler.accept({p.data(),size_t(n)},receiver::now_ns());
            if (!result) continue;
#else
            const auto bytes=cursor_protocol::u32(p.data()+32), off=cursor_protocol::u32(p.data()+40);
            if (std::memcmp(p.data(),"UVF1",4) || p[5]!=uint8_t(mode) || bytes>uvf::max_payload ||
                off>=bytes || off%frame_stride || size_t(n-48)!=std::min<size_t>(frame_stride,bytes-off))
                return {};
            if (!received) packed.resize(bytes);
            if (packed.size()!=bytes) return {};
            if (seen[off/frame_stride]) continue;
            seen[off/frame_stride]=true;
            std::memcpy(packed.data()+off,p.data()+48,n-48);
            received+=n-48;
            if (received!=bytes) continue;
            if (mode>=PixelFormat::rgb565 && !decoder.decode(packed,side,side,uint8_t(mode),decoded))
                return {};
#endif
            const auto end=Clock::now();
            return {true,ms(start,end),end};
        }
        return {};
    }
};

struct Stats {
    std::vector<double> loop, projected, sizes, enc, dec, wire;
};
// Explicit --desktop samples just the requested center crop in memory.
// Capture stays outside the timer so all formats see exactly the same pixels.
static void sample_desktop(Buffer& image,int side) {
    const int w=GetSystemMetrics(SM_CXSCREEN),h=GetSystemMetrics(SM_CYSCREEN);
    if (w<side || h<side) throw std::runtime_error("Crop exceeds primary display");
    HDC screen=GetDC(nullptr);
    if (!screen) throw std::runtime_error("Desktop unavailable");
    HDC mem=CreateCompatibleDC(screen);
    HBITMAP bmp=CreateCompatibleBitmap(screen,side,side);
    HGDIOBJ old=mem && bmp ? SelectObject(mem,bmp) : nullptr;
    bool ok=old && BitBlt(mem,0,0,side,side,screen,(w-side)/2,(h-side)/2,SRCCOPY);
    if (old) SelectObject(mem,old);
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=side;
    info.bmiHeader.biHeight=-side;
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    ok=ok && GetDIBits(mem,bmp,0,side,image.data(),&info,DIB_RGB_COLORS)==side;
    if (bmp) DeleteObject(bmp);
    if (mem) DeleteDC(mem);
    ReleaseDC(nullptr,screen);
    if (!ok) throw std::runtime_error("Unable to sample primary display");
}

int run_transport_benchmark(int argc,char** argv) try {
    bool desktop=false;
    int side=640, frames=100, mbps=1000, fps=120;
    std::ifstream input;
    std::ofstream csv;
    for (int i=1;i<argc;++i) {
        std::string k=argv[i];
        if (k=="--desktop") { desktop=true; continue; }
        if (k=="--help") {
            std::cout<<"transport_benchmark [--size 640] [--frames 100] [--mbps 1000] [--fps 120] "
                        "[--desktop | --input frames.bgra] [--csv samples.csv]\n"
                        "Input: consecutive square BGRA crops. Default: synthetic scenes. No remote traffic.\n";
            return 0;
        }
        if (++i>=argc) throw std::runtime_error("Missing argument");
        if (k=="--input") {
            input.open(argv[i],std::ios::binary);
            if (!input) throw std::runtime_error("Cannot read BGRA input");
        } else if (k=="--csv") {
            if (std::ifstream(argv[i]).good()) throw std::runtime_error("Choose a new CSV path");
            csv.open(argv[i]);
            if (!csv) throw std::runtime_error("Cannot write CSV");
            csv<<"frame,format,bytes,packets,encode_ms,final_packet_ms,loop_ms,wire_ms,projected_ms,ok\n";
        } else {
            size_t consumed=0;
            int v=std::stoi(argv[i],&consumed);
            if (consumed!=std::strlen(argv[i]) || v<1) throw std::runtime_error("Invalid positive integer");
            if (k=="--size") side=v;
            else if (k=="--frames") frames=v;
            else if (k=="--mbps") mbps=v;
            else if (k=="--fps") fps=v;
            else throw std::runtime_error("Unknown argument: "+k);
        }
    }
    if (side>1024 || frames>10000 || fps>1000) throw std::runtime_error("Maximum size 1024, frames 10000, fps 1000");
    if (desktop && input.is_open()) throw std::runtime_error("Choose --desktop or --input");
    if (desktop) SetProcessDPIAware();
    WSADATA ws{};
    if (WSAStartup(MAKEWORD(2,2),&ws)) throw std::runtime_error("Winsock unavailable");
    struct Cleanup { ~Cleanup(){WSACleanup();} } cleanup;
    Loopback loop;
    UdpFrameWriter writer(loop.tx.fd);
    uvf::Encoder encoder;
    CapturedFrame rgb;
    rgb.width=rgb.height=uint16_t(side);
    rgb.format=PixelFormat::rgb24;
    Buffer image(size_t(side)*side*4);
    std::array<PixelFormat,4> formats{PixelFormat::bgra,PixelFormat::rgb24,PixelFormat::rgb565,PixelFormat::jpeg98};
    const auto order=formats;
    std::array<Stats,5> stats;
    std::mt19937 rng(42);
    uint32_t seq=0;
    std::cout<<side<<"x"<<side<<" "<<mbps<<" Mb/s, "<<fps<<" FPS target, "
             <<(desktop?"primary desktop":input.is_open()?"BGRA replay":"synthetic")<<", "<<frames<<" samples/format, "
#ifdef UVF_FULL_RECEIVER
             <<"Receiver Reassembler"
#else
             <<"local decoder"
#endif
             <<"\n";
    for (int i=-5;i<frames;++i) {
        if (desktop) sample_desktop(image,side);
        else if (input.is_open()) {
            if (i==-5 || i>=0) {
                if (i==0) input.seekg(0);
                if (!input.read(reinterpret_cast<char*>(image.data()),image.size()))
                    throw std::runtime_error("Need one full BGRA crop per requested frame");
            }
        } else {
            for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
                auto* p=image.data()+4*(y*side+x);
                unsigned noise=rng()%((i%3==0)?64:8);
                p[0]=uint8_t(y+noise); p[1]=uint8_t(x+noise+i);
                p[2]=uint8_t(((x/28+y/28)%2)*120+noise); p[3]=255;
            }
        }
        std::shuffle(formats.begin(),formats.end(),rng);
        for (auto mode : formats) {
            ++seq;
            std::promise<void> ready;
            auto started=ready.get_future();
            auto job=std::async(std::launch::async,[&]{
                ready.set_value();
                return loop.receive(seq,side,mode);
            });
            started.wait();
            const auto start=Clock::now();
            FrameView view{uint16_t(side),uint16_t(side),1,mode,image};
            if (mode==PixelFormat::rgb24) {
                read_pixels(rgb,image.data(),side*4,false);
                view.pixels=rgb.pixels;
            } else if (mode!=PixelFormat::bgra)
                view.pixels=encoder.encode(image,side,side,uint8_t(mode));
            const auto packed=Clock::now();
            auto sent=writer.write(view,1,seq);
            auto got=job.get();
            if (i<0) continue;
            const auto bytes=view.pixels.size();
            const auto packets=fragment_count(view,1);
            const double wire=(bytes+114.0*packets)*.008/mbps;
            const double enc=ms(start,packed);
            const bool ok=got.ok && sent.complete;
            const double local=ok?ms(start,got.end):0;
            const double projected=ok?local+wire:0;
            if (csv.is_open())
                csv<<i<<','<<format_name(mode)<<','<<bytes<<','<<packets<<','<<enc<<','<<got.decode
                   <<','<<local<<','<<wire<<','<<projected<<','<<ok<<'\n';
            auto& s=stats[uint8_t(mode)];
            s.sizes.push_back(double(bytes)); s.wire.push_back(wire);
            if (!ok) continue;
            s.enc.push_back(enc); s.dec.push_back(got.decode);
            s.loop.push_back(local); s.projected.push_back(projected);
        }
    }
    std::cout<<std::fixed<<std::setprecision(3)
             <<"format   ok   bytes50  encode50  final50  UDP50  UDP95  wire95  estimate50  estimate95  estimate99 (ms)\n";
    double best=1e99;
    const char* winner=nullptr;
    for (auto mode:order) {
        auto& s=stats[uint8_t(mode)];
        std::cout<<format_name(mode)<<" "<<s.loop.size()<<"/"<<frames;
        if (s.loop.empty()) { std::cout<<" no completed frames\n"; continue; }
        double p95=percentile(s.projected,.95);
        std::cout<<" "<<size_t(percentile(s.sizes,.5))<<" "<<percentile(s.enc,.5)<<" "<<percentile(s.dec,.5)
                 <<" "<<percentile(s.loop,.5)<<" "<<percentile(s.loop,.95)<<" "<<percentile(s.wire,.95)
                 <<" "<<percentile(s.projected,.5)<<" "<<p95<<" "<<percentile(s.projected,.99);
        if (s.loop.size()!=size_t(frames)) std::cout<<" excluded: drops";
        else if (percentile(s.wire,.95)>=std::min(20.,1000./fps)) std::cout<<" excluded: wire budget";
        else if (std::max(percentile(s.enc,.95),percentile(s.dec,.95))>=1000./fps)
            std::cout<<" excluded: codec budget";
        else if (p95<best) { best=p95;winner=format_name(mode); }
        std::cout<<"\n";
    }
    if (csv.is_open()) { csv.flush(); if (!csv) throw std::runtime_error("CSV write failed"); }
    std::cout<<"Lowest estimated P95 among eligible formats: "<<(winner?winner:"none")
             <<"\nEstimate = local UDP + ideal serialization. No capture, inference, accuracy or remote timing.\n";
    return winner?0:2;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';return 1;
}

#ifndef UVF_CLI
int main(int argc,char** argv) { return run_transport_benchmark(argc,argv); }
#endif
