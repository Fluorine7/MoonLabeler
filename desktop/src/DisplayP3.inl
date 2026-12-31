// SPDX-License-Identifier: GPL-3.0-or-later
// Display P3 and sRGB share a transfer curve and D65 white. Platform ICC
// transforms can put the same channel on opposite sides of an 8-bit midpoint.
// Build the linear matrix contributions and rounding boundaries once.
struct DisplayP3 {
    static constexpr int one = 1 << 30;
    static constexpr int shift = 18;
    struct Channel { int r, g, b; };
    struct Interval { int base, next; };
    std::array<Channel,256> red, green, blue;
    std::array<Interval,(one >> shift)> bins;

    static double linear(double code) {
        const double v = code/255.;
        if (v <= .04045) return v/12.92;
        return double(cv::pow(cv::softdouble((v+.055)/1.055),cv::softdouble(2.4)));
    }

    DisplayP3() {
        // Linear RGB matrix from the Display P3 and sRGB primary
        // chromaticities, both normalized at D65 (0.3127, 0.3290).
        std::array<int,256> boundary;
        for (int i=0;i<256;++i) {
            const double x=linear(i)*one;
            auto scaled=[x](double k){ return int(std::lround(k*x)); };
            red[i]   = {scaled(1.22494017628056),scaled(-.04205695470969),scaled(-.01963755459033)};
            green[i] = {scaled(-.22494017628056),scaled(1.04205695470969),scaled(-.07863604555063)};
            blue[i]  = {0,0,scaled(1.09827360014096)};
            boundary[i]=i==255 ? one : int(std::ceil(linear(i+.5)*one));
        }
        // At the steepest point of the curve a bin spans 255*12.92/4096
        // codes, so it can contain at most one rounding boundary.
        int code=0;
        for (int i=0;i<int(bins.size());++i) {
            while (boundary[code]<=(i<<shift)) ++code;
            bins[i]={code,boundary[code]};
        }
    }

    uchar encode(int x) const {
        const int v=std::clamp(x,0,one-1);
        const auto b=bins[v>>shift];
        return uchar(b.base+(v>=b.next));
    }

    void convert(QImage &image) const {
        auto *pixels=image.bits();
        if (!pixels) fail(ui("无法分配照片内存。","Cannot allocate image memory."));
        const qsizetype stride=image.bytesPerLine();
        const int w=image.width(), h=image.height();
        cv::parallel_for_(cv::Range(0,h),[&](const cv::Range &range) {
            for (int y=range.start;y<range.end;++y) {
                auto *p=pixels+y*stride;
                for (int x=0;x<w;++x,p+=4) {
                    const auto r=red[p[0]], g=green[p[1]], b=blue[p[2]];
                    p[0]=encode(r.r+g.r);
                    p[1]=encode(r.g+g.g);
                    p[2]=encode(r.b+g.b+b.b);
                }
            }
        },std::max(1.,double(w)*h/262144.));
        image.setColorSpace(QColorSpace::SRgb);
    }
};
