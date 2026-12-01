// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdlib>
#include <dlfcn.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
struct Api {
    void* h;
    void* (*create)();
    void (*destroy)(void*);
    uint8_t* (*mem)(void*);
    void (*set)(void*,uint8_t,uint8_t,uint8_t,uint8_t,uint8_t,uint16_t,bool,bool);
    int (*step)(void*);
    void (*get)(void*,uint8_t*);
    size_t (*log)(void*,uint32_t*,size_t);
};
bool load(const char* p, Api& a){
    a.h=dlopen(p,RTLD_NOW|RTLD_LOCAL); if(!a.h){fprintf(stderr,"%s\n",dlerror());return false;}
#define S(f,n) a.f=reinterpret_cast<decltype(a.f)>(dlsym(a.h,n)); if(!a.f){fprintf(stderr,"missing %s\n",n);return false;}
    S(create,"c_create") S(destroy,"c_destroy") S(mem,"c_mem") S(set,"c_set")
    S(step,"c_step") S(get,"c_get") S(log,"c_log")
#undef S
    return true;
}
uint64_t rng=0x243F6A8885A308D3ULL;
uint32_t rnd(){rng^=rng<<13;rng^=rng>>7;rng^=rng<<17;return uint32_t(rng>>16);}
int main(int argc,char**argv){
    Api a,b;
    if(!load(argv[1],a)||!load(argv[2],b)) return 2;
    int scenarios=argc>3?atoi(argv[3]):200;
    int steps=argc>4?atoi(argv[4]):400;
    void *pa=a.create(),*pb=b.create();
    uint8_t* ma=a.mem(pa); uint8_t* mb=b.mem(pb);
    std::vector<uint32_t> la(4<<20), lb(4<<20);
    uint8_t ra[9], rb[9];
    for(int s=0;s<scenarios;s++){
        for(int i=0;i<65536;i++) ma[i]=mb[i]=static_cast<uint8_t>(rnd());
        uint8_t A=rnd(),X=rnd(),Y=rnd(),SP=rnd(),F=rnd(),irq=rnd()&1,nmi=rnd()&1;
        uint16_t PC=rnd();
        for(int t=0;t<steps;t++){
            if((rnd()&31)==0){ irq=rnd()&1; nmi=rnd()&1; }
            a.set(pa,A,X,Y,SP,F,PC,irq,nmi);
            b.set(pb,A,X,Y,SP,F,PC,irq,nmi);
            const int ca=a.step(pa), cb=b.step(pb);
            a.get(pa,ra); b.get(pb,rb);
            if(ca!=cb || std::memcmp(ra,rb,9)!=0){
                fprintf(stderr,"REG/CYCLE MISMATCH scenario=%d step=%d cyc %d/%d\n",s,t,ca,cb);
                return 1;
            }
            const size_t na=a.log(pa,la.data(),la.size());
            const size_t nb=b.log(pb,lb.data(),lb.size());
            if(na!=nb || (na && std::memcmp(la.data(),lb.data(),na*4)!=0)){
                fprintf(stderr,"BUS MISMATCH scenario=%d step=%d logs %zu/%zu\n",s,t,na,nb);
                size_t k=0; while(k<na&&k<nb&&la[k]==lb[k]) k++;
                if(k<na&&k<nb) fprintf(stderr," first diff %zu: %08x/%08x\n",k,la[k],lb[k]);
                return 1;
            }
            A=ra[0]; X=ra[1]; Y=ra[2]; SP=ra[3]; F=ra[4]; irq=ra[5]; nmi=ra[6];
            PC=ra[7]|(ra[8]<<8);
        }
    }
    a.destroy(pa); b.destroy(pb);
    printf("m6502 differential fuzz passed: %d scenarios x %d steps\n",scenarios,steps);
    return 0;
}
