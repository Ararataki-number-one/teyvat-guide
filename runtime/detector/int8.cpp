#include "int8.hpp"
#include <charconv>
#include <fstream>
#include <sstream>
#include <string>

namespace tg {
Features features(BgraCrop roi) {
    // Exact Q(c,d,k) contract shared with the offline calibration tool. No float
    // conversion, platform-specific rounding modes or retained pixel pointers.
    const auto [data,w,h,stride]=roi;
    if(!data || w<1 || w>300 || h<1 || h>240 || stride<w*4 || stride>1<<20)
        throw std::invalid_argument("invalid detector crop");
    std::array<int,16> c{};
    std::array<int,6> area{};
    std::array<int,300> columns{},above{};
    for(int y=0;y<h;++y) {
        int band=3+3*y/h,left=0,ink_count=0;
        auto p=roi.at(0,y);
        for(int x=0;x<w;++x,p+=4) {
            int b=p[0],g=p[1],r=p[2],l=(77*r+150*g+29*b)>>8;
            int lo=std::min({r,g,b}),sat=std::max({r,g,b})-lo;
            bool white=lo>=190 && sat<=52,gold=is_gold(p);
            c[0]+=white;c[1]+=gold;c[2]+=l<90;
            c[3]+=x && std::abs(l-left)>=40;c[4]+=y && std::abs(l-above[x])>=40;
            c[5]+=sat>=80;c[6]+=l>=170;c[7]+=l;
            left=above[x]=l;
            int horizontal=3*x/w;
            ++area[horizontal];++area[band];
            if(white || gold) {
                ++c[8+horizontal];++c[8+band];++ink_count;++columns[x];
            }
        }
        c[14]+=ink_count>=2;
    }
    for(int x=0;x<w;++x) c[15]+=columns[x]>=2;
    auto q=[](int count,int n,int k) {
        return std::int8_t(n?std::min(127,(127*k*count+n/2)/n):0);
    };
    Features f{};
    constexpr int scales[]{4,8,1,4,4,1,1};
    for(int i=0;i<7;++i) f[i]=q(c[i],w*h,scales[i]);
    // sumY can be 300*240*255; use 64-bit for Q's intermediate.
    f[7]=std::int8_t((127LL*c[7]+255*w*h/2)/(255*w*h));
    for(int i=0;i<6;++i) f[8+i]=q(c[8+i],area[i],4);
    f[14]=q(c[14],h,1);f[15]=q(c[15],w,1);
    return f;
}

Model Model::builtin() {
    // Offline synthetic calibration; the shipped learner/models/r3/detector.tgint8
    // uses identical values. This is not calibration on recorded game footage.
    return {{-4898,-1193,{-82,-106,4,-80,93,114,25,21,32,78,24,50,-33,44,27,-127}},
            {-273,-75,{49,39,0,4,-3,127,0,3,-5,10,4,-20,-14,-27,-4,-11}}};
}

Model Model::read(const std::filesystem::path &path) {
    // Only declarative text; no plugin loading, file references or code.
    std::ifstream in(path,std::ios::binary);
    std::array<char,4097> buffer{};
    in.read(buffer.data(),buffer.size());
    if(!in.eof() || in.gcount()<=0 || in.gcount()>4096)
        throw std::invalid_argument("cannot read detector model (limit 4096 bytes)");
    std::istringstream input{std::string(buffer.data(),std::size_t(in.gcount()))};
    input.imbue(std::locale::classic());
    std::string token;
    auto require=[&](std::string_view expected) {
        if(!(input>>token) || token!=expected)
            throw std::invalid_argument("invalid TGINT8 header or head order");
    };
    auto number=[&](int bound) {
        int value{};
        if(!(input>>token)) throw std::invalid_argument("truncated TGINT8 model");
        auto end=token.data()+token.size();
        auto result=std::from_chars(token.data(),end,value);
        if(result.ec!=std::errc{} || result.ptr!=end || value< -bound || value>bound)
            throw std::invalid_argument("invalid TGINT8 integer or weight");
        return value;
    };
    require("TGINT8");require("1");require("16");require("2");
    auto read_head=[&](std::string_view name) {
        require(name);
        Head row;
        row.bias=number(1000000);row.threshold=number(1000000);
        for(auto &w:row.weights) w=std::int8_t(number(127));
        return row;
    };
    Model out{read_head("interaction"),read_head("loot")};
    if(input>>token) throw std::invalid_argument("trailing TGINT8 token");
    return out;
}
} // namespace tg
