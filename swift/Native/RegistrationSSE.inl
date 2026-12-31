// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside mn::features on x86 with SSE2.
inline std::vector<cv::DMatch> directedSse2(const cv::Mat &a,const cv::Mat &b,double ratio,MNTask *task) {
    check(task);
    // Keep train rows in their original layout. Only their squared norms
    // are shared across jobs, using four additional bytes per descriptor.
    const uint8_t zeroes[128]={};
    std::vector<int> norms(b.rows);
    for(int j=0;j<b.rows;++j) {
        if(j%512==0)check(task);
        norms[j]=squaredDistance(b.ptr<uint8_t>(j),zeroes);
    }
    struct Nearest {
        int norm,index=-1,best=std::numeric_limits<int>::max(),second=best;
    };
    std::vector<cv::DMatch> result(a.rows);
    parallel((a.rows+3)/4,std::max(4,25000/b.rows),[&](const cv::Range &tiles) {
        for(int t=tiles.start;t<tiles.end;++t) {
            if((t-tiles.start)%4==0)check(task);
            const int i=4*t;
            const auto zero=_mm_setzero_si128();
            Nearest top[4];
            __m128i bins[16][4];
            for(int q=0;q<4;++q) {
                const auto *src=a.ptr<uint8_t>(std::min(i+q,a.rows-1));
                top[q].norm=squaredDistance(src,zeroes);
                for(int k=0;k<8;++k) {
                    const auto x=_mm_loadu_si128(reinterpret_cast<const __m128i *>(src+16*k));
                    bins[2*k][q]=_mm_unpacklo_epi8(x,zero);
                    bins[2*k+1][q]=_mm_unpackhi_epi8(x,zero);
                }
            }
            for(int j=0;j<b.rows;++j) {
                // Each train row is loaded and widened once for four queries.
                const auto *train=b.ptr<uint8_t>(j);
                __m128i sums[4]={};
                for(int k=0;k<8;++k) {
                    const auto y=_mm_loadu_si128(reinterpret_cast<const __m128i *>(train+16*k));
                    const auto lo=_mm_unpacklo_epi8(y,zero),hi=_mm_unpackhi_epi8(y,zero);
                    for(int q=0;q<4;++q) {
                        const auto x=_mm_madd_epi16(lo,bins[2*k][q]);
                        const auto z=_mm_madd_epi16(hi,bins[2*k+1][q]);
                        sums[q]=_mm_add_epi32(sums[q],_mm_add_epi32(x,z));
                    }
                }
                for(int q=0;q<4;++q) {
                    auto &x=top[q];
                    const auto s=_mm_add_epi32(sums[q],_mm_srli_si128(sums[q],8));
                    const int dot=_mm_cvtsi128_si32(_mm_add_epi32(s,_mm_srli_si128(s,4)));
                    // |a-b|² = |a|² + |b|² - 2(a·b), exact in 32 bits.
                    const int d=x.norm+norms[j]-2*dot;
                    if(d<x.second) {
                        if(d<x.best){x.second=x.best;x.best=d;x.index=j;}
                        else x.second=d;
                    }
                }
            }
            for(int q=0;q<4 && i+q<a.rows;++q) {
                const auto &x=top[q];
                const float d=std::sqrt(float(x.best));
                if(d<ratio*std::sqrt(float(x.second)))result[i+q]=cv::DMatch(i+q,x.index,d);
            }
        }
    });
    check(task);
    return result;
}
