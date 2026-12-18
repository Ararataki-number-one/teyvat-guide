// Independent scalar oracle for the R5 predicates. None of the candidate-row
// reduction, SIMD marker selection, or production mask routines is called here.
#include "tracker/preprocess.hpp"
#include "tracker/ncc.hpp"
#include "tracker/patch.hpp"
#include "synthetic.hpp"
#include <iostream>
#include <random>

namespace {
using namespace gt;
void require(bool ok,const char *what) {if(!ok) throw std::runtime_error(what);}
bool reference_veto(int r,int g,int b,bool cyan,bool central) {
    int hi=std::max({r,g,b}),lo=std::min({r,g,b});
    bool dynamic=hi>=158 && 3*(hi-lo)>=hi &&
        ((r>=g-26 && g>135 && r-b>65 && g-b>35) ||
         (b>=g-12 && b-r>65 && g>75));
    if(!cyan) return dynamic;
    bool pointer=central?(b>185 && g>165 && r<115 && b-r>=75):(r<90 && g>180 && b>200);
    return pointer || (dynamic && (b-r>132 || r-b>100));
}
void reference(const Frame &f,const Query &q,bool cyan,bool fast) {
    require(q.cyan_player==cyan,"cyan core (9 of 25) selection");
    int ox=fast?f.w/2-q.radius:0,oy=fast?f.h/2-q.radius:0;
    const auto &g=fast?q.gray[0]:q.raw;
    const int w=g.w,h=g.h,aperture=std::min(f.w,f.h)/8;
    require(w==(fast?2*q.radius+1:f.w) && h==(fast?2*q.radius+1:f.h),"source extent");
    Plane y0,m;
    y0.init(w,h);m.init(w,h);
    for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
        auto p=f.pixel(ox+x,oy+y);
        if(f.channels==1) {y0.row(y)[x]=*p;m.row(y)[x]=255;continue;}
        int red=p[f.rgb?0:2],blue=p[f.rgb?2:0],green=p[1];
        y0.row(y)[x]=byte((77*red+150*green+29*blue+128)/256);
        int dx=x+ox-f.w/2,dy=y+oy-f.h/2;
        m.row(y)[x]=reference_veto(red,green,blue,cyan,dx*dx+dy*dy<=aperture*aperture)?0:255;
    }
    require(g.data==y0.data,"luminance differs from R5");
    // Full raster walk, including all dark rows. No prefilter.
    const int rr=std::clamp(std::min(f.w,f.h)/17,4,18),pad=(rr+1)/2;
    if(f.channels>=3) for(int y=rr;y<h-rr;y+=2) for(int x=rr;x<w-rr;x+=2) {
        auto p=f.pixel(ox+x,oy+y);
        const int lo=std::min({p[0],p[1],p[2]}),hi=std::max({p[0],p[1],p[2]});
        if(y0.row(y)[x]<224 || lo<214 || hi-lo>30) continue;
        int dark=0;
        for(int a=-1;a<=1;++a) for(int b=-1;b<=1;++b) dark+=y0.row(y+a*rr)[x+b*rr]<162;
        if(dark>=3) for(int row=y-pad;row<=y+pad;++row)
            for(int col=x-pad;col<=x+pad;++col) m.row(row)[col]=0;
    }
    require(m.data==q.mask.data,"glyph/pointer veto differs from full R5 raster");
}
void queries() {
    std::mt19937 random(0x721c6813u);
    int checked=0;
    for(auto [w,h]:{std::pair{240,240},std::pair{241,225},std::pair{184,184},
                     std::pair{140,140},std::pair{66,61},std::pair{2048,79},std::pair{81,2048}})
    for(int mode=0;mode<4;++mode) for(int batch=0;batch<3;++batch) {
        // Three independent color formats have the same physical pixels.
        std::vector<std::array<byte,3>> rgb(w*h);
        for(auto &p:rgb) {
            if(batch==0) for(auto &c:p) c=byte(random());
            else if(batch==1) p.fill(byte(random()%152));
            else p.fill(byte(211+random()%45)); // bright snow
        }
        if(batch==1) {
            const int d=std::clamp(std::min(w,h)/17,4,18);
            for(int y=d;y<h-d;y+=2) if(random()%4==0) {
                int x=d+2*(random()%((w-2*d)/2));
                rgb[y*w+x].fill(byte(223+random()%2)); // strict threshold
            }
        }
        const int aperture=std::min(w,h)/8;
        for(int y=-aperture-1;y<=aperture+1;++y)
            for(int x=-aperture-1;x<=aperture+1;++x) {
                auto &p=rgb[(h/2+y)*w+w/2+x];
                // Required distinction: this weak cyan is retained outside.
                if(x*x+y*y>aperture*aperture-6) p={111,166,186};
                if(std::abs(x)<=2 && std::abs(y)<=2) p={55,55,55};
            }
        int hits=mode==0?8:mode==1?9:mode==2?24:0;
        if(hits) rgb[(h/2)*w+w/2]={111,166,186};
        for(int i=0;i<25;++i) {
            if(i==12) continue;
            if((mode==3) || --hits>0) rgb[(h/2+i/5-2)*w+w/2+i%5-2]={65,205,240};
        }
        for(bool warp:{false,true}) {
            Query compared;
            for(int fmt:{4,3,5,1}) {
                int channels=fmt==5?3:fmt,stride=w*channels+7;
                std::vector<byte> data(std::size_t(stride)*h+1,0xe2);
                Frame f{data.data()+1,w,h,stride,channels,fmt==5};
                for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
                    auto p=data.data()+1+y*stride+x*channels;
                    const auto &s=rgb[y*w+x];
                    if(channels==1) *p=s[1];
                    else {
                        p[0]=s[f.rgb?0:2];p[1]=s[1];p[2]=s[f.rgb?2:0];
                        if(channels==4) p[3]=byte(random());
                    }
                }
                Query q;
                q.process(f,warp?1.43:1.,warp?37.25:0.,0);
                bool fast=!warp && q.radius<w/2 && q.radius<h/2;
                reference(f,q,channels!=1 && (mode==1 || mode==2),fast);
                if(fmt==4) compared=std::move(q);
                else if(channels!=1)
                    require(compared.gray[0].data==q.gray[0].data &&
                            compared.weight[0].data==q.weight[0].data && compared.bright==q.bright,
                            "RGB/BGR/BGRA warp and weights differ");
                ++checked;
            }
        }
    }
    std::cout<<"R5 full-mask oracle: "<<checked<<" frames including warped, grayscale, "
                "RGB/BGR/BGRA, cyan threshold, glyph rows, odd strides, 2048px limits\n";
}
void recenter() {
    synth::Scratch tmp;
    auto file=tmp.dir/"move.gmap";
    gt::build_map(file,1,2.,[](unsigned){return synth::terrain(763,594,123);});
    Map map(file);
    Plane g,e,aux,auxe,ref,refe;
    int x=-27,y=-42;
    map.region(0,0,x,y,368,353,g,&e);
    int count=0;
    for(int direction:{-1,1}) for(int step:{-181,-119,-51,-1,0,1,53,123,185})
        for(int move:{-83,-1,0,1,85,194}) {
            int nx=std::clamp(x+direction*step,-158,731);
            int ny=std::clamp(y+direction*move,-129,561);
            move_patch(map,0,nx,ny,nx-x,ny-y,g,e,aux,auxe);
            map.region(0,0,nx,ny,368,353,ref,&refe);
            require(g.data==ref.data && e.data==refe.data,"overlap differs from full GMAP region");
            x=nx;y=ny;++count;
        }
    std::cout<<"Recenter parity: "<<count<<" map moves, gray + edge, clamped borders and jumps\n";
}
void vectors() {
    for(int y=-48;y<=48;++y) for(int x=-48;x<=48;++x) if(x*x+y*y>=4) {
        int old=int(degrees(std::atan2(double(x),double(-y))*180/std::numbers::pi+5)/10)%36;
        require(heading_bin(x,y)==old,"white-arrow histogram bin changed");
    }
#ifdef GT_HAS_AVX2
    if(fast_ncc()!=avx2_ncc) return;
    std::mt19937 random(7302);
    std::array<byte,8192> pixels{};
    for(auto &p:pixels) p=byte(random());
    Kernel k{};
    for(int i=0;i<4096;++i) {
        auto &s=k.samples[i];
        s={int(random()%4096),float(1+random()%255)/255.f,float(int(random()%255)-127)/2};
        k.sum_w+=s.weight;k.variance+=s.centered*s.centered;
        if(i==0 || i%97==0 || i==4095) {
            k.size=i+1;
            auto three=avx2_polish_rows(k,pixels.data()+5,381);
            for(int j=0;j<3;++j)
                require(three[j]==avx2_ncc(k,pixels.data()+5+381*j),"batched NCC mismatch");
        }
    }
    std::array<byte,4*273> src{};
    std::array<byte,274> gray{},mask{};
    int rows=0;
    for(int len=1;len<=273;++len) for(int cyan=0;cyan<2;++cyan) {
        const int cx=len/2,dy=len%47-23,aperture=20;
        for(int test=0;test<4;++test) {
            src.fill(223);
            if(test==1) std::fill_n(&src[(len-1)*4],3,224);
            if(test==2) std::fill_n(&src[4*(len/2)],3,224);
            if(test==3) for(int i=0;i<len;++i) {
                src[4*i]=186;src[4*i+1]=166;src[4*i+2]=111;
            }
            gray[len]=mask[len]=42;
            bool bright=avx2_unpack_bgra(src.data(),len,gray.data(),mask.data(),cyan,cx,dy,aperture);
            require(bright==(test==1 || test==2),"missed Y=224 or accepted Y=223");
            require(gray[len]==42 && mask[len]==42,"tail write outside row");
            for(int i=0;i<len;++i) {
                int dx=i-cx;
                require(mask[i]==((test==3 && (!cyan || dx*dx+dy*dy<=aperture*aperture))?0:255),
                        "cyan aperture lane");
            }
            ++rows;
        }
    }
    // Exhaust the entire byte-color cube, including saturation ties,
    // unequal RGB extrema and both cyan thresholds. Ignore alpha.
    for(int r=0;r<256;++r) for(int g=0;g<256;++g) {
        for(int b=0;b<256;++b) {
            src[4*b]=byte(b);src[4*b+1]=byte(g);src[4*b+2]=byte(r);src[4*b+3]=byte(b^r);
        }
        for(int palette=0;palette<3;++palette) {
            bool bright=avx2_unpack_bgra(src.data(),256,gray.data(),mask.data(),palette!=0,128,
                                          palette==1?0:200,128);
            bool any=false;
            for(int b=0;b<256;++b) {
                int y=(r*77+g*150+b*29+128)/256;
                require(gray[b]==y && mask[b]==(reference_veto(r,g,b,palette!=0,palette==1)?0:255),
                        "AVX2 vs scalar color cube");
                any|=y>=224;
            }
            require(bright==any,"AVX2 vs scalar row reduction");
        }
    }
    std::cout<<"AVX2 parity: 16,777,216 RGB colors x 3 palettes; "<<rows<<" lane/tail tests\n";
#endif
}
}
int main() try {
    queries();vectors();recenter();
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}

