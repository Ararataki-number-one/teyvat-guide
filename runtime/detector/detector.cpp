#include "detector.hpp"

namespace tg {
namespace {
int light(const Byte *p) {return (77*p[2]+150*p[1]+29*p[0]+128)>>8;}
bool neutral(const Byte *p,int low) {
    int lo=std::min({p[0],p[1],p[2]});
    return lo>=low && std::max({p[0],p[1],p[2]})-lo<=53;
}
// Separated hue families, with luminance floors below those of the R1 head.
// A route subtype is an expectation, never an observation or an automatic mark.
enum Hue { amber, ice, violet, rose, none };
Hue hue(const Byte *p) {
    int b=p[0],g=p[1],r=p[2];
    if(r>=125 && g>=80 && r+23>=g && r-b>=40 && g-b>=22) return amber;
    if(b>=120 && g>=80 && b+42>=g && b-r>=37 && g-r>=10) return ice;
    if(b>=120 && r>=68 && b-g>=29 && r>=g+7 && b>=r-13) return violet;
    if(r>=130 && b>=75 && r>=g+35 && b>=g+10) return rose;
    return none;
}
constexpr unsigned bit(int k) {return 1u<<k;}
constexpr unsigned gold=bit(amber),blue=bit(ice),purple=bit(violet),pink=bit(rose),white=bit(none);
unsigned colors(Kind k,bool loot) {
    switch(k) {
    case Kind::chest: return loot?gold|blue|purple|pink:gold;
    case Kind::investigate: return loot?gold:white;
    case Kind::oculus: return loot?blue|gold:0;
    case Kind::wingdrop: return blue|purple;
    case Kind::button: return loot?gold|pink:white|gold|pink;
    case Kind::blueprint: return loot?blue:white|blue;
    case Kind::mora: return loot?gold:white|gold;
    case Kind::spincrystal: return loot?gold|purple:white|gold;
    default: return 0;
    }
}
struct Keycap { int x{-1},y{},size{},paper{235}; };
Keycap prompt_slot(const Buffer<300,120> &prompt) {
    // Find a light border and locally darker F strokes, even after exposure shifts.
    // Search edges first to avoid treating an arbitrary white-filled area as a key.
    // Use the local upper luminance quantile of the key search strip. This
    // disqualifies mid-gray map/text patches in bright scenes without
    // imposing a fixed "white" value on darkened key faces.
    std::array<int,32> upper{};
    for(int y=1;y<120;y+=3) for(int x=1;x<116;x+=3) ++upper[light(prompt.at(x,y))>>3];
    int bin=31,acc=0;
    for(;bin>0;--bin) if((acc+=upper[bin])>=16) break;
    const int paper_floor=std::max(140,8*bin*83/100);
    for(int y=1;y<=105;++y) for(int x=1;x<90;++x) {
        const auto *p=prompt.at(x,y);
        if(!neutral(p,115)) continue;
        int level=light(p);
        if(level-light(prompt.at(x-1,y))<24 && level-light(prompt.at(x,y-1))<24) continue;
        for(int s=14;s<=36 && y+s<=120;++s) {
            if(!neutral(prompt.at(x+s-1,y+s-1),115)) continue;
            auto at=[&](int u,int v){return prompt.at(x+u*s/10,y+v*s/10);};
            auto border=[&](int u,int v){return neutral(at(u,v),std::max(115,level*3/5));};
            auto ink=[&](int u,int v){return light(at(u,v))+std::max(36,level/5)<=level;};
            if(border(1,4)+border(8,4)+border(5,1)+border(5,8)+border(7,7)<4) continue;
            if(ink(3,3)+ink(3,5)+ink(3,7)+ink(5,3)+ink(5,5)<4) continue;
            std::array<int,5> paper{light(at(1,4)),light(at(8,4)),light(at(5,1)),light(at(5,8)),light(at(7,7))};
            std::sort(paper.begin(),paper.end());
            if(paper[2]<paper_floor || paper[2]+25<level) continue;
            return {x,y,s,paper[2]};
        }
    }
    return {};
}
bool projectable(const Target &t) {
    return std::isfinite(t.map_x) && std::isfinite(t.map_y) &&
           std::hypot(t.map_x-120,t.map_y-120)<=108;
}
bool star_visible(const Buffer<240,240> &map,const Target &t) {
    int cx=int(std::lround(t.map_x)),cy=int(std::lround(t.map_y));
    for(int y=std::max(6,cy-9);y<=std::min(233,cy+9);++y)
        for(int x=std::max(6,cx-9);x<=std::min(233,cx+9);++x) {
            if((x-cx)*(x-cx)+(y-cy)*(y-cy)>81 || !neutral(map.at(x,y),158)) continue;
            int supported=0,contrast=0;
            // A white plus on dark terrain and a white plus outlined on snow
            // both have paired, darker flanks. A bright flat patch does not.
            for(auto [u,v]:std::array<std::pair<int,int>,4>{{{1,0},{-1,0},{0,1},{0,-1}}}) {
                auto at=[&](int r,int side){return map.at(x+r*u-side*v,y+r*v+side*u);};
                int good=0;
                for(int r=2;r<=4;++r) {
                    auto tip=at(r,0);
                    if(!neutral(tip,154)) continue;
                    int left=std::min(light(at(r,-1)),light(at(r,-2)));
                    int right=std::min(light(at(r,1)),light(at(r,2)));
                    int delta=light(tip)-std::max(left,right);
                    if(delta>=32) {++good;contrast+=delta;}
                }
                supported+=good>=2;
            }
            if(supported==4 && contrast>=320) return true;
        }
    return false;
}

// Color-normalize only accepted foreground pixels. This removes background
// gradients, not the glyph silhouette or the printed character strokes.
void paint(Byte *out,Hue h) {
    constexpr Byte palette[][4]={{52,168,228,255},{235,235,235,255}};
    std::copy_n(palette[h==none],4,out);
}
bool verify(BgraCrop raw,BgraCrop normalized,const Head &head,unsigned &calls) {
    ++calls;
    if(head.accepts(features(raw))) return true;
    ++calls;
    return head.accepts(features(normalized));
}
// Real white chests are offset from the F cap by a chevron and an
// inset. Seek a broad lid, a dark horizontal joint with a light clasp,
// and two bright lower shoulders. A person/speech bubble/blank bar does
// not have all three. Only the key-relative area is searched.
bool white_chest(const Buffer<300,120> &im,Keycap key,const Head &head,
                 unsigned &calls,bool classify) {
    if(key.x<0) return false;
    const int s=key.size,first=key.x+s+3,last=std::min(296,first+2*s);
    // Reference white is the median of five key-face samples, never the
    // brightest map pixel. Preserve the white/dark separation and all four
    // silhouette checks; a dimmed NPC or solid white block still fails.
    const int paper=std::clamp(key.paper,185,255);
    const int white_level=(177*paper+116)/233, dark_level=(134*paper+116)/233;
    auto ink=[&](int x,int y) {return neutral(im.at(x,y),white_level);};
    for(int y=std::max(3,key.y);y<std::min(107,key.y+s/2);++y) {
        for(int left=first;left<=last;++left) {
            if(!ink(left,y) || ink(left-1,y)) continue;
            int right=left;
            while(right<297 && right-left<=40 && ink(right,y)) ++right;
            int w=right-left;
            if(w<12 || w>40 || 10*w<7*s || 10*w>14*s) continue;
            int roof=0;
            for(int x=left;x<right;++x) roof+=light(im.at(x,y-2))<dark_level;
            if(roof*4<3*w) continue;
            // Find the base relative to the upper lid; stay inside the
            // captured buffer even for a truncated prompt at its edge.
            for(int h=std::max(10,w*3/5);h<=w && y+h+2<120;++h) {
                if(std::abs(2*y+h-(2*key.y+s))>s/2) continue;
                int floor=0,left_bar=0,right_bar=0,contrast=0;
                for(int x=left;x<right;++x) floor+=light(im.at(x,y+h+1))<dark_level;
                for(int i=0;i<h;++i) {
                    left_bar+=light(im.at(left-2,y+i))<dark_level+1;
                    right_bar+=light(im.at(right+1,y+i))<dark_level+1;
                    contrast+=light(im.at(left+w/4,y+i))-light(im.at(right+1,y+i));
                }
                if(floor*4<3*w || std::min(left_bar,right_bar)*4<3*h || contrast*233<72*paper*h) continue;
                int lid=0,body=0,wide=0,seam=0,clasp=0;
                for(int i=0;i<h;++i) {
                    int row=0,a=0,b=0,center=0;
                    for(int j=0;j<w;++j) if(ink(left+j,y+i)) {
                        ++row;a+=j<w/3;b+=j>=w-w/3;
                        center+=std::abs(2*j-w+1)*5<=w;
                    }
                    if(3*i<h) lid+=row*10>=8*w;
                    if(3*i>=2*h) body+=std::min(a,b)*6>=w;
                    wide+=row*2>=w;
                    if(i*10>=4*h && i*10<=7*h && row*10<=3*w) {
                        ++seam;
                        clasp+=center>0 && (a+b)*10<=w;
                    }
                }
                if(lid*4<h || body*5<h || wide*2<h || !seam || !clasp) continue;
                if(!classify) return true;
                // Keep both shipped model gates. Normalize only the proven
                // glyph, not the key, the chevron or neighboring NPC text.
                std::array<Byte,40*40*4> norm;
                std::fill_n(norm.data(),4*w*h,31);
                for(int i=0;i<h;++i) for(int j=0;j<w;++j)
                    if(ink(left+j,y+i)) paint(norm.data()+4*(w*i+j),amber);
                return verify({im.at(left,y),w,h,1200},{norm.data(),w,h,w*4},head,calls);
            }
        }
    }
    return false;
}
bool interacts(const Buffer<300,120> &prompt,Keycap key,Kind expected,
               const Head &head,unsigned &calls,bool classify) {
    if(expected==Kind::chest && white_chest(prompt,key,head,calls,classify)) return true;
    const int s=key.size;
    BgraCrop raw{prompt.at(key.x+s+5,key.y),s,s,1200};
    std::array<Byte,36*36*4> out;
    std::fill_n(out.data(),s*s*4,31);
    int count=0,warm=0,pale=0,foreign=0,nearby=0;
    int leaves=0,slate=0,highlights=0;
    int left=s,right=-1,top=s,bottom=-1;
    double sx=0,sy=0,sxx=0,syy=0,sxy=0;
    std::array<int,36> row{};
    std::array<bool,36*36> ink{};
    auto allowed=colors(expected,false);
    for(int y=0;y<s;++y) for(int x=0;x<s;++x) {
        auto p=raw.at(x,y);auto h=hue(p);
        // Green stalks and low-chroma blue-grey facets are not respectively
        // pink buttons or ice drops. Count them *before* palette folding.
        int b=p[0],g=p[1],r=p[2];
        leaves+=g>105 && g>r+34 && g>b+32;
        slate+=b>=120 && b<186 && g<148 && b-r>=28 && b-r<74 && b-g>=19;
        highlights+=neutral(p,181);
        // A brightened white NPC dialogue bubble can lose its second eye
        // with a fixed threshold. Read white-only strokes relative to the
        // measured F face; keep the original symmetric hole/profile veto.
        int white_cut=expected==Kind::investigate?std::clamp(key.paper>=252 ? 177 : (143*key.paper+120)/240,120,177):143;
        if(h==none && !neutral(p,white_cut)) continue;
        // Permit a white lock/highlight on a colored icon.
        if(!(allowed&bit(h)) && h!=none) {++foreign;continue;}
        warm+=h!=none; pale+=h==none;
        int i=y*s+x;ink[i]=true;
        nearby+=(x && ink[i-1])+(y && ink[i-s]);
        ++count; ++row[y];
        sx+=x;sy+=y;sxx+=x*x;syy+=y*y;sxy+=x*y;
        top=std::min(top,y); bottom=std::max(bottom,y);
        left=std::min(left,x);right=std::max(right,x);
        paint(out.data()+4*i,h);
    }
    // Broad, contiguous subject. Reject isolated sparkles, striped blocks,
    // unrelated dominant pigments, thin speech bubbles and truncated bars.
    int area=s*s,w=right-left+1,h=bottom-top+1;
    if(count*100<area*24 || foreign*5>count || nearby*10<14*count ||
       w*10<6*s || h*10<6*s || 10*w<6*h || 10*h<6*w) return false;
    // Grid isoperimetry. A 4-connected digital perimeter counts both
    // interior outlines and exterior fringes; reject highly branched ink.
    int perimeter=4*count-2*nearby;
    if(!core_kind(expected)) {
        if(leaves*24>=area || (slate*6>count && highlights*18>=count)) return false;
        if(perimeter*perimeter>68*count || count*100<42*w*h) return false;
    }
    // A white NPC head-and-shoulders bust widens towards the bottom and
    // has a narrow waist. Discs and tags have balanced mirror profiles;
    // do not mistake a small horizontal incision for a second subject.
    if(pale>warm) {
        int above=0,below=0,profile=0;
        for(int j=0;j<h/2;++j) {
            above+=row[top+j];below+=row[bottom-j];
            profile+=std::abs(row[top+j]-row[bottom-j]);
        }
        int base=std::min(3,h/4);
        int ends=0;
        for(int j=0;j<base;++j) ends+=row[bottom-j]-row[top+j];
        bool flared=ends*100>base*w*25 && below*10>above*11;
        if(flared || (!core_kind(expected) && profile*100>count*22)) return false;
    }
    // Reject strips in any orientation, not just axis-aligned half blocks.
    double vx=count*sxx-sx*sx,vy=count*syy-sy*sy,cv=count*sxy-sx*sy;
    if((vx-vy)*(vx-vy)+4*cv*cv>.25*(vx+vy)*(vx+vy)) return false;
    if(!(allowed&white) && warm*100<count*51) return false;
    if(allowed==white && pale*100<count*90) return false;
    int top_ink=0,bottom_ink=0,broad=0;
    for(int y=top;y<=bottom;++y) {
        broad+=row[y]*100>=w*55;
        if((y-top)*3<h) top_ink+=row[y];
        if((bottom-y)*3<h) bottom_ink+=row[y];
    }
    if(std::min(top_ink,bottom_ink)*10<count) return false;
    if(pale>warm) {
        // White rewards use a solid tag or loupe. Unlike words or a speech
        // bubble, the tag spans both shoulders and has no row of small holes.
        // Find an enclosed, sizeable centre void to retain genuine ring glyphs.
        std::array<bool,36*36> visited{};
        std::array<int,36*36> stack{};
        bool ring=false;
        int dots=0;
        for(int y=top+1;y<bottom;++y) for(int x=left+1;x<right;++x) {
            int i=y*s+x;
            if(ink[i] || visited[i]) continue;
            int begin=0,end=1,min_x=x,max_x=x,min_y=y,max_y=y;
            stack[0]=i;visited[i]=true;bool border=false;
            while(begin<end) {
                int at=stack[begin++],u=at%s,v=at/s;
                if(u==left || u==right || v==top || v==bottom) {border=true;continue;}
                min_x=std::min(min_x,u);max_x=std::max(max_x,u);
                min_y=std::min(min_y,v);max_y=std::max(max_y,v);
                for(int j:{at-s,at+s,at-1,at+1}) if(!ink[j] && !visited[j]) {
                    visited[j]=true;stack[end++]=j;
                }
            }
            if(border) continue;
            auto dx=max_x-min_x+1,dy=max_y-min_y+1;
            if(end*100>=w*h*7 && dx*4>=w && dy*4>=h &&
               std::max(dx,dy)*2<=3*std::min(dx,dy) &&
               min_x+max_x<=left+right+1 && min_y+max_y<=top+bottom+1) ring=true;
            if(end>=2 && dx*3<=w && dy*3<=h) ++dots;
        }
        int top_width=0,bottom_width=0,upper=0,lower=0;
        int depth=std::max(2,(h+3)/4);
        for(int i=0;i<depth;++i) {
            top_width=std::max(top_width,row[top+i]);
            bottom_width=std::max(bottom_width,row[bottom-i]);
            upper+=row[top+i];lower+=row[bottom-i];
        }
        bool tag=std::min(top_width,bottom_width)*100>=60*w &&
            std::min(upper,lower)*100>=44*w*depth && count*100>=50*w*h &&
            std::min(upper,lower)*100>=53*std::max(upper,lower);
        if(dots>=2 || (!ring && !tag)) return false;
    } else if(broad*100<h*38) return false;
    return !classify || verify(raw,{out.data(),s,s,4*s},head,calls);
}

int threshold(const Buffer<300,200> &im,int y,bool chest) {
    // A low luminance quantile resists both long white text and black holes.
    // Estimate each line independently: old lines can fade over a bright map.
    std::array<int,32> hist{};
    for(int x=85;x<245;x+=4) ++hist[light(im.at(x,y))>>3];
    int n=0;
    for(int b=0;b<32;++b) if((n+=hist[b])>=10) {
        // Text on translucent UI glass: choose a row-local contrast above
        // its lower quartile, not a fixed screen-space "white". Keep an
        // absolute floor so near-black noise cannot turn into letters.
        int bg=b*8;
        return chest?std::max(99,bg+std::clamp((bg+2)/3,30,44)):std::max(120,bg+36);
    }
    return 256;
}
LootLines find_lines(const Buffer<300,200> &image,ChestLootEvidence *evidence=nullptr) {
    LootLines out{};
    LootLine line{};
    int last=-5,bg=0;
    int last_text=-5,band_rows=0;
    auto finish=[&] {
        if(last<0) return;
        line.height=last-line.top+1;
        if(line.height>=6 && line.height<=48 && line.icon>=26 && line.text>=32 &&
           bg>=line.height*18 && line.contrast>=line.text*18 &&
           out.count<int(out.lines.size())) out.lines[out.count++]=line;
        line={};bg=0;
    };
    for(int y=0;y<200;++y) {
        int icon=0,text=0,background=0,delta=0;
        std::array<int,16> col{};
        std::array<int,4> palette{};
        int limit=threshold(image,y,evidence!=nullptr);
        for(int x=0;x<85;++x) {
            auto h=hue(image.at(x,y));
            if(h!=none) {++icon;++palette[h];}
        }
        for(int x=85;x<245;++x) {
            auto p=image.at(x,y);
            if(neutral(p,limit-12) && light(p)>=limit) {
                ++text; ++col[(x-85)/10];delta+=light(p)-limit+12;
            }
            background+=light(p)+12<limit;
        }
        if(evidence && text>=4) {
            // A tinted translucent bar may make every background pixel blue.
            // Count separate text bands independently of colored icon runs.
            if(y-last_text>3) band_rows=0;
            if(++band_rows==4) ++evidence->text_bands;
            last_text=y;
            if(colors(Kind::chest,true)&pink) evidence->rose_pixels+=palette[rose];
            evidence->violet_pixels+=palette[violet];
        }
        if(icon<2 && text<4) continue;
        if(y-last>4) {finish();line.top=y;}
        line.icon+=icon;line.text+=text;bg+=background;
        line.contrast+=delta;
        for(int i=0;i<4;++i) line.palette[i]+=palette[i];
        for(int i=0;i<16;++i) line.columns[i]+=col[i];
        last=y;
    }
    finish();
    return out;
}
bool same_row(const LootLine &a,const LootLine &b) {
    int error=0;
    // Compare normalized horizontal profiles. An old row can move or fade;
    // global brightness and vertical position are not evidence of novelty.
    for(int i=0;i<16;++i) error+=std::abs(a.columns[i]*b.text-b.columns[i]*a.text);
    int colors=0;
    for(int i=0;i<4;++i) colors+=std::abs(a.palette[i]*b.icon-b.palette[i]*a.icon);
    return error*3<=2*a.text*b.text && colors<=a.icon*b.icon &&
           2*std::abs(a.height-b.height)<=a.height+b.height;
}
bool added(LootLines &history,const LootLines &current,const Buffer<300,200> &image,
           Kind expected,const Head &head,unsigned &calls,bool eligible,double now,bool &contaminated) {
    // Do not recycle a transiently occluded old line as new evidence.
    int keep=0;
    for(int i=0;i<history.count;++i)
        if(now-history.lines[i].seen<=3.) history.lines[keep++]=history.lines[i];
    history.count=keep;
    // Remember existing rows across a brief blank, not only the previous
    // frame. Match a multiset: a second identical copy is an actual addition.
    std::array<bool,21> used{};
    bool newest=false;int additions=0;
    for(int i=0;i<current.count;++i) {
        auto &line=current.lines[i];int j=0;
        for(;j<history.count;++j)
            if(!used[j] && same_row(line,history.lines[j])) break;
        if(j==history.count) {
            if(j==int(history.lines.size())) {contaminated=true;continue;} // no evidence capacity: abstain
            ++additions;history.lines[history.count++]=line;
            newest=i+1==current.count; // append at the bottom, not a scrolling older row
        }
        history.lines[j].seen=now;used[j]=true;
    }
    // A reward feed repaint or multi-row burst is not evidence for ONE
    // target. A newly appearing row while the prompt is still visible
    // also invalidates the episode, rather than becoming its reward.
    if(additions>1 && eligible) contaminated=true;
    if(!newest || !eligible || contaminated) return false;
    auto &line=current.lines[current.count-1];
    unsigned allowed=colors(expected,true);
    int compatible=0;
    for(int i=0;i<4;++i) if(allowed&bit(i)) compatible+=line.palette[i];
    if(compatible<26 || compatible*100<58*line.icon) return false;
    // Require coherent icon geometry and locally contrasting text. A column
    // of subtitles, a monochrome badge or a few colored flecks are not loot.
    BgraCrop raw{image.at(0,line.top),245,line.height,1200};
    std::array<Byte,245*48*4> norm;
    std::fill_n(norm.data(),245*line.height*4,31);
    int left=85,right=-1,top=line.height,bottom=-1,printed=0,painted=0;
    int rim=0,body=0,green=0;
    std::array<bool,85*48> ink_mask{};
    for(int y=0;y<line.height;++y) {
        int limit=threshold(image,line.top+y,expected==Kind::chest),text=0,ink=0;
        for(int x=0;x<245;++x) {
            auto p=raw.at(x,y);
            auto h=hue(p);
            bool letter=neutral(p,limit-12) && light(p)>=limit;
            if(x<85 && p[1]>112 && p[1]>p[2]+30 && p[1]>p[0]+30) ++green;
            if(x<85 && h!=none && (allowed&bit(h))) {
                int q=y*85+x;
                ink_mask[q]=true;
                rim+=4-2*((x>0 && ink_mask[q-1])+(y>0 && ink_mask[q-85]));
                ++body;
                left=std::min(left,x); right=std::max(right,x);
                top=std::min(top,y); bottom=std::max(bottom,y); ++ink;
            } else if(letter) {text+=x>=85;h=none;}
            else continue;
            paint(norm.data()+4*(y*245+x),h);
        }
        printed+=text>=3; painted+=ink>=2;
    }
    int w=right-left+1,h=bottom-top+1;
    if(w<4 || h<4 || w>3*h || h>3*w || printed<4 || painted<4 ||
       compatible*10<3*w*h || printed*4<line.height) return false;
    if(!core_kind(expected)) {
        // Area/perimeter includes interior highlights. A bright stroke
        // must run through a colored body, not a shower of isolated dots.
        if(green*6>body || rim*rim>180*body || body*100<38*w*h) return false;
        int gleam=0,anchored=0;
        for(int y=top+1;y<bottom;++y) for(int x=left+1;x<right;++x) {
            if(!neutral(raw.at(x,y),176)) continue;
            ++gleam;
            for(int step:{1,85}) {
                int q=y*85+x;
                if((ink_mask[q-step] || (step==1?x>1:y>1) && ink_mask[q-2*step]) &&
                   (ink_mask[q+step] || (step==1?x<83:y+2<line.height) && ink_mask[q+2*step])) {
                    ++anchored;break;
                }
            }
        }
        if(gleam*10>body && 3*anchored<gleam) return false;
    }
    return verify(raw,{norm.data(),245,line.height,980},head,calls);
}
} // namespace
bool white_chest_prompt(const Buffer<300,120> &prompt) {
    unsigned calls=0;
    return white_chest(prompt,prompt_slot(prompt),Model::builtin().interaction,calls,true);
}
ChestLootEvidence chest_loot_evidence(const Buffer<300,200> &image) {
    ChestLootEvidence e;
    (void)find_lines(image,&e);
    return e;
}
void Detector::reset() {
    target_=-1;expected_=Kind::unknown;last_time_=disappear_=-1;
    stable_=0;classified_=Kind::unknown;last_active_=last_reward_=baseline_=star_source_=false;
    history_.count=0;slot_size_=0;armed_at_=-1;contaminated_=false;
}
int Detector::update(Target t,double now,Signals s) {
    if(!t.valid() || !std::isfinite(now)) {reset();return -1;}
    if(stale(t,now)) reset();
    if(now<cooldown_) return -1;
    return transition(t,now,s);
}
int Detector::transition(Target t,double now,Signals s) {
    bool via_star=t.kind==Kind::oculus || (t.kind==Kind::wingdrop && s.star);
    bool active=via_star?s.star:s.prompt;
    if(active) {
        if(!last_active_ || star_source_!=via_star) {
            classified_=via_star?t.kind:s.classification;
            stable_=0;disappear_=-1;star_source_=via_star;armed_at_=now;
        }
        ++stable_;
    } else if(last_active_ && stable_>=2 && last_time_-armed_at_>=.08 && !contaminated_ && classified_==t.kind) disappear_=now;
    if(disappear_>=0 && now-disappear_>1.10) disappear_=-1;
    bool confirmed=!contaminated_ && disappear_>=0 && !active && (s.added_reward || (s.reward && !last_reward_));
    target_=t.index;expected_=t.kind;last_active_=active;last_reward_=s.reward;last_time_=now;
    if(confirmed) {reset();cooldown_=now+4.;return t.index;}
    return -1;
}
int Detector::observe(Target t,const CaptureFrame &frame) {
    if(!t.valid() || !frame.aux_fresh || frame.aux_target!=t.index || !std::isfinite(frame.time) ||
       frame.time<cooldown_ || (t.kind==Kind::oculus && !projectable(t))) {
        reset();return -1;
    }
    if(stale(t,frame.time) || gate_!=frame.gate || epoch_!=frame.epoch) reset();
    gate_=frame.gate;epoch_=frame.epoch;
    Signals s{};
    if(t.kind==Kind::oculus || t.kind==Kind::wingdrop) {
        if(star_source_ && !projectable(t)) {reset();return -1;}
        s.star=projectable(t) && star_visible(frame.map,t);
    }
    if(t.kind!=Kind::oculus && !s.star) {
        auto k=prompt_slot(frame.prompt);
        s.prompt=k.x>=0;
        if(s.prompt) {
            bool rising=!last_active_ || star_source_;
            if(!rising && (std::abs(slot_x_-k.x)>3 || std::abs(slot_y_-k.y)>3 ||
                           std::abs(slot_size_-k.size)>2)) contaminated_=true;
            if(rising) {slot_x_=k.x;slot_y_=k.y;slot_size_=k.size;}
            if(interacts(frame.prompt,k,t.kind,model_.interaction,inferences_,rising))
                s.classification=t.kind;
            else if(!rising) classified_=Kind::unknown; // changed / contaminated while armed
        }
    }
    bool active=s.prompt || s.star;
    if(active && !last_active_) contaminated_=false;
    {
        bool eligible=baseline_ && !active && classified_==t.kind &&
           ((last_active_ && stable_>=2) || (disappear_>=0 && frame.time-disappear_<=1.10));
        ChestLootEvidence feed;
        auto rows=find_lines(frame.loot,t.kind==Kind::chest?&feed:nullptr);
        // Multiple text bands against an unsegmented tinted background
        // cannot be attributed to a single new reward. Abstain, do not
        // circumvent the two-frame arm / disappearance / novelty gates.
        if(feed.crowded() && rows.count<feed.text_bands && (active || eligible)) contaminated_=true;
        int before=history_.count;
        s.added_reward=added(history_,rows,frame.loot,t.kind,model_.loot,loot_inferences_,eligible,
                             frame.time,contaminated_);
        if(active && baseline_ && history_.count>before) contaminated_=true;
    }
    int result=transition(t,frame.time,s);
    baseline_=result<0;
    return result;
}
} // namespace tg

