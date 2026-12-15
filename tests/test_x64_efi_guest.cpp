#include "x64_efi_guest.h"
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>

using u64=std::uint64_t;
void check(bool ok,const char *msg) { if (!ok) {std::cerr<<msg<<'\n';std::exit(1);} }
void put(std::vector<std::uint8_t> &v,u64 p,u64 x,unsigned n=8) {for(unsigned i=0;i<n;++i)v[size_t(p+i)]=std::uint8_t(x>>(8*i));}
u64 get(const std::vector<std::uint8_t> &v,u64 p,unsigned n=8) {u64 x=0;for(unsigned i=0;i<n;++i)x|=u64(v[size_t(p+i)])<<(8*i);return x;}
struct Program {
    std::vector<std::uint8_t> code;
    void byte(std::uint8_t b){code.push_back(b);}
    void mov(unsigned reg,u64 value){byte(reg>=8?0x49:0x48);byte(std::uint8_t(0xb8+(reg&7)));for(int i=0;i<8;++i)byte(std::uint8_t(value>>(8*i)));}
    void call(u64 target){mov(0,target);byte(0xff);byte(0xd0);}
    void save(u64 address){mov(3,address);byte(0x48);byte(0x89);byte(0x03);}
    void load_rdx(u64 address){mov(3,address);byte(0x48);byte(0x8b);byte(0x13);}
    void map() {
        mov(1,0x1000);mov(2,0x1100);mov(8,0x1010);mov(9,0x1020);
        mov(0,0x1030);byte(0x48);byte(0x89);byte(0x44);byte(0x24);byte(0x20);
        call(X64EfiGuest::memory_map);
    }
};
int main(){
    using G=X64EfiGuest;using E=X64EfiMemory;
    std::vector<std::uint8_t> ram(0x200000);X64BootServices model(0x100000,256);
    E efi(model,ram,0x1234);G guest(ram,efi);Program p;
    put(ram,0x1000,120);put(ram,0x1040,0x17ffff);
    p.map();p.save(0x1050); // map key 1
    p.mov(1,1);p.mov(2,2);p.mov(8,2);p.mov(9,0x1040);p.call(G::allocate);p.save(0x1058);
    p.mov(1,0x1234);p.load_rdx(0x1010);p.call(G::exit);p.save(0x1060); // stale key
    p.mov(0,120);p.save(0x1000);p.map();p.save(0x1068);
    p.mov(1,0x1234);p.load_rdx(0x1010);p.call(G::exit);p.save(0x1070);p.byte(0xf4);
    std::copy(p.code.begin(),p.code.end(),ram.begin()+0x100);
    auto result=guest.run(0x100,0x3000,1000);
    check(!std::strcmp(result.stop,"halted") && result.call_count==5 && result.dropped_calls==0,"guest did not reach halt");
    check(get(ram,0x1050)==E::success && get(ram,0x1058)==E::success && get(ram,0x1060)==E::invalid_parameter &&
          get(ram,0x1068)==E::success && get(ram,0x1070)==E::success,"service statuses differ");
    check(model.exited() && get(ram,0x1040)==0x17e000 && get(ram,0x1000)==120 &&
          get(ram,0x1010)==2 && get(ram,0x1020)==40 && get(ram,0x1030,4)==1,"guest memory/state incorrect");
    check(result.calls[0].target==G::memory_map && result.calls[2].result==E::invalid_parameter &&
          result.calls[4].target==G::exit && result.registers[4]==0x3000,"call record or stack incorrect");
    check(get(ram,0x2ff8)!=0 && get(ram,0x3020)==0x1030,"return address or fifth argument incorrect");

    X64BootServices other(0x100000,256);E other_efi(other,ram,0x1234);G negative(ram,other_efi);
    auto stopped=negative.run(0x100,0x3000,1);check(!std::strcmp(stopped.stop,"step_limit") && stopped.steps==1,"step bound failed");
    ram[0x400]=0xff;ram[0x401]=0xd0;
    stopped=negative.run(0x400,0x3000,10);check(!std::strcmp(stopped.stop,"unsupported_call") && stopped.steps==0,"unknown call accepted");
    Program bad;bad.call(G::memory_map);std::copy(bad.code.begin(),bad.code.end(),ram.begin()+0x500);
    stopped=negative.run(0x500,0x3001,10);check(!std::strcmp(stopped.stop,"stack_fault") && stopped.steps==1 && !other.exited(),"misaligned stack accepted");
    ram.back()=0x48;stopped=negative.run(ram.size()-1,0x3000,1);
    check(!std::strcmp(stopped.stop,"fetch_fault") && stopped.steps==0,"truncated instruction executed");
    stopped=negative.run(0x100,0x3000,0);check(!std::strcmp(stopped.stop,"invalid_limit"),"zero limit accepted");
    std::cout<<"synthetic x64 guest exercised EFI memory call gates; no candidate boot\n";
}
