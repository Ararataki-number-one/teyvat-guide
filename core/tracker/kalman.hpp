#pragma once
#include <algorithm>
#include <cmath>

namespace gt {
// Independent axes with piecewise-constant acceleration noise. Units are
// source pixels and seconds, not frames. Predictions are read-only.
struct Axis {
    double x{}, velocity{}, p00{1}, p01{}, p11{10000};
    void seed(double initial) { *this=Axis{}; x=initial; }
    double predict(double dt) const { return x+velocity*dt; }
    void observe(double z, double dt, double quality) {
        double dt2=dt*dt, q=3500;
        double a=p00+2*dt*p01+dt2*p11+q*dt2*dt2/4;
        double b=p01+dt*p11+q*dt2*dt/2;
        double c=p11+q*dt2;
        double r=.04+2*std::pow(1-std::clamp(quality,0.,1.),2);
        double innovation=z-predict(dt);
        double k0=a/(a+r), k1=b/(a+r);
        x=predict(dt)+k0*innovation;
        velocity+=k1*innovation;
        p00=(1-k0)*a; p01=(1-k0)*b; p11=std::max(0.,c-k1*b);
    }
};
struct Motion {
    Axis x{}, y{};
    double time{};
    int layer{-1};
    void seed(double u,double v,int z,double now) {
        x.seed(u); y.seed(v); layer=z; time=now;
    }
    void observe(double u,double v,double now,double score) {
        double dt=std::max(1e-4,now-time);
        x.observe(u,dt,score); y.observe(v,dt,score); time=now;
    }
};
} // namespace gt
