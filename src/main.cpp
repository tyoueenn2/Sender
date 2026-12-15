#include "sender.hpp"
#include <string_view>
int run_transport_benchmark(int argc,char** argv);

int main(int argc, char** argv) {
    if (argc>1 && std::string_view(argv[1])=="--benchmark")
        return run_transport_benchmark(argc-1,argv+1);
    return frame_sender::run_cli(argc, argv);
}
