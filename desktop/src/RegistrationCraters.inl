// SPDX-License-Identifier: GPL-3.0-or-later
// The search rectangle is independent of the surface filter. Zooming to a
// caption, inset or circular sky edge must not turn it into a crater.
struct LunarSurface {
    cv::Mat mask;
    double sx,sy;
    explicit LunarSurface(const Frame &photo) {
        const double factor=std::min(1.,800./photo.extent());
        const int w=std::max(1,nearestEven(photo.width()*factor)), h=std::max(1,nearestEven(photo.height()*factor));
        sx=double(w)/photo.width();
        sy=double(h)/photo.height();
        mask.create(h,w,CV_8U);
        Error error{};
        if (!mn_photo_surface(photo.pixels(),photo.width(),photo.height(),4,photo.mask(),
                              mask.ptr<uchar>(),w,h,error.data())) {
            if (error[0]) fail(ui(QString::fromUtf8(error.data())));
            mask.release();
        }
    }

    bool surrounds(const MNCandidate &candidate) const {
        if (mask.empty()) return false;
        const double angle=candidate.angle*degree, ct=mn::stable::cos(angle), st=mn::stable::sin(angle);
        const double margin=std::max(3.,candidate.minor*.15);
        int hits=0;
        for (int i=0;i<64;++i) {
            const double phase=360*degree*i/64;
            const double a=(candidate.major+margin)*mn::stable::cos(phase), b=(candidate.minor+margin)*mn::stable::sin(phase);
            const int x=nearestEven((candidate.x+a*ct-b*st)*sx), y=nearestEven((candidate.y+a*st+b*ct)*sy);
            if (x>=0 && y>=0 && x<mask.cols && y<mask.rows && mask.at<uchar>(y,x)) ++hits;
        }
        return hits>=.6*64;
    }
};

// A close-up can contain one crater larger than the normal Edge Drawing limit.
// Follow long arcs at low resolution and verify the whole ellipse against the
// nearest Canny edge normals, including directions outside the proposing arc.
QList<MNCandidate> largeRims(const Frame &photo, int bottom, double minimum, double maximum, MNTask *task) {
    QList<MNCandidate> result;
    if (bottom<=0 || bottom>photo.height() || maximum<.2*std::min(photo.width(),bottom)) return result;
    const auto small=photo.reduced(600,{0,0,photo.width(),bottom});
    const int w=small.width(),h=small.height();
    if (std::min(w,h)<32) return result;
    const double sx=double(w)/photo.width(),sy=double(h)/bottom;
    cv::Mat sample;
    cv::cvtColor(cv::Mat(h,w,CV_8UC4,const_cast<uchar *>(small.pixels())),sample,cv::COLOR_RGBA2GRAY);
    cv::Mat excluded;
    if (small.mask()) {
        cv::Mat allowed;
        cv::erode(cv::Mat(h,w,CV_8U,const_cast<uchar *>(small.mask())),allowed,cv::Mat::ones(7,7,CV_8U));
        cv::compare(allowed,0,excluded,cv::CMP_EQ);
    }
    for (double sigma : {1.3,2.}) {
        checkpoint(task);
        cv::Mat smooth,edges,gx,gy,labels,distances;
        cv::GaussianBlur(sample,smooth,{},sigma);
        cv::Canny(smooth,edges,10,25);
        if (!excluded.empty()) edges.setTo(0,excluded);
        const int count=cv::countNonZero(edges);
        if (!count) continue;
        cv::distanceTransform(255-edges,distances,labels,cv::DIST_L2,3,cv::DIST_LABEL_PIXEL);
        cv::Sobel(smooth,gx,CV_32F,1,0);
        cv::Sobel(smooth,gy,CV_32F,0,1);
        std::vector<cv::Point2d> gradients(count+1);
        for (int y=0;y<h;++y)
            for (int x=0;x<w;++x) if (edges.at<uchar>(y,x)) {
                cv::Point2d g(gx.at<float>(y,x),gy.at<float>(y,x));
                gradients[labels.at<int>(y,x)]=g*(1/std::max(1e-6,cv::norm(g)));
            }
        auto consider=[&](const cv::Point *arc,int length) {
            if (length<std::max(60.,std::min(w,h)*.2)) return;
            checkpoint(task);
            const auto ellipse=cv::fitEllipse(cv::Mat(length,1,CV_32SC2,const_cast<cv::Point *>(arc)));
            const double cx=ellipse.center.x,cy=ellipse.center.y;
            const double a=ellipse.size.width/2.,b=ellipse.size.height/2.,angle=ellipse.angle*degree;
            if (!std::isfinite(cx+cy+a+b+angle) || std::min(a,b)<=0 || std::min(a,b)<.35*std::max(a,b) ||
                (a+b)/2<std::min(w,h)*.2 || std::max(a,b)>std::max(w,h)*.5) return;
            const double ct=mn::stable::cos(angle),st=mn::stable::sin(angle);
            const double dx=mn::stable::hypot(a*ct,b*st),dy=mn::stable::hypot(a*st,b*ct);
            if (cx-dx<2 || cx+dx>=w-2 || cy-dy<2 || cy+dy>=h-2) return;
            std::array<bool,24> phases{};
            int close=0;
            for (int j=0;j<length;++j) {
                const double x=arc[j].x-cx,y=arc[j].y-cy;
                const double u=(x*ct+y*st)/a,v=(y*ct-x*st)/b;
                if (std::abs(mn::stable::hypot(u,v)-1)<=.06) ++close;
                phases[int(std::floor(mn::stable::atan2(v,u)*12/CV_PI)+24)%24]=true;
            }
            if (close<.8*length || std::count(phases.begin(),phases.end(),true)<6) return;
            std::array<int,8> sectors{};
            int outside=0,sky=0,hits=0;
            for (int j=0;j<144;++j) {
                const double u=mn::stable::cos(j*CV_PI/72),v=mn::stable::sin(j*CV_PI/72);
                const int x=nearestEven(cx+a*u*ct-b*v*st),y=nearestEven(cy+a*u*st+b*v*ct);
                const int ox=nearestEven(cx+1.1*(x-cx)),oy=nearestEven(cy+1.1*(y-cy));
                if (ox>=0 && oy>=0 && ox<w && oy<h) {
                    ++outside;
                    if (sample.at<uchar>(oy,ox)<15) ++sky;
                }
                const cv::Point2d radial(u*ct/a-v*st/b,u*st/a+v*ct/b);
                const auto &normal=gradients[labels.at<int>(y,x)];
                if (distances.at<float>(y,x)<=2.5 && std::abs(radial.dot(normal))>.75*cv::norm(radial)) {
                    ++hits;
                    ++sectors[j/18];
                }
            }
            if ((outside>=72 && sky>.7*outside) || hits<.6*144 ||
                std::count_if(sectors.begin(),sectors.end(),[](int n){return n>=8;})<6) return;
            const auto [major,minor,theta]=mn::stable::ellipse(a,b,sx,sy,ct,st);
            const double support=hits/144.;
            if ((major+minor)/2<minimum || (major+minor)/2>maximum) return;
            MNCandidate c{cx/sx,cy/sy,major,minor,theta,support,support,support,3};
            if (photo.accepts(c,bottom)) result.append(c);
        };
        std::vector<std::vector<cv::Point>> contours;
        cv::findContours(edges,contours,cv::RETR_LIST,cv::CHAIN_APPROX_NONE);
        std::stable_sort(contours.begin(),contours.end(),[](const auto &a,const auto &b){return a.size()>b.size();});
        if (contours.size()>32) contours.resize(32);
        for (const auto &arc : contours) {
            consider(arc.data(),int(arc.size()));
            for (int length : {80,160,320}) if (int(arc.size())>=length*3/2)
                for (int j=0;j+length<=int(arc.size());j+=length/2) consider(arc.data()+j,length);
        }
    }
    std::stable_sort(result.begin(),result.end(),[](const auto &a,const auto &b){return a.score>b.score;});
    return result;
}
