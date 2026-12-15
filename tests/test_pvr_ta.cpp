// Synthetic TA records, independent of any guest image.
#include "board_pvr_ta.h"
#include <cstdio>

using namespace boothush::board;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"TA assertion %d: %s\n",__LINE__,#x); return 1; } } while(0)

int main() {
    MemoryBank bank;
    bank.data.resize(8u<<20);
    bank.activity.capacity = bank.capacity_bytes = bank.usable_bytes = bank.data.size();
    PvrTa ta;
    std::vector<uint8_t> rgb(640*480*3,29);
    auto write=[&](unsigned reg,unsigned value){ return ta.write(reg,value,bank); };
    auto begin=[&](){ return write(0x144,0x80000000); };
    auto vertex=[](float x, float y, bool end) {
        uint32_t a,b;
        std::memcpy(&a,&x,4); std::memcpy(&b,&y,4);
        return std::array<uint32_t,8>{end?0xf0000000u:0xe0000000u,a,b,0x3f800000,0,0,0xffff0000,0};
    };
    std::array<std::array<uint32_t,8>,6> stream{{
        {0x80840002,0xc0000000,0x20800000,0,0,0,0,0},
        vertex(8,8,false),vertex(8,46,false),vertex(54,8,false),vertex(54,46,true),{}
    }};
    auto send=[&](const auto &packet) {
        for(auto word:packet) if(!ta.push(word)) return false;
        return true;
    };
    CHECK(ta.publish(bank,rgb) && rgb[0]==29);
    CHECK(!ta.push(0) && !write(0x14,1) && !write(0x48,3) && !write(0x4c,80));
    CHECK(!write(0x60,1) && !write(0x60,bank.data.size()-32));
    CHECK(write(0x48,1) && write(0x4c,160) && write(0x60,1<<20));
    CHECK(begin() && !send(stream[1]));
    CHECK(begin() && send(stream[0]) && send(stream[1]) && !send(stream[4]));
    auto invalid=stream[2];
    invalid[2]=0x7fc00000;
    CHECK(begin() && send(stream[0]) && !send(invalid));
    CHECK(begin() && send(stream[0]) && send(stream[1]) && !send(stream[0]));
    CHECK(begin() && !write(0x1000,3) && !write(0x1004,28));
    CHECK(write(0x1000,bank.data.size()-32) && !write(0x1004,64));
    CHECK(begin());
    for(const auto &packet:stream) CHECK(send(packet));
    CHECK(write(0x14,1) && !write(0x14,1) && ta.renders==1 && ta.triangles==2);
    CHECK(ta.publish(bank,rgb) && ta.visible_pixels==38*46);
    const auto first=rgb;
    for(unsigned i=0;i<640*480;++i) {
        unsigned x=i%640,y=i/640;
        if(x>=8 && x<54 && y>=8 && y<46)
            CHECK(rgb[3*i]==255 && rgb[3*i+1]==0 && rgb[3*i+2]==0);
        else CHECK(rgb[3*i]==29 && rgb[3*i+1]==29 && rgb[3*i+2]==29);
    }
    unsigned offset=0;
    for(const auto &packet:stream)
        for(auto word:packet) for(int b=0;b<32;b+=8) bank.data[offset++]=uint8_t(word>>b);
    CHECK(begin() && write(0x1000,0) && write(0x1004,offset));
    std::fill_n(bank.data.begin(),offset,0); // DMA snapshots the command stream.
    CHECK(write(0x14,1) && ta.renders==2 && ta.dma_words==48 && ta.lists==2);
    std::fill(rgb.begin(),rgb.end(),29);
    CHECK(ta.publish(bank,rgb) && rgb==first);
    uint32_t count=0;
    CHECK(ta.read(0x100c,count) && count==2);
    CHECK(!ta.read(0x109c,count) && !write(0x109c,0));
    return 0;
}
