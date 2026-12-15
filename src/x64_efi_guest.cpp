#include "x64_efi_guest.h"

using u64 = X64EfiGuest::u64;
bool X64EfiGuest::range(u64 p, u64 n) const { return p <= ram_.size() && n <= ram_.size()-p; }
u64 X64EfiGuest::read(u64 p, unsigned n) const {
    u64 v=0; for (unsigned i=0;i<n;++i) v |= u64(ram_[size_t(p+i)]) << (8*i); return v;
}
void X64EfiGuest::write(u64 p, u64 v, unsigned n) {
    for (unsigned i=0;i<n;++i) ram_[size_t(p+i)]=std::uint8_t(v>>(8*i));
}
X64EfiGuest::Result X64EfiGuest::run(u64 entry, u64 stack, u64 limit) {
    Result out; out.rip=entry; out.registers[4]=stack;
    auto &r=out.registers;
    if (!limit || limit>1000000) { out.stop="invalid_limit"; return out; }
    while (out.steps<limit) {
        const u64 ip=out.rip;
        if (!range(ip,1)) { out.stop="fetch_fault";out.fault=ip;break; }
        const auto op=ram_[size_t(ip)];
        if (op==0xf4) { out.stop="halted"; ++out.steps; ++out.rip; break; }
        if (op==0x48 || op==0x49) {
            if (!range(ip,2)) { out.stop="fetch_fault";out.fault=ip;break; }
            const auto b=ram_[size_t(ip+1)];
            if (b>=0xb8 && b<=0xbf) {
                if (!range(ip,10)) { out.stop="fetch_fault";out.fault=ip;break; }
                r[(b-0xb8)+(op==0x49?8:0)]=read(ip+2,8);out.rip+=10;
            } else if (op==0x48 && b==0x8b) {
                if (!range(ip,3)) { out.stop="fetch_fault";out.fault=ip;break; }
                const auto m=ram_[size_t(ip+2)];
                if ((m&0xc0)!=0 || (m&7)==4 || (m&7)==5) { out.stop="unsupported_instruction";break; }
                const u64 address=r[m&7];
                if (!range(address,8)) { out.stop="read_fault";out.fault=address;break; }
                r[(m>>3)&7]=read(address,8);out.rip+=3;
            } else if (op==0x48 && b==0x89) {
                if (!range(ip,3)) { out.stop="fetch_fault";out.fault=ip;break; }
                const auto m=ram_[size_t(ip+2)]; u64 address=0, len=3;
                if (m==0x44) {
                    if (!range(ip,5)) { out.stop="fetch_fault";out.fault=ip;break; }
                    if (ram_[size_t(ip+3)]!=0x24) {out.stop="unsupported_instruction";break;}
                    address=r[4]+u64(std::int64_t(std::int8_t(ram_[size_t(ip+4)])));len=5;
                } else if ((m&0xc0)==0 && (m&7)!=4 && (m&7)!=5) address=r[m&7];
                else {out.stop="unsupported_instruction";break;}
                if (!range(address,8)) {out.stop="write_fault";out.fault=address;break;}
                write(address,r[(m>>3)&7],8);out.rip+=len;
            } else {out.stop="unsupported_instruction";break;}
        } else if (op==0xff) {
            if (!range(ip,2)) {out.stop="fetch_fault";out.fault=ip;break;}
            const auto m=ram_[size_t(ip+1)];
            if (m<0xd0 || m>0xd7) {out.stop="unsupported_instruction";break;}
            const u64 target=r[m-0xd0], sp=r[4];
            if (target!=allocate && target!=free && target!=memory_map && target!=exit) {out.stop="unsupported_call";out.fault=target;break;}
            // Before CALL, the caller provides aligned home space and, for GetMemoryMap, argument five.
            const u64 needed=target==memory_map ? 40 : 32;
            if ((sp&15) || sp<8 || !range(sp-8,8) || !range(sp,needed)) {out.stop="stack_fault";out.fault=sp;break;}
            write(sp-8,ip+2,8);r[4]=sp-8;
            u64 result=0;
            if (target==allocate) result=efi_.allocate_pages(r[1],r[2],r[8],r[9]);
            else if (target==free) result=efi_.free_pages(r[1],r[2]);
            else if (target==memory_map) result=efi_.get_memory_map(r[1],r[2],r[8],r[9],read(sp+32,8));
            else result=efi_.exit_boot_services(r[1],r[2]);
            r[0]=result;r[4]=sp;out.rip=read(sp-8,8);
            if (out.call_count<out.calls.size()) out.calls[out.call_count++]={target,result};
            else ++out.dropped_calls;
        } else {out.stop="unsupported_instruction";break;}
        ++out.steps;
    }
    return out;
}
