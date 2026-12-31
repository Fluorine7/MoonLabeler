// SPDX-License-Identifier: GPL-3.0-or-later
// Display projection and photographic prominence. No changes to the calibration.

struct Ring {
    Vec center, east, north;
    double angle;
    explicit Ring(const Feature &f)
        : center(surface(f.lat, f.lon)), east{-mn::stable::sin(f.lon*degree), mn::stable::cos(f.lon*degree), 0},
          north(center.cross(east)), angle(f.diameter/(2*radius)) {}
    Vec at(double turn, double factor = 1) const {
        const double a = 360*degree*turn;
        const auto tangent = north*mn::stable::cos(a) + east*mn::stable::sin(a);
        return center*mn::stable::cos(angle*factor) + tangent*mn::stable::sin(angle*factor);
    }

    // The catalogue rim includes its closing point. Keep that sample in each
    // percentile, including when only an arc is visible at the limb.
    template<class F>
    void sample(const Settings &s, double altitude, std::initializer_list<double> factors, F visit) const {
        static const auto bearings = [] {
            std::array<QPointF,97> result;
            for (int i=0; i<=96; ++i) {
                const double t=i*360.*degree/96;
                result[i] = {mn::stable::cos(t),mn::stable::sin(t)};
            }
            return result;
        }();
        const double scale = 1+altitude/radius;
        for (double factor : factors) {
            const Vec base = center*(scale*mn::stable::cos(angle*factor));
            const double extent = scale*mn::stable::sin(angle*factor);
            const Vec a = north*extent, b = east*extent;
            for (QPointF t : bearings) {
                const auto p = s.project(base + a*t.x() + b*t.y());
                if (p) {
                    const auto sample=snap(*p);
                    if (s.contains(sample)) visit(sample,factor);
                }
            }
        }
    }
};

double heightAt(const Elevation &dem, Vec v) {
    return dem.sample(mn::stable::asin(std::clamp(v.z, -1., 1.))/degree, mn::stable::atan2(v.y,v.x)/degree);
}

double featureAltitude(const Settings &s, const Feature &f) {
    if (!s.terrain) return 0;
    auto sample = s.relief["points"].toObject()[f.id].toArray();
    if (sample.size() == 3 && std::abs(sample[0].toDouble()-f.lat) <= 1e-8 &&
        std::abs(sample[1].toDouble()-f.lon) <= 1e-8) return sample[2].toDouble();
    if (!s.relief.isEmpty()) return 0;
    const double h = s.dem.sample(f.lat,f.lon);
    return std::abs(h) <= 15 ? h : 0;
}

QList<Vec> savedRim(const Settings &s, const Feature &f) {
    auto record = s.rims[f.id].toObject();
    if (record.isEmpty() && s.terrain) {
        record = s.relief["rims"].toObject()[f.id].toObject();
        auto shape = record["feature"].toArray();
        if (shape.size() != 3 || std::abs(shape[0].toDouble()-f.lat) > 1e-8 ||
            std::abs(shape[1].toDouble()-f.lon) > 1e-8 ||
            std::abs(shape[2].toDouble()-f.diameter) > 1e-8) return {};
    }
    auto coordinates = record["coordinates"].toArray();
    if (coordinates.size() < 16) return {};
    QList<Vec> rim;
    for (const auto &coord : coordinates) {
        auto p = coord.toArray();
        if (p.size()!=3 || !p[0].isDouble() || !p[1].isDouble() || !p[2].isDouble()) return {};
        rim << surface(p[0].toDouble(),p[1].toDouble())*(1+p[2].toDouble()/radius);
    }
    return rim;
}

// Search radially for high terrain around a catalogue crater. The second pass
// regularizes the seam between 360° and 0°, allowing a non-elliptical crest.
QJsonObject traceRim(const Settings &s, const Feature &f) {
    if (f.diameter < 6*s.dem.resolutionKm()) return {};
    const Ring ring(f);
    constexpr int rows = 128, bins = 71;
    using Row = std::array<double,bins>;
    std::array<Row, rows> score;
    std::array<double,rows> relief;
    for (int i = 0; i < rows; ++i) {
        Row &row = score[i];
        for (int j = 0; j < bins; ++j) {
            row[j] = rounded(heightAt(s.dem,ring.at(double(i)/rows,.65+j*.01)),1e8);
            if (!std::isfinite(row[j])) return {};
        }
        const auto bounds = std::minmax_element(row.begin(), row.end());
        const double low = *bounds.first, span = *bounds.second-low;
        relief[i] = span;
        for (int j = 0; j < bins; ++j) {
            const double offset=(j-35.)/35.;
            row[j] = (row[j]-low)/std::max(.2,span) - .25*offset*offset;
        }
    }
    std::sort(relief.begin(),relief.end());
    if ((relief[rows/2-1]+relief[rows/2])*.5<.25) return {};
    auto penalty = [](int i, int j) { return .03*(i-j)*(i-j)/(3.5*3.5); };
    std::array<int,rows> selected{};
    int end = 35;
    for (int pass = 0; pass < 2; ++pass) {
        std::array<std::array<int,bins>,rows> back;
        Row state = score[0], next;
        for (int j = 0; j < bins; ++j) state[j] -= penalty(end,j);
        for (int i = 1; i < rows; ++i) {
            for (int j = 0; j < bins; ++j) {
                double best = -infinity;
                for (int k = 0; k < bins; ++k) {
                    double value = state[k]-penalty(j,k);
                    if (best < value) { best = value; back[i][j] = k; }
                }
                next[j] = best + score[i][j];
            }
            state = next;
        }
        end = selected.back() = int(std::max_element(state.begin(), state.end()) - state.begin());
        for (int i = rows-1; i > 0; --i) selected[i-1] = back[i][selected[i]];
    }
    if (std::count_if(selected.begin(),selected.end(),[](int j){return j>1 && j<69;}) < 109) return {};
    QJsonArray coordinates;
    double sum = 0;
    for (int i = 0; i < rows; ++i) {
        double index = 0;
        for (int delta = -2; delta <= 2; ++delta)
            index += (3-std::abs(delta))*selected[(i+delta+rows)%rows]/9.;
        auto v = ring.at(double(i)/rows,.65+.01*index);
        const double h = heightAt(s.dem,v);
        if (!std::isfinite(h)) return {};
        const auto lat = rounded(mn::stable::asin(std::clamp(v.z,-1.,1.))/degree,1e9);
        const auto lon = rounded(mn::stable::atan2(v.y,v.x)/degree,1e9);
        coordinates.append(QJsonArray{lat,lon,s.terrain ? rounded(h,1e8) : 0.});
        sum += h;
    }
    if (!(sum/rows - s.dem.sample(f.lat,f.lon) >= .15)) return {};
    coordinates.append(coordinates.first());
    return {{"coordinates",coordinates},{"source",s.demName},{"resolution_km",s.dem.resolutionKm()}};
}

// Solve the two tiny least-squares problems in a fixed reduction order.
// A platform BLAS or a randomized fallback for a near-degenerate rim can
// move a leader far enough to change the entire collision cascade.
template<size_t N>
struct Fit {
    std::array<std::array<double,N+1>,N> matrix{};
    void add(const std::array<double,N> &row) {
        for (size_t i=0;i<N;++i) {
            for (size_t j=0;j<N;++j) matrix[i][j]+=row[i]*row[j];
            matrix[i][N]+=row[i];
        }
    }
    bool solve(std::array<double,N> &solution) {
        for (size_t i=0;i<N;++i) {
            size_t pivot=i;
            for (size_t j=i+1;j<N;++j)
                if (std::abs(matrix[j][i])>std::abs(matrix[pivot][i])) pivot=j;
            if (std::abs(matrix[pivot][i])<1e-12) return false;
            if (pivot!=i) std::swap(matrix[pivot],matrix[i]);
            const auto divisor=matrix[i][i];
            for (size_t k=i;k<=N;++k) matrix[i][k]/=divisor;
            for (size_t j=0;j<N;++j) {
                if (j==i) continue;
                const auto factor=matrix[j][i];
                for (size_t k=i;k<=N;++k) matrix[j][k]-=factor*matrix[i][k];
            }
        }
        for (size_t i=0;i<N;++i) solution[i]=matrix[i][N];
        return true;
    }
};

std::optional<QPointF> fitEllipse(QPolygonF &polygon) {
    if (polygon.size()<6) return {};
    const bool closed=length(polygon.front()-polygon.back())<1e-6;
    const auto n=polygon.size()-closed;
    QPointF origin;
    for (int i=0;i<n;++i) origin+=polygon[i];
    origin/=n;
    const auto box=polygon.boundingRect();
    const double scale=.5*std::max(box.width(),box.height());
    if (scale<1e-6) return {};

    // First recover the center in local coordinates from the general conic.
    Fit<5> first;
    for (int i=0;i<n;++i) {
        const auto p=(polygon[i]-origin)/scale;
        const double x=p.x(), y=p.y();
        first.add({x*x,2*x*y,y*y,x,y});
    }
    std::array<double,5> a;
    if (!first.solve(a)) return {};
    const double det=a[0]*a[2]-a[1]*a[1];
    if (!(det>1e-12)) return {};
    const QPointF center=origin+QPointF(a[1]*a[4]-a[2]*a[3],a[1]*a[3]-a[0]*a[4])*(scale/(2*det));
    if (!box.contains(center)) return {};

    // Then fit only the centered quadratic part. Radial projection preserves
    // each point's phase and horizon flag, even on a partially hidden rim.
    Fit<3> second;
    for (int i=0;i<n;++i) {
        const auto p=(polygon[i]-center)/scale;
        const double x=p.x(), y=p.y();
        second.add({x*x,2*x*y,y*y});
    }
    std::array<double,3> b;
    if (!second.solve(b) || !(b[0]>0 && b[0]*b[2]>b[1]*b[1])) return {};
    QPolygonF fitted;
    fitted.reserve(polygon.size());
    for (const auto &point : std::as_const(polygon)) {
        const auto p=(point-center)/scale;
        const double x=p.x(), y=p.y();
        const double norm=b[0]*x*x+2*b[1]*x*y+b[2]*y*y;
        if (!(norm>1e-12)) return {};
        fitted << center+(point-center)/std::sqrt(norm);
    }
    if (closed) fitted.back()=fitted.front();
    polygon=std::move(fitted);
    return center;
}

std::optional<QPointF> centroid(const QPolygonF &polygon) {
    double area = 0;
    QPointF weighted;
    for (int i = 1; i < polygon.size(); ++i) {
        const QPointF a = polygon[i-1] - polygon.front(), b = polygon[i] - polygon.front();
        double cross = a.x()*b.y()-a.y()*b.x();
        area += cross;
        weighted += (a+b)*cross;
    }
    if (std::abs(area) < 1e-6) return {};
    return polygon.front() + weighted/(3*area);
}

QPointF rimCenter(const Settings &s, const Feature &f, QPointF anchor) {
    if (!s.terrain || !crater(f) || f.diameter < 35) return anchor;
    QPolygonF polygon;
    for (auto v : savedRim(s,f)) {
        auto p = s.project(v);
        if (!p) return anchor;
        polygon << *p;
    }
    if (polygon.size() < 6 || length(polygon.front()-polygon.back()) > .01) return anchor;
    const QRectF bounds = polygon.boundingRect();
    auto center = centroid(polygon);
    if (!center) return anchor;
    if (!s.trace) center = fitEllipse(polygon).value_or(*center);
    if (center && std::min(bounds.width(),bounds.height())>.1 &&
        length(*center-anchor) < std::max({8.,bounds.width(),bounds.height()})) return *center;
    return anchor;
}

QPainterPath outline(const Settings &s, const Feature &f) {
    if (s.artistic() || !s.style["crater_outlines"].toBool(true) || !crater(f) || f.diameter < 35) return {};
    auto coordinates = savedRim(s,f);
    if (coordinates.isEmpty()) {
        const Ring ring(f);
        const double h = featureAltitude(s,f);
        for (int i=0; i<=96; ++i) {
            const double theta=i*(360.*degree/96.);
            const auto tangent=ring.north*mn::stable::cos(theta)+ring.east*mn::stable::sin(theta);
            const auto v=ring.center*mn::stable::cos(ring.angle)+tangent*mn::stable::sin(ring.angle);
            // Like a stored rim, every catalogue vertex is a latitude and
            // longitude on the reference sphere, with the feature elevation.
            const auto lat=mn::stable::asin(std::clamp(v.z,-1.,1.))*(1/degree);
            const auto lon=mn::stable::atan2(v.y,v.x)*(1/degree);
            coordinates << surface(lat,lon)*(1+h/radius);
        }
    }
    QPolygonF polygon;
    QList<bool> facing;
    for (auto v : coordinates) {
        auto p = s.project(v);
        facing << p.has_value();
        // Include the entire projected ellipse in the fit but never draw a
        // shortcut across a hidden portion of the lunar limb.
        double denom = 1 - radius/s.camera.g[12]*v.dot(s.camera.axis(0));
        polygon << snap(p.value_or(s.camera.pixel({v.dot(s.camera.axis(3))/denom,
                                                   -v.dot(s.camera.axis(6))/denom})));
    }
    auto box = polygon.boundingRect();
    if (std::min(box.width(),box.height()) < 1.6*s.tiers[1] ||
        std::max(box.width(),box.height()) < .055*s.shortSide) return {};
    if (!s.trace) fitEllipse(polygon);
    QPainterPath path;
    for (int i = 0; i < polygon.size(); ++i) {
        if (!facing[i]) continue;
        if (i == 0 || !facing[i-1]) path.moveTo(snap(polygon[i]));
        else path.lineTo(snap(polygon[i]));
    }
    return path;
}

// The score uses only a few percentiles. Select the same two order
// statistics as a full sort, including the original linear interpolation.
double percentile(std::vector<double> &values, double fraction) {
    if (values.empty()) return 0;
    const double index = fraction*(values.size()-1);
    const auto lower = values.begin()+size_t(index);
    std::nth_element(values.begin(),lower,values.end());
    const double part=index-std::floor(index);
    if (part==0) return *lower;
    const auto upper=std::min_element(lower+1,values.end());
    return *lower + part*(*upper-*lower);
}

template<class F>
void sampleGround(const Settings &s, const Feature &f, QPointF anchor, F visit) {
    const double r = std::max(4.,std::min(.08*s.shortSide,f.diameter*s.scale/(2*radius)*1.12));
    for (int y=-6; y<=6; ++y) for (int x=-6; x<=6; ++x)
        if (x*x+y*y<=36) visit(snap(anchor + QPointF(x,y)*(r/6)));
}

// The photo mask is intentionally smoothed and reduced. A label needs the
// original pixels instead: even a narrow sunlit rim can identify a dark pit.
double featureLightness(const Settings &s, const Feature &f, QPointF anchor, double altitude,
                        std::vector<double> &samples) {
    samples.clear();
    auto sample = [&](QPointF p) {
        const int x = int(std::clamp(std::nearbyint(p.x()),0.,s.frame.width()-1));
        const int y = int(std::clamp(std::nearbyint(p.y()),0.,s.frame.height()-1));
        const uchar *px = s.photo.constScanLine(y)+4*x;
        samples.push_back(std::nearbyint(.299*px[0]+.587*px[1]+.114*px[2]));
    };
    sampleGround(s,f,anchor,sample);
    const double ground = percentile(samples,.8);
    if (!crater(f)) return ground;
    samples.clear();
    Ring(f).sample(s,altitude,{.85,1.,1.15},[&](QPointF p,double){sample(p);});
    return samples.size()>=12 ? std::max(ground,percentile(samples,.8)) : ground;
}

// Keep the high-frequency residual separate from overall contrast so textured
// highlands do not displace an isolated crater on an otherwise smooth mare.
struct Photometry {
    // Reflowing the same photograph often changes type size or the set of
    // candidates without changing a single sampled pixel. Keep just those
    // scalar observations, never a QImage, a DEM, or a catalogue pointer.
    struct Observation {
        double lat=0, lon=0, diameter=0, altitude=0;
        QPointF anchor;
        bool isCrater=false;
        double prominence=-1, lightness=-1;
    };
    struct Observations {
        qint64 imageKey;
        QSizeF frame;
        Camera camera;
        QHash<QString,Observation> entries;
        explicit Observations(const Settings &s)
            : imageKey(s.photo.cacheKey()), frame(s.frame.size()), camera(s.camera) {}
        bool matches(const Settings &s) const {
            const auto &c=s.camera;
            return imageKey==s.photo.cacheKey() && frame==s.frame.size() && camera.g==c.g && camera.m==c.m &&
                   camera.k==c.k && camera.k2==c.k2 && camera.scale==c.scale &&
                   camera.center.x()==c.center.x() && camera.center.y()==c.center.y();
        }
    };
    std::shared_ptr<Observations> observations;
    int step=1, width=0, height=0;
    std::vector<double> gray, samples, residuals;
    std::unique_ptr<double,decltype(&mn_free)> noise{nullptr,mn_free};
    double bright=16;
    explicit Photometry(const Settings &s) {
        // A worker has at most one reusable photo. A nested rebuild obtains
        // independent storage, even if it happens to use the same picture.
        thread_local std::shared_ptr<Observations> last;
        if (!last || last.use_count()!=1 || !last->matches(s) || last->entries.size()>16384)
            last=std::make_shared<Observations>(s);
        observations=last;
    }

    Observation &observation(const Feature &f,QPointF anchor,double altitude) {
        auto &record=observations->entries[f.id];
        if (record.lat!=f.lat || record.lon!=f.lon || record.diameter!=f.diameter ||
            record.altitude!=altitude || record.anchor.x()!=anchor.x() ||
            record.anchor.y()!=anchor.y() || record.isCrater!=crater(f))
            record={f.lat,f.lon,f.diameter,altitude,anchor,crater(f)};
        return record;
    }

    void prepare(const QImage &image) {
        step = (std::max(image.width(),image.height())+1599)/1600;
        width = (image.width()+step-1)/step;
        height = (image.height()+step-1)/step;
        gray.resize(size_t(width)*height);
        std::vector<double> background;
        background.reserve(size_t((width+7)/8)*((height+7)/8));
        for (int y = 0; y < height; ++y) {
            auto row = image.constScanLine(y*step);
            for (int x = 0; x < width; ++x) {
                auto px = row+4*x*step;
                double value = (px[0]+px[1]+px[2])/3.;
                gray[y*width+x] = value;
                if (x%8==0 && y%8==0) background.push_back(value);
            }
        }
        bright = std::max(16.,percentile(background,.95));
        // Reuse the Gaussian output for residuals instead of allocating a
        // third double image (up to 1600 x 1600 x 8 bytes).
        noise.reset(mn_gaussian_f64(gray.data(),width,height,1.2));
        if (noise)
            for (size_t i=0;i<gray.size();++i) noise.get()[i]=std::abs(gray[i]-noise.get()[i]);
        samples.reserve(3*97);
        residuals.reserve(3*97);
    }

    int index(QPointF p) const {
        auto x = int(std::clamp(std::nearbyint(p.x()/step),0.,double(width-1)));
        auto y = int(std::clamp(std::nearbyint(p.y()/step),0.,double(height-1)));
        return y*width+x;
    }

    double prominence(const Settings &s, const Feature &f, QPointF anchor, double altitude) {
        auto &cached=observation(f,anchor,altitude);
        if (cached.prominence>=0) return cached.prominence;
        if (gray.empty()) prepare(s.photo);
        samples.clear();
        residuals.clear();
        if (crater(f)) {
            Ring(f).sample(s,altitude,{.4,.7,1.,1.3,1.6,2.},[&](QPointF p,double factor){
                const int j = index(p);
                if (factor <= 1) samples.push_back(gray[j]);
                else if (noise) residuals.push_back(noise.get()[j]);
            });
            if (residuals.size() < 12) residuals.clear();
        }
        if (samples.size() < 12) {
            samples.clear();
            sampleGround(s,f,anchor,[&](QPointF p){
                int j = index(p);
                samples.push_back(gray[j]);
                if (noise && !crater(f)) residuals.push_back(noise.get()[j]);
            });
        }
        const double low = percentile(samples,.1);
        const double contrast = std::min(1.,(percentile(samples,.9)-low)/bright);
        const double score=2.5*contrast/(1+12*percentile(residuals,.8)/bright);
        if (noise) cached.prominence=score;
        return score;
    }

    double lightness(const Settings &s,const Feature &f,QPointF anchor) {
        const double altitude=featureAltitude(s,f);
        auto &cached=observation(f,anchor,altitude);
        if (cached.lightness<0) cached.lightness=featureLightness(s,f,anchor,altitude,samples);
        return cached.lightness;
    }
};

QList<Candidate> ranked(const Settings &s, Photometry &values, const QList<Feature> &features) {
    const auto filter = s.style["kind"];
    const bool all = filter.isUndefined() || filter == "全部";
    QSet<QString> kinds;
    if (filter.isString()) kinds.insert(filter.toString());
    else for (const auto &k : filter.toArray()) kinds.insert(k.toString());
    const bool landing=s.style["show_landing_sites"].toBool();
    const double minimum=s.style["min_diameter"].toDouble(40);
    std::array<std::array<QList<Candidate>,16>,4> groups;
    for (const auto &f : features) {
        if (f.landing()) {
            if (!landing) continue;
        } else if (f.diameter<minimum || (!all && !kinds.contains(f.kind))) continue;
        const Vec direction = surface(f.lat,f.lon);
        const auto altitude=featureAltitude(s,f);
        auto p = s.project(direction*(1+altitude/radius));
        if (!p) continue;
        QPointF anchor = snap(rimCenter(s,f,*p));
        if (!s.contains(anchor)) continue;
        const auto edit = s.edits[f.id].toObject();
        const int tier = f.landing() || edit["force"].toBool() || edit.contains("position") ? 0
                       : commonNames.contains(f.name) ? 1 : satellite(f) ? 3 : 2;
        const double depth = rounded(std::max(0., direction.dot(s.camera.axis(0))),1e10);
        const double apparent = f.diameter*s.scale/radius*std::sqrt(depth);
        double score = values.prominence(s,f,anchor,altitude) + std::min(1., std::sqrt(apparent/std::max(6,s.tiers[1])));
        score += .4*std::sqrt(depth);
        if (f.kind=="Crater, craters") score += .4;
        int cell = std::min(3,int(4*anchor.x()/s.photo.width()))*4 + std::min(3,int(4*anchor.y()/s.photo.height()));
        groups[tier][cell].append({&f, edit, anchor, std::llround(score*1'000'000), depth});
    }
    QList<Candidate> result;
    std::array<int,16> used{};
    for (auto &tier : groups) {
        for (auto &cell : tier) {
            std::sort(cell.begin(),cell.end(),[](const Candidate &a,const Candidate &b) {
                if (a.score == b.score) return a.feature->id > b.feature->id;
                return a.score < b.score;
            });
        }
        // Merge the 16 priority queues with a soft per-region penalty.
        for (;;) {
            int choice = -1;
            qint64 best = std::numeric_limits<qint64>::min();
            for (int i = 0; i < 16; ++i) {
                if (tier[i].isEmpty()) continue;
                const qint64 score = tier[i].back().score-80'000LL*used[i];
                if (score > best) { choice = i; best = score; }
            }
            if (choice < 0) break;
            result.append(tier[choice].takeLast());
            if (!result.back().edit["hidden"].toBool()) ++used[choice];
        }
    }
    return result;
}
