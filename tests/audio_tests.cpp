#include "../src/spike/wire.h"
#include <stdexcept>
void require(bool ok) { if (!ok) throw std::runtime_error("Spike audio regression"); }
int main() {
    using namespace spike_wire;
    static_assert(port == 39572 && sizeof(Packet) == 520);
    Block input{1.25};
    input.x[0] = -2; input.x[1] = .5f; input.x[239] = 2;
    Packet p;
    p.session = 123;
    p.sequence = 42;
    p.encode(input, 1.26);
    const auto* bytes = reinterpret_cast<const unsigned char*>(&p);
    require(!memcmp(bytes,"SUA1",4) && bytes[4]==1 && bytes[8]==123 && bytes[16]==42);
    require(p.origin==1250000 && p.remote==1260000);
    require(bytes[40]==1 && bytes[41]==128 && bytes[42]==255 && bytes[43]==63);
    require(bytes[518]==255 && bytes[519]==127);
    require(p.valid(520,pcm) && !p.valid(519,pcm) && !p.valid(520,ping));
    Converter converter;
    unsigned blocks=0;
    for(int i=0;i<4410;i++) converter.sample(.25f,1.+i/44100.,44100.,[&](Block b){
        require(abs(b.t-(1.+blocks*.005))<1e-7 && b.x.back()==.25f);
        ++blocks;
    });
    require(blocks>=19 && blocks<=20);
}
