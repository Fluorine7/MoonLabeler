// SPDX-License-Identifier: GPL-3.0-or-later
// Included in Registration.cpp. Every pose is expressed on the original image unless
// explicitly transformed to a bounded working image for a native match.

struct PoseEvidence {
    Refinement fit;
    int count;
    double coverage;
    bool cameraOnly;
};

bool certifiedTerrain(const Agreement &dense, int points, const Refinement &fit) {
    if (dense.light>=.6 && dense.accepts(points,fit.coverage)) return true;
    if (dense.light<.5 || dense.detail<.5 || points<80 || fit.heldOut<80 || fit.coverage<.25 ||
        fit.after>1.5 || fit.after>.75*fit.before || fit.before-fit.after<.5) return false;
    for (const auto &entry : fit.details["validation_folds"].toArray())
        if (entry.toObject()["after_px"].toDouble()>2.5) return false;
    return true;
}

std::optional<PoseEvidence> alignTerrain(const Frame &work, const QImage &rendered, const Camera &camera,
                                         const Elevation &dem, bool relief, bool cameraOnly, MNTask *task) {
    Match match;
    Error err{};
    const bool matched=mn_local_matches(rendered.constBits(),work.pixels(),work.width(),work.height(),work.mask(),
                                        task,&match,err.data());
    checkpoint(task);
    if (!matched) return {};
    Samples from,to,vertices;
    const int count=std::min(1000,match.count);
    from.reserve(2*count);
    to.reserve(2*count);
    vertices.reserve(3*count);
    for (int i=0; i<count; ++i) {
        const int idx=count==1 ? i : i*(match.count-1)/(count-1);
        const auto p=sample(match.source,idx), q=sample(match.target,idx);
        if (distance(p,q)>=25) continue;
        auto vertex=relief ? terrainPoint(camera,p,dem) : camera.inverse(p);
        if (!vertex) continue;
        append(from,p);
        append(to,q);
        vertices.insert(vertices.end(),{vertex->x,vertex->y,vertex->z});
    }
    checkpoint(task);
    auto update=refine(camera,work.image.size(),from,to.data(),1.25,vertices.data(),cameraOnly);
    // A rejected camera-only adjustment leaves the rendered reference and
    // all observations unchanged. The joint fit can use exactly those pairs.
    if (!update && cameraOnly) {
        checkpoint(task);
        cameraOnly=false;
        update=refine(camera,work.image.size(),from,to.data(),1.25,vertices.data(),false);
    }
    if (!update) return {};
    return PoseEvidence{*update,int(from.size()/2),match.coverage,cameraOnly};
}

Candidate refineTerrain(const Frame &work,QSize original,const Solution &seed,const Elevation &dem,bool relief,
                        bool craterVerified, MNTask *task) {
    const double sx=double(work.width())/original.width(), sy=double(work.height())/original.height();
    const Matrix identity{1,0,0,0,1,0};
    auto camera=seed.camera;
    camera.m=compose({sx,0,0,0,sy,0},camera.m);
    auto reference=renderTerrain(dem,camera,work.image.size(),task,relief);
    auto update=alignTerrain(work,reference,camera,dem,relief,craterVerified,task);
    if (!update) return {};
    const auto before=agreement(luminance(reference),reference.size(),work,identity);
    if (before.light==-1) return {};
    reference=QImage();
    QImage fresh;
    if (update->cameraOnly) {
        // Refine the camera first. Once centroids are aligned, hold out independent
        // locations to decide whether a change in viewing geometry is warranted.
        const auto adjusted=update->fit.camera;
        auto aligned=renderTerrain(dem,adjusted,work.image.size(),task,relief);
        auto fit=alignTerrain(work,aligned,adjusted,dem,relief,false,task);
        if (fit) update=fit;
        else fresh=std::move(aligned);
    }
    const auto &fit=update->fit;
    const int count=update->count;
    if (fresh.isNull()) fresh=renderTerrain(dem,fit.camera,work.image.size(),task,relief);
    const auto after=agreement(luminance(fresh),fresh.size(),work,identity);
    if (after.light<before.light || after.detail<before.detail+.02) return {};
    if (!certifiedTerrain(after,count,fit)) return {};
    camera=fit.camera;
    camera.m=compose({1/sx,0,0,0,1/sy,0},camera.m);
    auto details=fit.details;
    details["relief_aware"]=relief;
    details["light_before_after"]=QJsonArray{before.light,after.light};
    details["detail_before_after"]=QJsonArray{before.detail,after.detail};
    details["light_correlation"]=after.light;
    details["detail_correlation"]=after.detail;
    details["score"]=count*(after.light+after.detail);
    auto result=solution(camera,seed.report["method"].toString()+" / spatially validated relief refinement",
                         fit.rms/std::min(sx,sy),count,update->coverage,details);
    result.report["texture_correlation"]=after.light;
    for (const auto *key : {"matched_names","crater_matches","candidate_count","reference_points"})
        if (seed.report.contains(key)) result.report[key]=seed.report[key];
    return result;
}

QList<int> searchWidths(const Frame &photo, const QList<Anchor> &known, const QList<MNCandidate> &rims) {
    Samples scales;
    QPointF center;
    for (qsizetype i=0; i<known.size(); ++i) {
        center+=known[i].target;
        for (qsizetype j=0; j<i; ++j) {
            const double model=distance(known[i].model,known[j].model);
            const double pixels=distance(known[i].target,known[j].target);
            if (model>1e-6 && pixels>=12) scales.push_back(pixels/model);
        }
    }
    if (scales.empty()) {
        for (const auto &anchor : known) {
            if ((anchor.feature->kind!="Crater, craters" && anchor.feature->kind!="Satellite Feature") ||
                anchor.feature->diameter<=0) continue;
            double nearest=INFINITY, scale=0;
            for (const auto &candidate : rims) {
                const auto offset=distance(anchor.target,{candidate.x,candidate.y});
                if (offset<=std::max(12.,candidate.major*.6) && offset<nearest) {
                    nearest=offset;
                    scale=candidate.major*2*radius/anchor.feature->diameter;
                }
            }
            if (scale>0) scales.push_back(scale);
        }
    }
    if (scales.empty()) return {160,320,80,640};
    std::sort(scales.begin(),scales.end());
    const double scale=.5*(scales[scales.size()/2]+scales[(scales.size()-1)/2]);
    const double extent=photo.extent()*radius/scale;
    center/=known.size();
    const double footprint=2*mn::stable::hypot(std::max(center.x(),photo.width()-center.x()),
                                        std::max(center.y(),photo.height()-center.y()))*radius/scale;
    Samples trials{.85*extent,1.1*extent,1.5*extent};
    if (footprint>trials.back()) trials.push_back(1.05*footprint);
    QList<int> widths;
    for (double width : trials) {
        const int value=nearestEven(std::clamp(width/10.,4.,420.))*10;
        if (!widths.contains(value)) widths.append(value);
    }
    return widths;
}

bool coversCenter(const Frame &work,const Matrix &matrix,QSize size) {
    cv::Mat covered;
    cv::warpAffine(cv::Mat(size.height(),size.width(),CV_8U,cv::Scalar(255)),covered,
                   cv::Mat(2,3,CV_64F,const_cast<double *>(matrix.data())),{work.width(),work.height()});
    int available=0, total=0;
    for (int y=nearestEven(work.height()*.08); y<nearestEven(work.height()*.93); ++y) {
        for (int x=nearestEven(work.width()*.05); x<nearestEven(work.width()*.95); ++x) {
            if (!work.included(x,y)) continue;
            ++total;
            if (covered.at<uchar>(y,x)>250) ++available;
        }
    }
    return total>0 && available>=total*.85;
}
double quality(const Solution &value) {
    return value.report["refinement"].toObject()["score"].toDouble();
}

Candidate terrainSearch(const Frame &photo, const Camera &reference, const Elevation &dem,
                        const QList<Anchor> &known, const QList<MNCandidate> &rims, MNTask *task,
                        const std::atomic_bool *craterFound=nullptr) {
    const auto superseded=[&] { return craterFound && craterFound->load(std::memory_order_relaxed); };
    const bool guided=!known.isEmpty();
    const auto work=photo.reduced(880);
    const double sx=double(work.width())/photo.width(), sy=double(work.height())/photo.height();
    auto prepared=prepare(work,task,true);
    if (!prepared || superseded()) return {};
    std::optional<Foreground> foreground;
    if (!guided) foreground.emplace(photo,work);
    QList<Solution> passed, pending;
    auto consider=[&](const Match &match,const Camera &view,QPoint origin,const QByteArray &gray,QSize size,int width) {
        if (match.count<(guided ? 24 : 12) || match.coverage<(guided ? .1 : .06)) return;
        const auto matrix=compose(match.affine(),{1,0,-double(origin.x()),0,1,-double(origin.y())});
        auto camera=view;
        camera.m=compose({1/sx,0,0,0,1/sy,0},compose(matrix,view.m));
        auto value=solution(camera,guided ? "LOLA / reference-point guided SIFT / JPL projection"
                                          : "LOLA terrain / symmetric SIFT / dense validation",
                            match.rms/std::min(sx,sy),match.count,match.coverage);
        if (guided) {
            value.report["reference_points"]=QJsonObject{{"search_width_km",width}};
            if (!consistent(value,known,photo.image.size()) || !coversCenter(work,matrix,size)) return;
        } else if (!foreground->inside(camera)) return;
        const auto dense=agreement(gray,size,work,matrix);
        if (match.count<18 && (match.coverage<.15 || dense.light<.6 || dense.detail<.35)) return;
        value.report["texture_correlation"]=dense.light;
        value.report["refinement"]=dense.evidence(match.count);
        if (dense.accepts(match.count,match.coverage)) passed.append(value);
        else if (guided ? match.count>=40 && match.coverage>=.18 && dense.light>=.4 && dense.detail>=.25
                        : match.coverage>=.08 && dense.light>=.25 && dense.detail>=.04)
            pending.append(value);
    };
    auto test=[&](const Camera &view,const cv::Mat &tile,QPoint origin,const QByteArray &gray,QSize size,int width=0) {
        checkpoint(task);
        Match best,other;
        if (!best.fitTerrain(tile,prepared,task,guided?&other:nullptr)) return;
        consider(best,view,origin,gray,size,width);
        if (other.count) consider(other,view,origin,gray,size,width);
    };
    auto view=reference;
    if (guided) {
        QPointF center;
        for (const auto &anchor : known) center+=anchor.model;
        center/=known.size();
        for (int width : searchWidths(photo,known,rims)) {
            const double scale=600*radius/width;
            view.m={scale,0,300-scale*center.x(),0,scale,300-scale*center.y()};
            const QSize size(600,600);
            auto gray=luminance(renderTerrain(dem,view,size,task));
            const cv::Mat image(size.height(),size.width(),CV_8U,gray.data());
            test(view,image,{},gray,size,width);
            // A field width is a prior, not additional independent evidence.
            // Evaluate both orientations before accepting this scale.
            if (!passed.isEmpty()) break;
        }
    } else {
        view.m=projection(4000);
        // Both terrain renderers emit R=G=B. SIFT and dense validation can
        // read the same gray samples. Release the RGBA atlas before SIFT
        // allocates its pyramids and pack just one channel per active tile.
        const QSize size(4000,4000);
        auto gray=luminance(renderTerrain(dem,view,size,task));
        const cv::Mat atlasGray(size.height(),size.width(),CV_8U,gray.data());
        for (int y : {0,1232,2464})
            for (int x : {0,1232,2464}) {
                checkpoint(task);
                if (superseded()) return {};
                // Skip dark or featureless tiles before making a contiguous copy.
                cv::Scalar mean,deviation;
                const auto tile=atlasGray(cv::Rect(x,y,1536,1536));
                cv::meanStdDev(tile,mean,deviation);
                if (deviation[0]<8) continue;
                test(view,tile,{x,y},gray,size);
            }
    }

    prepared.reset(); // Release the tile detector before refining any candidate.
    // A close runner-up in a different part of the Moon is a reason to reject,
    // even when the highest-scoring pose is otherwise plausible.
    const auto limit=photo.extent()*.08;
    const auto stronger=[](const Solution &a,const Solution &b) { return quality(a)>quality(b); };
    // Equal evidence retains the original scale, tile and handedness order.
    std::stable_sort(pending.begin(),pending.end(),stronger);
    std::stable_sort(passed.begin(),passed.end(),stronger);
    QList<Camera> tried;
    const Candidate coarse=passed.isEmpty() ? Candidate{} : passed.first();
    std::optional<Frame> refinementImage;
    auto improve=[&](const Solution &seed,bool relief) {
        checkpoint(task);
        if (!refinementImage) refinementImage=photo.reduced(1200);
        return refineTerrain(*refinementImage,photo.image.size(),seed,dem,relief,false,task);
    };
    for (const auto &candidate : std::as_const(pending)) {
        if (superseded()) return {};
        auto close=[&](const Camera &c) { return poseDifference(c,candidate.camera,photo.image.size())<=limit; };
        if (coarse && (quality(candidate)<=.8*quality(*coarse) || close(coarse->camera))) continue;
        if (std::any_of(tried.cbegin(),tried.cend(),close)) continue;
        tried.append(candidate.camera);
        auto refined=improve(candidate,true);
        if (refined && (guided ? refined->report["texture_correlation"].toDouble()>=.6 &&
                                  consistent(*refined,known,photo.image.size()) : foreground->inside(refined->camera)))
            passed.append(*refined);
        if (tried.size()>=2) break;
    }
    if (passed.isEmpty() || superseded()) return {};
    std::stable_sort(passed.begin(),passed.end(),stronger);
    auto best=passed.first();
    for (const auto &candidate : std::as_const(passed)) {
        if (quality(candidate)>.8*quality(best) && poseDifference(best.camera,candidate.camera,photo.image.size())>limit)
            fail(ui("存在多个接近的配准位置，请再确认一处地形参考点。",
                    "Ambiguous locations. Confirm another reference point."));
    }
    if ((!guided || best.report["matches"].toInt()>=40) &&
        !best.report["refinement"].toObject().contains("validation_after_px")) {
        auto refined=improve(best,false);
        if (refined && consistent(*refined,known,photo.image.size())) return refined;
    }
    return best;
}

// Bound retrieval to the illuminated photographic footprint. Detached captions and
// dark sky would otherwise dominate a crescent's downsampled working image.
QRect lunarCrop(const Frame &photo, const Limb &edge) {
    const LunarSurface surface(photo);
    if (surface.mask.empty()) return {};
    const auto box=cv::boundingRect(surface.mask);
    const double sx=1/surface.sx,sy=1/surface.sy;
    const double margin=std::max(4.,.025*edge[2]);
    return QRectF(box.x*sx-margin,box.y*sy-margin,box.width*sx+2*margin,box.height*sy+2*margin)
           .toAlignedRect().intersected(photo.image.rect());
}

Candidate certifyLimbSeed(const Frame &photo, const Camera &seed, const Limb &edge,
                          const double *evidence, MNTask *task) {
    const auto bounds=lunarCrop(photo,edge);
    if (bounds.isEmpty()) return {};
    const auto work=photo.reduced(1200,bounds);
    const double sx=double(work.width())/bounds.width(), sy=double(work.height())/bounds.height();
    Camera base=seed;
    base.m=compose({sx,0,-sx*bounds.x(),0,sy,-sy*bounds.y()},seed.m);
    auto original=[&](Camera camera) {
        camera.m=compose({1/sx,0,double(bounds.x()),0,1/sy,double(bounds.y())},camera.m);
        return camera;
    };
    const Elevation dem;
    const auto first=renderTerrain(dem,base,work.image.size(),task);
    Match initial;
    Error error{};
    if (!mn_local_matches(first.constBits(),work.pixels(),work.width(),work.height(),work.mask(),
                          task,&initial,error.data())) return {};
    Camera proposal;
    if (!mn_propose_view(base.g.data(),base.m.data(),initial.source,initial.target,initial.count,
                         work.width(),work.height(),proposal.g.data(),proposal.m.data(),error.data()) ||
        !agreesWithLimb(original(proposal),edge)) return {};

    // The first solution only retrieves correspondences. Re-express all new points in
    // the original ephemeris so the direction correction cannot accumulate.
    auto aligned=renderTerrain(dem,proposal,work.image.size(),task);
    Match fresh;
    if (!mn_local_matches(aligned.constBits(),work.pixels(),work.width(),work.height(),work.mask(),
                          task,&fresh,error.data())) return {};
    Samples source,target;
    for (int i=0; i<fresh.count; ++i) {
        auto v=proposal.inverse(sample(fresh.source,i));
        if (!v) continue;
        auto p=base.project(*v);
        if (!p) continue;
        append(source,*p);
        append(target,sample(fresh.target,i));
    }
    checkpoint(task);
    auto fit=refine(base,work.image.size(),source,target.data(),3);
    if (!fit || !agreesWithLimb(original(fit->camera),edge)) return {};
    const auto verified=renderTerrain(dem,fit->camera,work.image.size(),task);
    const Matrix identity{1,0,0,0,1,0};
    const auto before=agreement(luminance(first),first.size(),work,identity);
    const auto after=agreement(luminance(verified),verified.size(),work,identity);
    const int points=int(source.size()/2);
    if (before.light==-1 || after.light<before.light || after.detail<before.detail+.02 ||
        !certifiedTerrain(after,points,*fit)) return {};

    const double scale=std::min(sx,sy);
    QJsonArray checks;
    for (const auto &item : fit->details["validation_folds"].toArray()) {
        auto fold=item.toObject();
        for (const auto *key : {"before_px","after_px"}) fold[key]=fold[key].toDouble()/scale;
        checks.append(fold);
    }
    auto details=fit->details;
    details["validation_folds"]=checks;
    details["validation_before_px"]=fit->before/scale;
    details["validation_after_px"]=fit->after/scale;
    details["seed_albedo_correlation"]=evidence[0];
    details["seed_phase_correlation"]=evidence[1];
    details["light_before_after"]=QJsonArray{before.light,after.light};
    details["detail_before_after"]=QJsonArray{before.detail,after.detail};
    details["limb_fit_rms_px"]=edge[3];
    details["limb_samples"]=edge[4];
    auto out=solution(original(fit->camera),"lunar limb / spatially validated LOLA texture / JPL",
                      fit->rms/scale,points,fit->coverage,details);
    out.report["texture_correlation"]=after.detail;
    out.report["limb_inliers"]=int(edge[4]);
    return out;
}
