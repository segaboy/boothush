#pragma once
#include "board_pvr_tiles.h"
#include "board_memory.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace boothush::board {
// PVR2 packed-colour polygon lists. Board MMIO +0x1000 is the DMA
// adapter, not a retail PVR register. Both inputs share the same FIFO.
struct PvrTa {
    PvrTiles raster;
    using Vertex = PvrTiles::Vertex;
    using Triangle = PvrTiles::Triangle;
    static constexpr uint32_t frame_bytes=640*480*2, vram_bytes=8u<<20;
    static constexpr size_t max_words=262144, max_triangles=8192;
    uint32_t target=0, displayed=0, mode=0, stride=0, source=0;
    uint64_t renders=0, vertices=0, triangles=0, lists=0, headers=0;
    uint64_t fifo_words=0, dma_words=0, visible_pixels=0, display_reads=0, writes=0;
    const char *error=nullptr;

    bool read(uint32_t reg, uint32_t &value) const {
        switch(reg) {
        case 0x48: value=mode; break;
        case 0x4c: value=stride; break;
        case 0x60: value=target; break;
        case 0x1000: value=source; break;
        case 0x1008: value=(collecting?1u:0u)|(ended?2u:0u)|(renders?4u:0u); break;
        case 0x100c: value=static_cast<uint32_t>(renders); break;
        default: return false;
        }
        return true;
    }

    bool write(uint32_t reg,uint32_t value,MemoryBank &bank) {
        ++writes;
        switch(reg) {
        case 0x48:
            if(value!=1) return fail("PVR2 requires RGB565 render mode");
            mode=value;
            break;
        case 0x4c:
            if(value!=160) return fail("PVR2 requires a 1280-byte render stride");
            stride=value;
            break;
        case 0x60:
            if((value&7) || value>vram_bytes-frame_bytes) return fail("PVR2 render target outside VRAM");
            target=value;
            break;
        case 0x144:
            if(value!=0x80000000) return fail("bad PVR2 TA init strobe");
            commands.clear();
            used=words=strip=0;
            collecting=true; ended=polygon=false;
            error=nullptr;
            break;
        case 0x1000:
            if((value&31) || value>=vram_bytes) return fail("PVR2 DMA address");
            source=value;
            break;
        case 0x1004:
            return dma(value,bank);
        case 0x14:
            if(value!=1 || !ended || used || mode!=1 || stride!=160 ||
               bank.data.size()!=vram_bytes || bank.usable_bytes!=vram_bytes)
                return fail("PVR2 render without completed list or destination");
            if(!raster.render(commands,bank,target))
                return fail(raster.error ? raster.error : "PVR2 tile error");
            displayed=target;
            ++renders;
            ended=false;
            break;
        default: return fail("unsupported PVR2 TA register");
        }
        return true;
    }

    bool push(uint32_t value) {
        ++fifo_words;
        return feed(value);
    }

    bool publish(MemoryBank &bank,std::vector<uint8_t> &rgb) {
        if(!renders) return true;
        if(rgb.size()!=640*480*3 || bank.data.size()!=vram_bytes ||
           displayed>vram_bytes-frame_bytes) return fail("PVR2 overlay bounds");
        const auto *in=bank.data.data()+displayed;
        uint64_t count=0;
        mark_bank_read(bank,displayed,frame_bytes);
        bank.read_count+=frame_bytes/2-1;
        display_reads+=frame_bytes/2;
        // Fully transparent runs still count as display reads. Inspect live
        // memory, since the CPUs can update the target after STARTRENDER.
        for(unsigned first=0;first<640*480;first+=8) {
            uint64_t lo,hi;
            std::memcpy(&lo,in+first*2,8);
            std::memcpy(&hi,in+first*2+8,8);
            if(!(lo|hi)) continue;
            for(unsigned i=first;i<first+8;++i) {
                unsigned c=in[2*i]|(unsigned(in[2*i+1])<<8);
                if(!c) continue;
                unsigned r=c>>11,g=(c>>5)&63,b=c&31;
                rgb[i*3]=uint8_t((r<<3)|(r>>2));
                rgb[i*3+1]=uint8_t((g<<2)|(g>>4));
                rgb[i*3+2]=uint8_t((b<<3)|(b>>2));
                ++count;
            }
        }
        visible_pixels+=count;
        return true;
    }

private:
    std::vector<Triangle> commands;
    std::array<uint32_t,8> packet{};
    uint32_t pcw=0,isp=0,tsp=0,tcw=0;
    unsigned used=0,words=0,strip=0;
    bool collecting=false,ended=false,polygon=false;
    Vertex prev[2]{};

    bool fail(const char *why) { error=why; return false; }
    static float fp(uint32_t value) {
        float f;
        static_assert(sizeof(f)==sizeof(value));
        std::memcpy(&f,&value,4);
        return f;
    }

    bool dma(uint32_t bytes,MemoryBank &bank) {
        if(!collecting || used || !bytes || (bytes&31) || bytes>vram_bytes-source ||
           bytes/4>max_words-words || bank.data.size()!=vram_bytes || bank.usable_bytes!=vram_bytes)
            return fail("invalid PVR2 DMA span or state");
        const uint8_t *p=bank.data.data()+source;
        uint32_t pos=0;
        bool good=true;
        // The DMA checks above guarantee whole, packet-aligned transfers.
        // A word after list end still faults on its first 32-bit read.
        do {
            if (!collecting) {
                pos+=4;
                good=fail("TA list not open or too large");
                break;
            }
            if constexpr (std::endian::native==std::endian::little) {
                std::memcpy(packet.data(),p+pos,32);
            } else {
                for(unsigned i=0;i<8;++i) {
                    const auto *src=p+pos+i*4;
                    packet[i]=uint32_t(src[0])|(uint32_t(src[1])<<8)|
                              (uint32_t(src[2])<<16)|(uint32_t(src[3])<<24);
                }
            }
            pos+=32;
            words+=8;
            good=submit();
        } while(good && pos<bytes);
        mark_bank_read(bank,source,pos);
        bank.read_count+=pos/4-1;
        dma_words+=pos/4;
        return good;
    }

    bool feed(uint32_t value) {
        if(!collecting || words==max_words) return fail("TA list not open or too large");
        ++words;
        packet[used++]=value;
        if(used<8) return true;
        used=0;
        return submit();
    }

    bool submit() {
        const uint32_t code=packet[0];
        if(code==0) {
            if(strip || commands.empty() || !polygon) return fail("empty or truncated TA strip");
            for(unsigned i=1;i<8;++i) if(packet[i]) return fail("bad TA list end");
            ++lists;
            collecting=false; ended=true;
            return true;
        }
        if((code>>29)==4) {
            if(strip || (code & ~0x0408000eu)!=0x80840000u ||
               (isp && polygon && (pcw^code)&0x07000000u))
                return fail("unsupported polygon control or interrupted strip");
            pcw=code; isp=packet[1]; tsp=packet[2]; tcw=packet[3];
            polygon=true;
            ++headers;
            return true;
        }
        if(!polygon || (code!=0xe0000000 && code!=0xf0000000))
            return fail("unsupported TA parameter");
        Vertex v{fp(packet[1]),fp(packet[2]),fp(packet[3]),fp(packet[4]),fp(packet[5]),
                 packet[6],packet[7]};
        if(!std::isfinite(v.x)||!std::isfinite(v.y)||!std::isfinite(v.z)||v.z<=0 ||
           ((pcw&8) && (!std::isfinite(v.u)||!std::isfinite(v.v))))
            return fail("invalid TA vertex");
        ++vertices;
        if(strip>=2) {
            if(commands.size()>=max_triangles) return fail("TA triangle limit");
            commands.push_back({prev[0],prev[1],v,pcw,isp,tsp,tcw});
            ++triangles;
        }
        prev[strip&1]=v;
        ++strip;
        if(code==0xf0000000) {
            if(strip<3) return fail("short TA triangle strip");
            strip=0;
        }
        return true;
    }
};
} // namespace boothush::board
