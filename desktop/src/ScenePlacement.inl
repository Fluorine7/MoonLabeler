// SPDX-License-Identifier: GPL-3.0-or-later
// All layout geometry is in photo pixels. A caption's reserved rectangle can
// be larger than its ink: dragging a path across the limb may flatten it.

double cross(QPointF p,QPointF q) {return p.x()*q.y()-p.y()*q.x();}

struct RimEdge {
    QPointF offset, direction;
    double numerator;
    RimEdge(QPointF start,QPointF end,QPointF anchor)
        : offset(start-anchor), direction(end-start), numerator(cross(offset,direction)) {}
};

template<class F>
void visitRimEdges(const Label &label,F fn) {
    const int n=label.rim.elementCount();
    if (n<2) return;
    QPointF start=label.rim.elementAt(0);
    for (int i=1;i<n;++i) {
        const auto end=label.rim.elementAt(i);
        if (end.isLineTo()) fn(RimEdge(start,end,label.anchor));
        start=end;
    }
}

QLineF leaderTo(const Label &label, const QRectF &box, const std::vector<RimEdge> *rim=nullptr) {
    const QPointF a = label.anchor;
    QPointF b(std::clamp(a.x(),box.left(),box.right()),std::clamp(a.y(),box.top(),box.bottom()));
    if (a.x()>box.left() && a.x()<box.right() && a.y()>box.top() && a.y()<box.bottom()) {
        double best = infinity;
        for (auto p : {QPointF(box.left(),a.y()),QPointF(box.right(),a.y()),
                       QPointF(a.x(),box.top()),QPointF(a.x(),box.bottom())}) {
            const double d = length(p-a);
            if (d<best) { best=d; b=p; }
        }
    }
    const QPointF delta = b-a;
    const double distance = length(delta);
    if (distance<=3) return {a,a};
    if (label.rim.isEmpty()) return {a+delta*3/distance,b};

    // Exit at the last intersection with the projected crater rim. With a
    // caption inside a crater or a hidden arc there is no interior line.
    double outer = -1;
    auto intersect=[&](const RimEdge &edge) {
        const double denom=cross(delta,edge.direction);
        if (std::abs(denom)<1e-10) return;
        // A radial line can pass exactly through a shared vertex. Both
        // adjacent edges must not reject it due to round-off in u.
        const double u=cross(edge.offset,delta)/denom;
        if (u < -1e-12 || u > 1+1e-12) return;
        const double t=edge.numerator/denom;
        if (t>=0 && t<=1) outer=std::max(outer,t);
    };
    if (rim) {
        for (const auto &edge : *rim) intersect(edge);
    } else visitRimEdges(label,intersect);
    return {outer<0 ? b : a+delta*outer,b};
}

const Lettering &shapeOf(const Label &label) {
    return label.curved ? label.caption->curved : label.caption->flat;
}

void positionLabel(Label &label, QPointF position, const Camera &camera) {
    label.position=position;
    const auto &c = *label.caption;
    label.curved = !c.curved.runs.isEmpty();
    for (const auto &run : c.curved.runs) {
        if (run.text.trimmed().isEmpty()) continue;
        const double pad = c.haloWidth/2;
        const auto t=glyphTransform(run,position);
        for (double x : {-pad,run.advance+pad}) for (double y : {-run.size-pad,run.size*.25+pad}) {
            if (!camera.inverse(t.map(QPointF(x,y)))) label.curved=false;
        }
        if (!label.curved) break;
    }
    label.bounds = shapeOf(label).box.translated(position);
    label.leader = leaderTo(label,label.bounds);
    label.placed = true;
}

bool cuts(const QLineF &line, const QRectF &rect) {
    double lo = 0, hi = 1;
    for (const auto &[p,q] : std::array<std::pair<double,double>,4>{{
        {-line.dx(),line.x1()-rect.left()}, {line.dx(),rect.right()-line.x1()},
        {-line.dy(),line.y1()-rect.top()}, {line.dy(),rect.bottom()-line.y1()}}}) {
        if (std::abs(p)<1e-12) {
            if (q<0) return false;
        } else if (p<0) lo = std::max(lo,q/p);
        else hi = std::min(hi,q/p);
        if (lo>=hi) return false;
    }
    return hi>1e-5 && lo<1-1e-5;
}

bool crosses(const QLineF &a, const QLineF &b) {
    auto side=[](const QLineF &line,QPointF p){
        return line.dx()*(p.y()-line.y1())-line.dy()*(p.x()-line.x1());
    };
    return side(a,b.p1())*side(a,b.p2()) < -1e-8 && side(b,a.p1())*side(b,a.p2()) < -1e-8;
}

QRectF expanded(const QRectF &r, double padding) {
    return r.adjusted(-padding,-padding,padding,padding);
}

void updateClearance(const QRectF &a,const QRectF &b,double &clear) {
    const auto dx=std::max({0.,b.left()-a.left()-a.width(),a.left()-b.left()-b.width()});
    if (dx>=clear) return;
    const auto dy=std::max({0.,b.top()-a.top()-a.height(),a.top()-b.top()-b.height()});
    if (dy<clear) clear=std::min(clear,length({dx,dy}));
}

struct Option {
    QRectF rect;
    QLineF line;
    QRectF area() const {
        return {QPointF(std::min({rect.left(),line.x1(),line.x2()}),
                        std::min({rect.top(),line.y1(),line.y2()})),
                QPointF(std::max({rect.right(),line.x1(),line.x2()}),
                        std::max({rect.bottom(),line.y1(),line.y2()}))};
    }
};

struct Request {
    int id;
    const Label &label;
    std::shared_ptr<Caption> caption;
    bool force, important, region;
    double distance;
    QRectF marker;
    // The three relocation passes score the same geometry against different
    // neighbors. Cache the expensive directional rim intersections once.
    std::optional<std::vector<Option>> local, extended;

    Request(int i,const Label &l,const Settings &s,const Candidate &item,std::shared_ptr<Caption> draft)
        : id(i), label(l), caption(std::move(draft)), force(item.edit["force"].toBool()),
          important(l.pathLabel || l.landing || commonNames.contains(item.feature->name)),
          region(l.pathLabel || caption->region) {
        const auto &f = *item.feature;
        distance = crater(f) ? std::min(.12*s.shortSide,std::max(4.,f.diameter*s.scale/(2*radius)))
                            : std::min(1.3*l.fontSize,std::max(4.,f.diameter*s.scale/(4*radius)));
        if (s.art=="topographic") distance = std::max(4.,l.fontSize*.25);
        else if (caption->art) distance = std::min(distance,std::max(.6*l.fontSize,.025*s.shortSide));
        const double m = std::min(distance,std::max(4.,.45*caption->reserve.height()));
        marker = snap(QRectF(l.anchor-QPointF(m,m),QSizeF(m*2,m*2)));
    }
    QPointF simple() const {
        const auto &c=*caption;
        if (label.manual) return label.position;
        return c.preferred.value_or(label.anchor+QPointF(distance+8,-c.reserve.height()/2)-c.reserve.topLeft());
    }

    const std::vector<Option> &choices(double gap, const QRectF &frame, bool wider) {
        auto &cache = wider ? extended : local;
        if (cache) return *cache;
        auto &options = cache.emplace();
        const auto &c = *caption;
        const auto a = label.anchor;
        const auto size = c.reserve.size();
        // Up to 16 direction probes and 48 candidate leaders share the
        // same contour. Release the segment table as soon as choices exist.
        std::vector<RimEdge> rim;
        if (!label.rim.isEmpty()) {
            rim.reserve(label.rim.elementCount());
            visitRimEdges(label,[&](const RimEdge &edge){rim.push_back(edge);});
        }
        auto add = [&](QPointF corner) {
            const QRectF rect(snap(corner),size);
            if (rect.left()<gap || rect.top()<gap || rect.right()>frame.width()-gap ||
                rect.bottom()>frame.height()-gap) return;
            const bool centered = c.preferred || (region && rect.contains(a));
            options.push_back({rect,centered ? QLineF(a,a) : leaderTo(label,rect,&rim)});
        };
        if (c.preferred) {
            add(*c.preferred+c.reserve.topLeft());
            return options;
        }
        options.reserve(49);
        if (region && !wider) add(a-QPointF(size.width(),size.height())/2);
        static const auto directions = [] {
            std::array<QPointF,16> result;
            int index=0;
            for (double angle : {45.,-45.,135.,-135.,0.,180.,90.,-90.,
                                 22.5,-22.5,157.5,-157.5,67.5,-67.5,112.5,-112.5})
                result[index++]={mn::stable::cos(angle*degree),mn::stable::sin(angle*degree)};
            return result;
        }();
        std::array<double,16> edges;
        edges.fill(distance);
        if (!label.rim.isEmpty()) {
            double outer = 0;
            for (int j=0; j<label.rim.elementCount(); ++j)
                outer=std::max(outer,2*length(QPointF(label.rim.elementAt(j))-a));
            for (int j=0; j<16; ++j) {
                QLineF line=leaderTo(label,{a+directions[j]*outer,QSizeF(0,0)},&rim);
                if (!line.isNull()) edges[j]=length(line.p1()-a);
            }
        }
        auto shift=[](double d,double extent) {return d<-.1 ? extent : d>.1 ? 0. : extent/2;};
        for (double extra : wider ? std::array<double,3>{4.,7.,11.} : std::array<double,3>{0.,1.,2.5}) {
            for (int j=0; j<16; ++j) {
                const QPointF d = directions[j];
                add(a+d*(edges[j]+gap+extra*gap)-
                    QPointF(shift(d.x(),size.width()),shift(d.y(),size.height())));
            }
        }
        return options;
    }
};

// One index covers names, markers and leaders. A moved name replaces its
// previous cells. Each query visits an entry only once, even across many cells.
class Placement {
    struct Entry {
        Option option;
        QRectF marker;
        bool obstacle = false;
        unsigned visited = 0;
        QRectF area() const {
            if (obstacle) return option.rect;
            return option.rect.isEmpty() ? marker : option.area().united(marker);
        }
    };
    QRectF frame;
    double gap, cell;
    int columns, rows;
    std::vector<std::vector<int>> buckets;
    std::vector<Entry> entries;
    unsigned stamp = 0;

    template<class F> void cells(const QRectF &box, F fn) {
        if (box.isEmpty()) return;
        auto tile = [&](double x,int count) { return int(std::clamp(x/cell,0.,count-1.)); };
        const int x0=tile(box.left(),columns), x1=tile(box.right(),columns);
        const int y0=tile(box.top(),rows), y1=tile(box.bottom(),rows);
        for (int y=y0; y<=y1; ++y) for (int x=x0; x<=x1; ++x)
            fn(buckets[y*columns+x]);
    }
    template<class F> void visit(QRectF area,F fn) {
        ++stamp;
        bool done=false;
        cells(area,[&](const auto &bucket){
            if (done) return;
            for (int i : bucket) {
                Entry &entry=entries[i];
                if (entry.visited==stamp) continue;
                entry.visited=stamp;
                if (fn(i,entry)) {done=true; break;}
            }
        });
    }
    void set(int i,Entry next) {
        auto &e=entries[i];
        cells(e.area(),[&](auto &bucket){
            auto it=std::find(bucket.begin(),bucket.end(),i);
            if (it!=bucket.end()) { *it=bucket.back(); bucket.pop_back(); }
        });
        e=next;
        cells(e.area(),[&](auto &bucket){bucket.push_back(i);});
    }
    static constexpr qint64 blocked=std::numeric_limits<qint64>::max();
    qint64 cost(const Request &request,const Option &candidate,qint64 best) {
        const auto &rect=candidate.rect;
        const auto &line=candidate.line;
        double clear=3*gap;
        auto leaderCost=[&]{return 45*std::llround(256*length(line.p2()-line.p1()));};
        // No subsequent neighbor can increase clearance or subtract a
        // conflict. An exact tie already belongs to the earlier direction.
        const qint64 penalty=best==blocked ? 0 : leaderCost();
        if (best!=blocked && penalty-80*std::llround(256*clear)>=best) return blocked;
        const auto padded=expanded(rect,.65*gap), edge=expanded(rect,1.), near=expanded(rect,.3*gap);
        int conflicts=0;
        visit(expanded(candidate.area(),clear),[&](int i,const Entry &entry) {
            const auto &old=entry.option;
            if (i!=request.id && !old.rect.isEmpty()) {
                conflicts+=padded.intersects(old.rect);
                if (conflicts && !request.force) return true;
                conflicts+=cuts(line,expanded(old.rect,1.));
                if (!entry.obstacle) {
                    conflicts+=cuts(old.line,edge);
                    conflicts+=crosses(line,old.line);
                }
                if (conflicts && !request.force) return true;
                updateClearance(rect,old.rect,clear);
            }
            if (!entry.marker.isEmpty() && (i!=request.id || !request.region)) {
                conflicts+=near.intersects(entry.marker);
                if (i!=request.id) {
                    conflicts+=cuts(line,entry.marker);
                    updateClearance(rect,entry.marker,clear);
                }
            }
            return conflicts && !request.force;
        });
        if (conflicts && !request.force) return blocked;
        // Preserve the 0.45 / 0.8 weighting in 1/256-pixel units. Exactly
        // tied candidates retain their original compass order on every CPU.
        return conflicts*25'600'000'000LL+(best==blocked ? leaderCost() : penalty)-80*std::llround(256*clear);
    }
public:
    int placed = 0;
    Placement(const Settings &s,const Map &map,int capacity)
        : frame(s.frame), gap(std::max(5.,s.tiers[1]*(s.art=="topographic" ? .8 : .4))),
          cell(std::max({96.,gap*12,frame.width()/96,frame.height()/96})),
          columns(1+int(frame.width()/cell)), rows(1+int(frame.height()/cell)),
          buckets(columns*rows),entries(capacity+2) {
        set(capacity,{{snap(map.legendRect()),{}},{},true});
        set(capacity+1,{{snap(map.overviewRect()),{}},{},true});
    }
    bool centerBlocked(const Request &r) {
        bool blocked=false;
        const auto area=expanded(r.marker,.3*gap);
        visit(area,[&](int,const Entry &e){
            if (!e.option.rect.isEmpty() && (area.intersects(e.option.rect) ||
                (!e.obstacle && cuts(e.option.line,r.marker)))) blocked=true;
            return blocked;
        });
        return blocked;
    }
    const QRectF &rect(const Request &r) const { return entries[r.id].option.rect; }
    void mark(const Request &r) { set(r.id,{{},r.marker}); }
    void fix(const Request &r) {
        const auto &l = r.label;
        const auto box = r.caption->reserve.translated(l.position);
        const auto line = l.pathLabel ? QLineF(l.anchor,l.anchor) : leaderTo(l,box);
        set(r.id,{{box,line},r.marker});
        ++placed;
    }
    bool choose(Request &r) {
        qint64 best=blocked;
        const Option *choice=nullptr;
        for (bool wider : {false,true}) {
            for (const auto &option : r.choices(gap,frame,wider)) {
                const qint64 score=cost(r,option,best);
                if (score<best) {best=score; choice=&option;}
            }
            if (choice || !r.important || r.label.pathLabel) break;
        }
        if (!choice || rect(r)==choice->rect) return false;
        if (rect(r).isEmpty()) ++placed;
        set(r.id,{*choice,r.marker});
        return true;
    }
    void group(const std::vector<Request *> &requests) {
        for (int pass=0; pass<3; ++pass) {
            bool moved=false;
            for (auto *r : requests) moved |= choose(*r);
            if (!moved) break;
        }
    }
    void initial(std::vector<Request> &pool) {
        std::vector<Request *> priority, ordinary;
        for (auto &r : pool) {
            if (r.label.manual) fix(r);
            else if (r.important || r.force) {
                mark(r);
                priority.push_back(&r);
            }
        }
        group(priority);
        for (auto &r : pool) {
            if (r.label.manual || r.important || r.force || centerBlocked(r)) continue;
            mark(r);
            ordinary.push_back(&r);
        }
        group(ordinary);
        // Only the centers that actually received captions protect space now.
        for (auto &r : pool) if (rect(r).isEmpty()) set(r.id,{});
        for (auto &r : pool) if (rect(r).isEmpty()) refill(r);
    }
    void refill(Request &r) {
        if (!r.force && centerBlocked(r)) return;
        mark(r);
        if (!choose(r)) set(r.id,{});
    }
};

void arrange(Settings &s, const QList<Candidate> &candidates, const QJsonObject &paths,
             const Map &map, QList<Label> &labels, QJsonObject &generatedRims, QSet<QString> &attempted,
             Photometry &values) {
    if (candidates.isEmpty()) return;
    CaptionFont font(s);
    const int maximum = std::clamp(s.style["max_labels"].toInt(200),1,1000);
    const bool optimize = s.style["optimize_layout"].toBool(true);
    Placement layout(s,map,int(candidates.size()));
    std::vector<Request> pool;
    if (optimize) pool.reserve(std::min(maximum,int(candidates.size())));
    bool filling=false;
    labels.reserve(candidates.size()); // Requests refer to labels in the initial pool.
    auto finish = [&](const Request &r) {
        auto &label=labels[r.id];
        const auto &box=layout.rect(r);
        if (optimize && box.isEmpty()) {
            // Keep omitted names in the checklist without retaining their paths.
            label.rim={};
            return;
        }
        const auto &f=*candidates[r.id].feature;
        const QPointF position=!optimize || label.manual ? r.simple() : box.topLeft()-r.caption->reserve.topLeft();
        // Trace only sufficiently large, actually placed craters. Failed
        // traces are not retried during subsequent passes of this rebuild.
        if (s.trace && !label.rim.isEmpty() && !s.rims.contains(f.id) && !attempted.contains(f.id)) {
            attempted.insert(f.id);
            const auto record=traceRim(s,f);
            if (!record.isEmpty()) {
                generatedRims.insert(f.id,record);
                s.rims.insert(f.id,record);
            }
        }
        glyphPaths(r.caption->flat,*r.caption,font);
        if (!r.caption->curved.runs.isEmpty()) glyphPaths(r.caption->curved,*r.caption,font);
        label.caption=r.caption;
        positionLabel(label,position,s.camera);
        label.lightScore=values.lightness(s,f,label.anchor);
    };
    auto initial = [&] {
        layout.initial(pool);
        for (const auto &r : pool) finish(r);
        pool.clear();
        filling=true;
    };
    // Process the first budget together. Then consume reserves lazily, without
    // letting a lower-ranked candidate displace any of the earlier placements.
    for (int i=0; i<candidates.size(); ++i) {
        const auto &item=candidates[i];
        const auto &f=*item.feature;
        const bool hidden=item.edit["hidden"].toBool();
        if (!hidden && layout.placed>=maximum) continue;
        auto &l=labels.emplaceBack();
        l.id=f.id;
        l.anchor=item.anchor;
        l.hidden=hidden;
        l.manual=item.edit.contains("position");
        l.landing=f.landing();
        l.position=l.manual ? point(item.edit["position"]) : l.anchor;
        if (hidden) {
            l.text=item.edit["text"].toString(f.display(s.language));
            continue;
        }
        auto caption=buildCaption(s,item,paths,font,l);
        l.rim=outline(s,f);
        if (!optimize) {
            finish(Request(i,l,s,item,std::move(caption)));
            ++layout.placed;
        } else if (!filling) {
            pool.emplace_back(i,l,s,item,std::move(caption));
            if (int(pool.size())==maximum) initial();
        } else {
            Request r(i,l,s,item,std::move(caption));
            layout.refill(r);
            finish(r);
        }
    }
    if (!pool.empty()) initial();
}
