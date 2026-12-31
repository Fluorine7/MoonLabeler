// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside mn::features on ARM with dot-product instructions.
inline std::vector<cv::DMatch> directedDot(const cv::Mat &a,const cv::Mat &b,double ratio,MNTask *task) {
    check(task);
    const auto norm=[](const uint8_t *p) {
        auto sum=vdupq_n_u32(0);
        for(int k=0;k<128;k+=16) {
            const auto x=vld1q_u8(p+k);
            sum=vdotq_u32(sum,x,x);
        }
        return vaddvq_u32(sum);
    };
    // Interleave each group of 16 train descriptors by 4-byte words.
    // Padded rows contain zeros and a norm >= any initial minimum.
    constexpr uint32_t infinity=std::numeric_limits<int>::max();
    const int count=(b.rows+15)/16*16;
    std::vector<uint32_t> norms(count,infinity);
    std::vector<uint8_t> packed(size_t(count)*128);
    for(int j=0;j<b.rows;++j) {
        if(j%256==0)check(task);
        const auto *src=b.ptr<uint8_t>(j);
        norms[j]=norm(src);
        auto *dst=packed.data()+size_t(j/16)*2048+(j%16)*4;
        for(int k=0;k<128;k+=4)std::memcpy(dst+k*16,src+k,4);
    }
    struct Nearest {
        uint32x4_t best=vdupq_n_u32(infinity),second=best,index=best;
    };
    std::vector<cv::DMatch> result(a.rows);
    // Schedule whole tiles. Some OpenCV backends invoke the callback once per index.
    parallel((a.rows+3)/4,std::max(4,25000/b.rows),[&](const cv::Range &tiles) {
        for(int t=tiles.start;t<tiles.end;++t) {
            if((t-tiles.start)%4==0)check(task);
            const int i=4*t;
            const uint8_t *src[4];
            uint32_t normsA[4];
            Nearest top[4];
            for(int q=0;q<4;++q) {
                src[q]=a.ptr<uint8_t>(std::min(i+q,a.rows-1));
                normsA[q]=norm(src[q]);
            }
            for(int j=0;j<count;j+=16) {
                uint32x4_t dot[4][4]={};
                const auto *train=packed.data()+size_t(j)*128;
                for(int k=0;k<128;k+=16) {
                    uint8x16_t x[4];
                    for(int q=0;q<4;++q)x[q]=vld1q_u8(src[q]+k);
                    for(int u=0;u<4;++u) {
                        const auto *p=train+k*16+u*16;
                        for(int q=0;q<4;++q) {
                            auto &s=dot[q][u];
                            s=vdotq_laneq_u32(s,vld1q_u8(p),x[q],0);
                            s=vdotq_laneq_u32(s,vld1q_u8(p+64),x[q],1);
                            s=vdotq_laneq_u32(s,vld1q_u8(p+128),x[q],2);
                            s=vdotq_laneq_u32(s,vld1q_u8(p+192),x[q],3);
                        }
                    }
                }
                for(int u=0;u<4;++u) {
                    const auto ids=vaddq_u32(vdupq_n_u32(j+4*u),uint32x4_t{0,1,2,3});
                    const auto n=vld1q_u32(norms.data()+j+4*u);
                    for(int q=0;q<4;++q) {
                        // |a-b|² = |a|² + |b|² - 2(a·b), exact in 32 bits.
                        const auto d=vsubq_u32(vaddq_u32(n,vdupq_n_u32(normsA[q])),vshlq_n_u32(dot[q][u],1));
                        auto &v=top[q];
                        v.index=vbslq_u32(vcltq_u32(d,v.best),ids,v.index);
                        v.second=vminq_u32(v.second,vmaxq_u32(v.best,d));
                        v.best=vminq_u32(v.best,d);
                    }
                }
            }
            for(int q=0;q<4 && i+q<a.rows;++q) {
                // Restore the first index in original row order for tied minima.
                uint32_t best=infinity,next=infinity,index=infinity;
                const auto &v=top[q];
                for(int lane=0;lane<4;++lane) {
                    const uint32_t d=v.best[lane],id=v.index[lane];
                    if(d<best || (d==best && id<index)) {
                        next=std::min(best,uint32_t(v.second[lane]));
                        best=d;
                        index=id;
                    } else next=std::min(next,d);
                }
                const float distance=std::sqrt(float(best));
                if(distance<ratio*std::sqrt(float(next)))result[i+q]=cv::DMatch(i+q,int(index),distance);
            }
        }
    });
    check(task);
    return result;
}
