// SPDX-License-Identifier: GPL-3.0-or-later
#include <dlfcn.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
struct Api {
    void* h;
    void* (*create)();
    void (*destroy)(void*);
    void (*reset)(void*, const uint8_t*, size_t);
    void (*host_write)(void*, uint16_t, uint8_t);
    uint8_t (*host_read)(void*, uint16_t);
    void (*running)(void*, bool);
    void (*advance)(void*, int);
    void (*buttons)(void*, uint16_t, uint16_t);
    void (*vblank)(void*, bool);
    void (*command)(void*);
    size_t (*state_size)(void*);
    size_t (*state)(void*, uint8_t*, size_t);
    void (*commit_audio)(void*);
    uint64_t (*audio_hash)(void*);
    size_t (*audio_count)(void*);
    size_t (*audio_nonzero)(void*);
};
bool load(const char* p, Api& a){
    a.h=dlopen(p,RTLD_NOW|RTLD_LOCAL); if(!a.h){fprintf(stderr,"%s\n",dlerror());return false;}
#define S(f,n) a.f=reinterpret_cast<decltype(a.f)>(dlsym(a.h,n)); if(!a.f){fprintf(stderr,"missing %s\n",n);return false;}
    S(create,"a_create") S(destroy,"a_destroy") S(reset,"a_reset")
    S(host_write,"a_host_write") S(host_read,"a_host_read") S(running,"a_running")
    S(advance,"a_advance") S(buttons,"a_buttons") S(vblank,"a_vblank")
    S(command,"a_command") S(state_size,"a_state_size") S(state,"a_state")
    S(commit_audio,"a_commit_audio") S(audio_hash,"a_audio_hash") S(audio_count,"a_audio_count")
    S(audio_nonzero,"a_audio_nonzero")
#undef S
    return true;
}
uint64_t rng=0x9E3779B97F4A7C15ULL;
uint32_t rnd(){rng^=rng<<13;rng^=rng>>7;rng^=rng<<17;return uint32_t(rng>>16);}

struct Prog { std::vector<uint8_t> b; size_t loop; size_t jmp; };
void emit(Prog& p, std::initializer_list<uint8_t> xs){ for(uint8_t x:xs) p.b.push_back(x); }
Prog make_program(uint8_t nlo, uint8_t nhi, bool timer, bool one_shot) {
    Prog p;
    // Sampler register writes: address then data at $0420/$0422.
    auto reg=[&](uint8_t r, uint8_t v){ emit(p,{0xA9,r,0x8D,0x20,0x04,0xA9,v,0x8D,0x22,0x04}); };
    reg(0x20, 0x40);      // pitch low, channel 0
    reg(0x30, 0x01);      // pitch high, channel 0
    reg(0x60, 0x01);      // start high, channel 0
    reg(0x70, 0x00);      // start low: $0100 << 6 = $4000
    reg(0x50, one_shot ? 0x03 : 0x01); // length / loop mode
    reg(0x90, one_shot ? 0x01 : 0x00); // DMA flag
    reg(0xE0, 0xFF);      // volume, channel 0
    reg(0x17, 0x10);      // key on channel 0
    if (timer) {
        reg(0x11, nlo); reg(0x12, nhi); reg(0x14, 0x40); // timer on
    }
    emit(p,{0x58}); // CLI
    p.loop=p.b.size();
    emit(p,{0xAD,0x02,0x04});          // LDA $0402 (pad 0)
    emit(p,{0x8D,0x00,0x03});          // STA $0300
    emit(p,{0xEE,0x00,0x03});          // INC $0300
    emit(p,{0xAD,0x04,0x04});          // LDA $0404 (latch 0)
    emit(p,{0x8D,0x01,0x03});          // STA $0301
    emit(p,{0xA9,0x0C,0x8D,0x07,0x04,0xA9,0x00,0x8D,0x07,0x04}); // clock pads
    p.jmp=p.b.size();
    emit(p,{0x4C,0x00,0x00});          // JMP loop
    p.b[p.jmp+1]=static_cast<uint8_t>(p.loop & 0xFF);
    p.b[p.jmp+2]=static_cast<uint8_t>(p.loop >> 8);
    return p;
}
int main(int argc,char**argv){
    Api a,b; if(!load(argv[1],a)||!load(argv[2],b)) return 2;
    int scenarios=argc>3?atoi(argv[3]):40;
    int rounds=argc>4?atoi(argv[4]):400;
    void *pa=a.create(),*pb=b.create();
    std::vector<uint8_t> sa(a.state_size(pa)), sb(b.state_size(pb));
    std::vector<uint8_t> bios(0x4000);
    for(int s=0;s<scenarios;s++){
        for(auto& x:bios) x=static_cast<uint8_t>(rnd());
        a.reset(pa,bios.data(),bios.size()); b.reset(pb,bios.data(),bios.size());
        const uint8_t nlo=static_cast<uint8_t>(rnd()), nhi=static_cast<uint8_t>(rnd());
        const bool timer=(s%5)!=0, one_shot=(s&1)!=0;
        Prog p=make_program(nlo,nhi,timer,one_shot);
        // Append an RTI handler at $0200 and vectors.
        for(size_t i=0;i<p.b.size();i++){ a.host_write(pa,(uint16_t)i,p.b[i]); b.host_write(pb,(uint16_t)i,p.b[i]); }
        a.host_write(pa,0x0200,0x40); b.host_write(pb,0x0200,0x40);
        for(int v=0xFFFA;v<=0xFFFF;v++){ a.host_write(pa,(uint16_t)v,0x00); b.host_write(pb,(uint16_t)v,0x00); }
        for(int v=0xFFFC;v<=0xFFFD;v++){ a.host_write(pa,(uint16_t)v,0x00); b.host_write(pb,(uint16_t)v,0x00); }
        for(int v=0xFFFE;v<=0xFFFF;v++){ a.host_write(pa,(uint16_t)v,0x00); b.host_write(pb,(uint16_t)v,0x00); }
        a.host_write(pa,0xFFFE,0x00); b.host_write(pb,0xFFFE,0x00);
        a.host_write(pa,0xFFFF,0x02); b.host_write(pb,0xFFFF,0x02);
        a.host_write(pa,0xFFFA,0x00); b.host_write(pb,0xFFFA,0x00);
        a.host_write(pa,0xFFFB,0x02); b.host_write(pb,0xFFFB,0x02);
        a.running(pa,true); b.running(pb,true);
        bool running=true;
        for(int r=0;r<rounds;r++){
            const int n=1+static_cast<int>(rnd()%3000);
            if((rnd()&31)==0){ running=!running; a.running(pa,running); b.running(pb,running); }
            if((rnd()&7)==0){ const uint16_t b0=static_cast<uint16_t>(rnd()), b1=static_cast<uint16_t>(rnd()); a.buttons(pa,b0,b1); b.buttons(pb,b0,b1); }
            if((rnd()&15)==0){ a.vblank(pa,true); b.vblank(pb,true); }
            if((rnd()&23)==0){ a.command(pa); b.command(pb); }
            { const uint16_t off=static_cast<uint16_t>(0x0404+(rnd()&1)); const uint8_t v=static_cast<uint8_t>(rnd());
              a.host_write(pa,off,v); b.host_write(pb,off,v); }
            a.advance(pa,n); b.advance(pb,n);
            a.commit_audio(pa); b.commit_audio(pb);
            const size_t na=a.state(pa,sa.data(),sa.size());
            const size_t nb=b.state(pb,sb.data(),sb.size());
            if(na!=nb||std::memcmp(sa.data(),sb.data(),na)!=0){
                fprintf(stderr,"APU STATE MISMATCH scenario=%d round=%d size %zu/%zu\n",s,r,na,nb);
                size_t k=0; while(k<na&&k<nb&&sa[k]==sb[k]) k++;
                if(k<na&&k<nb) fprintf(stderr," first diff %zu: %02x/%02x\n",k,sa[k],sb[k]);
                return 1;
            }
            if(a.audio_hash(pa)!=b.audio_hash(pb)||a.audio_count(pa)!=b.audio_count(pb)){
                fprintf(stderr,"APU AUDIO MISMATCH scenario=%d round=%d\n",s,r); return 1;
            }
        }
    }
    const size_t nonzero = a.audio_nonzero(pa);
    const size_t nonzero_b = b.audio_nonzero(pb);
    a.destroy(pa); b.destroy(pb);
    if (nonzero == 0 || nonzero != nonzero_b) {
        fprintf(stderr, "APU AUDIO COVERAGE MISMATCH nonzero %zu/%zu\n",
                nonzero, nonzero_b);
        return 1;
    }
    printf("apu differential fuzz passed: %d scenarios x %d rounds (%zu nonzero samples)\n",
           scenarios, rounds, nonzero);
    return 0;
}
