// SPDX-License-Identifier: GPL-3.0-or-later
// Bounded photo and DEM sampling. Included in Map.cpp's anonymous namespace.
QSize bounded(QSize source, int side)
{
    const double ratio = std::min(1., double(side)/std::max(source.width(),source.height()));
    return {std::max(1,int(std::nearbyint(source.width()*ratio))),
            std::max(1,int(std::nearbyint(source.height()*ratio)))};
}

int gray(const uchar *p) { return (19595*p[0]+38470*p[1]+7471*p[2]+32768)>>16; }

template<typename Work>
void processRows(int height, bool parallel, const Work &work)
{
    const int count = parallel ? std::clamp(height/128,1,std::clamp(QThread::idealThreadCount(),1,8)) : 1;
    if (count==1) return work(0,height);
    QList<int> stripes(count);
    std::iota(stripes.begin(),stripes.end(),0);
    QtConcurrent::blockingMap(stripes,[&](int i) {
        work(height*i/count,height*(i+1)/count);
    });
}

bool largeImage(const QImage &image)
{
    return qint64(image.width())*image.height()>=2'000'000;
}

QImage desaturate(const QImage &source)
{
    const auto rgba = source.convertToFormat(QImage::Format_RGBA8888);
    QImage out(source.size(),QImage::Format_Grayscale8);
    if (out.isNull()) throw std::bad_alloc();
    auto *base = out.bits();
    const auto stride = out.bytesPerLine();
    processRows(rgba.height(),largeImage(rgba),[&](int first,int end) {
        for (int y=first; y<end; ++y) {
            auto dst = base+stride*y;
            auto p = rgba.constScanLine(y);
            for (int x=0; x<rgba.width(); ++x, p+=4) dst[x] = uchar(gray(p));
        }
    });
    return out;
}

// The photo filters in saved projects use a centre-aligned box kernel for
// lightness and a tent kernel for relief, with 8-bit rounding after each pass.
struct Kernel {
    static constexpr int unit = 1<<22;
    int start;
    std::vector<int> weights;
};
std::vector<Kernel> kernels(int input, int output, bool box)
{
    std::vector<Kernel> filters(output);
    const double ratio = double(input)/output;
    const double width = std::max(1.,ratio), support = box ? width*.5 : width;
    for (int i=0; i<output; ++i) {
        auto &f = filters[i];
        const double center = (i+.5)*ratio;
        f.start = std::max(0,int(center-support+.5));
        const int end = std::min(input,int(center+support+.5));
        std::vector<double> weights;
        for (int j=f.start; j<end; ++j) {
            const double x = (j+.5-center)/width;
            weights.push_back(box ? double(x>-.5 && x<=.5) : std::max(0.,1.-std::abs(x)));
        }
        const double sum = std::accumulate(weights.begin(),weights.end(),0.);
        for (double weight : weights) f.weights.push_back(qRound(weight*Kernel::unit/sum));
    }
    return filters;
}

template<int Channels>
cv::Mat photoSample(const QImage &photo, QSize size, bool box = false)
{
    const auto rgba = photo.convertToFormat(QImage::Format_RGBA8888);
    const int w = size.width(), h = size.height();
    const auto cols = kernels(rgba.width(),w,box), rows = kernels(rgba.height(),h,box);
    cv::Mat partial(rgba.height(),w,CV_8UC(Channels)), result(h,w,CV_8UC(Channels));
    processRows(rgba.height(),largeImage(rgba),[&](int first,int end) {
        for (int y=first; y<end; ++y) {
            const auto row = rgba.constScanLine(y);
            auto dst = partial.ptr<uchar>(y);
            for (int x=0; x<w; ++x) {
                const auto &col = cols[x];
                int sums[Channels];
                std::fill_n(sums,Channels,Kernel::unit/2);
                const auto *pixel = row+4*col.start;
                for (int k : col.weights) {
                    if constexpr (Channels==1) sums[0] += gray(pixel)*k;
                    else for (int c=0; c<Channels; ++c) sums[c]+=pixel[c]*k;
                    pixel+=4;
                }
                for (int sum : sums) *dst++ = uchar(std::min(255,sum/Kernel::unit));
            }
        }
    });
    std::vector<int> sums(w*Channels);
    for (int y=0; y<h; ++y) {
        std::fill(sums.begin(),sums.end(),Kernel::unit/2);
        int j = rows[y].start;
        for (int k : rows[y].weights) {
            const auto src = partial.ptr<uchar>(j++);
            for (int i=0; i<w*Channels; ++i) sums[i]+=src[i]*k;
        }
        auto dst = result.ptr<uchar>(y);
        for (int sum : sums) *dst++ = uchar(std::min(255,sum/Kernel::unit));
    }
    return result;
}

struct Lightness {
    QSize size, photoSize;
    cv::Mat values;
    // Number of distinct photo values below a slider level. Two levels with
    // the same count produce the same binary mask before feathering.
    std::array<uchar,256> levels{};
    int automatic = 1;
    bool lens = false;

    static bool lensModel(const Project &p)
    {
        return p.camera && (p.camera->k || p.camera->k2 ||
            !p.json["identification"].toObject()["lens_distortion"].toObject().isEmpty());
    }

    void build(const Project &p, const std::optional<Camera> &camera)
    {
        photoSize = p.image.size();
        lens = lensModel(p);
        size = bounded(photoSize,512);
        const auto photo = photoSample<1>(p.pixels(),size,true);
        const int w = size.width(), h = size.height();
        cv::GaussianBlur(photo,values,{},std::max(.8,std::min(w,h)*.006));
        // Registration selects histogram samples only. The coverage itself
        // follows photographic brightness independently of the Sun and time.
        std::array<int,256> bins{};
        std::vector<uchar> samples;
        samples.reserve(w*h);
        for (int y=0; y<h; ++y) for (int x=0; x<w; ++x) {
            const uchar light = values.at<uchar>(y,x);
            if (light<255) levels[light+1] = 1;
            QPointF pos((x+.5)*photoSize.width()/w,(y+.5)*photoSize.height()/h);
            if (camera && !camera->inverse(pos)) continue;
            samples.push_back(light);
            ++bins[light];
        }
        std::partial_sum(levels.begin(),levels.end(),levels.begin());
        if (samples.empty()) return;
        auto order = [&](int i) {
            int b = 0;
            while (b<255 && i>=bins[b]) { i-=bins[b]; ++b; }
            return b;
        };
        const double rank = (samples.size()-1)*.95;
        const int low = order(int(rank)), next = order(int(std::ceil(rank)));
        const double high = low+(next-low)*(rank-int(rank));
        // Keep the same OpenCV Otsu evaluator as the legacy editor. A
        // rearranged variance formula can choose another bin on tied peaks.
        cv::Mat binary;
        const double otsu = cv::threshold(samples,binary,0,255,cv::THRESH_BINARY|cv::THRESH_OTSU);
        automatic = std::max(1,int(std::nearbyint(std::min(otsu*.35,high*.15))));
        if (lens)
            automatic = std::max({automatic,30,int(std::nearbyint(high*.25))});
    }

    int at(QPointF pos) const
    {
        if (values.empty() || !std::isfinite(pos.x()) || !std::isfinite(pos.y())) return 0;
        const int x = int(std::clamp(pos.x()*size.width()/photoSize.width(),0.,size.width()-1.));
        const int y = int(std::clamp(pos.y()*size.height()/photoSize.height(),0.,size.height()-1.));
        return values.at<uchar>(y,x);
    }

    QImage coverage(int threshold, QPainterPath &boundary) const
    {
        cv::Mat mask = values>=threshold;
        cv::morphologyEx(mask,mask,cv::MORPH_CLOSE,cv::Mat());
        std::vector<std::vector<cv::Point>> outlines, polygons;
        cv::findContours(mask,outlines,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
        for (const auto &outline : outlines) {
            if (cv::contourArea(outline)<3) continue;
            std::vector<cv::Point> polygon;
            cv::approxPolyDP(outline,polygon,.35,true);
            if (polygon.size()<3) continue;
            QPolygonF path;
            for (auto &v : polygon) {
                if (v.x==mask.cols-1) ++v.x;
                if (v.y==mask.rows-1) ++v.y;
                path.append({double(v.x)*photoSize.width()/mask.cols,double(v.y)*photoSize.height()/mask.rows});
            }
            boundary.addPolygon(path);
            boundary.closeSubpath();
            polygons.push_back(std::move(polygon));
        }
        mask.setTo(0);
        if (!polygons.empty()) {
            cv::fillPoly(mask,polygons,255);
            cv::GaussianBlur(mask,mask,{},std::max(.8,std::min(mask.cols,mask.rows)*.008));
        }
        QImage out(size,QImage::Format_ARGB32_Premultiplied);
        if (out.isNull()) throw std::bad_alloc();
        auto dst = reinterpret_cast<QRgb *>(out.bits());
        for (int y=0; y<mask.rows; ++y) for (int x=0; x<mask.cols; ++x) {
            const int v = mask.at<uchar>(y,x);
            *dst++ = qRgba(v,v,v,v); // White with alpha for SVG luminance and Qt DestinationIn.
        }
        return out;
    }
};

using Palette = std::array<QRgb,7>;
Palette colors(const QString &name)
{
    static const QHash<QString,Palette> palettes = {
        {"terrain",      {0x20385b,0x337d9e,0x7aafad,0xcbc89a,0xd9a365,0xb86548,0xf3dfce}},
        {"antique",      {0x142635,0x29475f,0x4e7892,0xc5b78a,0xd9b56e,0xe4c184,0xeddaad}},
        {"wilderness",   {0x302c19,0x494222,0x72642e,0xa28f46,0xc3ab68,0xd5c28b,0xe6d5a7}},
        {"cyanotype",    {0x071b37,0x0b3669,0x1f5f98,0xece2bd,0xf1d6a0,0xf3dda9,0xfff3d3}},
        {"copperplate",  {0x062f39,0x0e4d55,0x236776,0xe8a064,0xcf7845,0xedac69,0xf7e4b9}},
        {"inkwash",      {0x18252a,0x2f494d,0x48676b,0xd5d2b8,0xc8a393,0xeee0c6,0xf5f0dc}},
        {"redalert",     {0x183c47,0x294e35,0x568432,0xc7ae62,0xa48b5c,0xbdb197,0xe6dcc5}},
        {"relief_atlas", {0x142b60,0x265b9c,0x63bec7,0xc4dda9,0xe7d195,0xb78149,0x853e2a}}
    };
    return palettes.value(name,palettes.value("terrain"));
}

QRgb mix(QRgb a, QRgb b, double t)
{
    auto channel = [t](int x, int y) {return int(std::nearbyint(x+(y-x)*t));};
    return qRgb(channel(qRed(a),qRed(b)),channel(qGreen(a),qGreen(b)),channel(qBlue(a),qBlue(b)));
}

QRgb pigment(const Palette &palette, double height, bool local = false)
{
    static const double stops[] = {-9,-4,-1.5,0,2,5,9}, fractions[] = {0,.23,.41,.52,.64,.82,1};
    const double *levels = local ? fractions : stops;
    const double z = std::clamp(height,levels[0],levels[6]);
    int k = 0;
    while (k < 5 && z > levels[k+1]) ++k;
    return mix(palette[k],palette[k+1],(z-levels[k])/(levels[k+1]-levels[k]));
}

double quantile(QList<double> &values, double fraction)
{
    if (values.isEmpty()) return 0;
    const double n = (values.size()-1)*fraction;
    const auto rank = qsizetype(n);
    std::nth_element(values.begin(),values.begin()+rank,values.end());
    const double lower = values.at(rank);
    if (n==rank) return lower;
    return lower+(n-rank)*(*std::min_element(values.cbegin()+rank+1,values.cend())-lower);
}

double heightAt(const Elevation &dem, Vec v)
{
    return dem.sample(mn::stable::asin(std::clamp(v.z,-1.,1.))/degree,mn::stable::atan2(v.y,v.x)/degree);
}

struct Raster {
    QSize size;
    QList<float> values, normalizedLight;
    cv::Mat1f smoothed;
    bool missing = false;
    double automatic = .5;

    void sample(const Elevation &dem, const Camera &camera, QSize frame, bool terrain)
    {
        size = bounded(frame,1000);
        const int w = size.width(), h = size.height();
        values.resize(w*h);
        auto out = values.data();
        QList<int> rows(h);
        std::iota(rows.begin(),rows.end(),0);
        QtConcurrent::blockingMap(rows,[&](int y) {
            for (int x=0; x<w; ++x) {
                QPointF p((x+.5)*frame.width()/w, (y+.5)*frame.height()/h);
                const auto v = terrain ? terrainPoint(camera,p,dem) : camera.inverse(p);
                out[y*w+x] = v ? heightAt(dem,terrain ? v->unit() : *v) : NAN;
            }
        });
        missing = std::none_of(out,out+w*h,[](float v){ return std::isfinite(v); });
        if (missing) return;
        QList<double> gradients;
        gradients.reserve(w*h);
        for (int y=0; y+1<h; ++y) for (int x=0; x+1<w; ++x) {
            const int i=y*w+x;
            const float a=out[i], b=out[i+1], c=out[i+w+1], d=out[i+w];
            if (!std::isfinite(a+b+c+d)) continue;
            const double dx = b-a+c-d, dy = d-a+c-b;
            gradients.append(float(.5*mn::stable::hypot(dx,dy)));
        }
        if (!gradients.isEmpty()) {
            double target = quantile(gradients,.8)*std::min(w,h)*.008;
            automatic = target <= .25 ? .25 : target <= .5 ? .5 : target <= 1 ? 1 : 2;
        }
    }

    void prepareLight(const QImage &photo)
    {
        if (!normalizedLight.isEmpty()) return;
        const auto source = photoSample<3>(photo,size);
        const auto *heights = values.constData();
        normalizedLight.resize(values.size());
        auto *dst = normalizedLight.data();
        QList<double> lit;
        lit.reserve(values.size());
        for (int i=0; i<values.size(); ++i) {
            const auto *p = source.data+3*i;
            dst[i] = .2126f*p[0]+.7152f*p[1]+.0722f*p[2];
            if (std::isfinite(heights[i])) lit.append(dst[i]);
        }
        const float white = std::max(25.5,quantile(lit,.9));
        for (float &v : normalizedLight) v = std::min(1.f,v/white);
    }

    void prepareRelief()
    {
        if (!smoothed.empty()) return;
        const int w = size.width(), h = size.height();
        cv::Mat1f z(h,w), weights(h,w);
        const auto *heights = values.constData();
        for (int i=0; i<w*h; ++i) {
            const bool valid = std::isfinite(heights[i]);
            weights.ptr<float>()[i] = valid ? 1.f : 0.f;
            z.ptr<float>()[i] = valid ? heights[i] : 0.f;
        }
        cv::GaussianBlur(weights,weights,{},1.1);
        cv::GaussianBlur(z,z,{},1.1);
        for (int i=0; i<w*h; ++i)
            z.ptr<float>()[i] /= std::max(1e-6f,weights.ptr<float>()[i]);
        smoothed = z;
    }

    QImage paint(const QString &art, const QString &key, double interval, const QImage &photo)
    {
        const bool atlasStyle = art=="relief_atlas" && key=="relief_atlas";
        const bool rock = art=="redalert" && key=="redalert";
        const bool terraces = rock || (art=="topographic" && key=="wilderness");
        const auto palette = colors(key);
        const int w = size.width(), h = size.height(), n = w*h;
        const auto *heights = values.constData();
        double center = 0, span = 1;
        QList<float> shade(n), cliff;
        if (atlasStyle || terraces) {
            prepareRelief();
            const auto *z = smoothed.ptr<float>();
            QList<double> slopes, local;
            slopes.reserve(n);
            if (atlasStyle) local.reserve(n);
            else cliff.resize(n);
            for (int y=0; y<h; ++y) for (int x=0; x<w; ++x) {
                const int i = y*w+x;
                if (!std::isfinite(heights[i])) continue;
                const int a = std::max(0,x-1), b = std::min(w-1,x+1);
                const int c = std::max(0,y-1), d = std::min(h-1,y+1);
                const float dx = (z[y*w+b]-z[y*w+a])/std::max(1,b-a);
                const float dy = (z[d*w+x]-z[c*w+x])/std::max(1,d-c);
                shade[i] = dx+dy;
                if (atlasStyle) {
                    local.append(heights[i]);
                    slopes.append(std::abs(shade[i]));
                } else {
                    cliff[i] = mn::stable::hypot(dx,dy);
                    slopes.append(cliff[i]);
                }
            }
            if (atlasStyle) {
                const double low = quantile(local,.01), high = quantile(local,.99);
                center = (high+low)/2;
                span = std::max(1.,high-low);
                if (w>1 && h>1) {
                    const float scale = std::max(.005,quantile(slopes,.9));
                    const auto luma = photoSample<1>(photo,size);
                    cv::Mat1f base;
                    luma.convertTo(base,CV_32F);
                    cv::GaussianBlur(base,base,{},std::max(1.5,std::min(w,h)*.004));
                    for (int i=0; i<n; ++i) {
                        const float texture = (luma.data[i]-base.ptr<float>()[i])*(.9f/255);
                        shade[i] = std::clamp(.38f*std::tanh(1.1f*shade[i]/scale)+texture,-.42f,.34f);
                    }
                } else shade.fill(0);
            } else {
                const float scale = std::max(.01,quantile(slopes,.9));
                for (int i=0; i<n; ++i) {
                    cliff[i] = rock ? std::clamp((cliff[i]/scale-.55f)/.65f,0.f,.88f) : 0;
                    shade[i] = rock ? std::clamp(.97f-shade[i]*.14f/scale,.68f,1.12f)
                                    : std::clamp(.97f-shade[i]*.045f/scale,.87f,1.04f);
                }
                if (w==1 || h==1) shade.fill(1);
            }
        } else {
            prepareLight(photo);
            const float floor = key=="wilderness" ? .55f : .18f;
            for (int i=0; i<n; ++i) shade[i] = floor+(1-floor)*normalizedLight.at(i);
        }

        QImage image(size,QImage::Format_ARGB32_Premultiplied);
        if (image.isNull()) throw std::bad_alloc();
        auto dst = reinterpret_cast<QRgb *>(image.bits());
        for (int i=0; i<n; ++i) {
            if (!std::isfinite(heights[i])) { dst[i] = 0; continue; }
            double z = heights[i];
            if (terraces) z = (std::floor(smoothed.ptr<float>()[i]/interval)+.5)*interval;
            const QRgb rgb = pigment(palette,atlasStyle ? (z-center)/span+.5 : z,atlasStyle);
            if (atlasStyle) {
                dst[i] = mix(rgb,shade[i]>0 ? 0xffffff : 0,std::abs(shade[i]));
            } else {
                const auto tone = [&](float v, float stone) {
                    if (rock) v = v*(1-cliff[i])+stone*cliff[i];
                    return std::clamp(int(std::nearbyint(v*shade[i])),0,255);
                };
                dst[i] = qRgb(tone(qRed(rgb),132),tone(qGreen(rgb),115),tone(qBlue(rgb),87));
            }
        }
        return image;
    }
};
