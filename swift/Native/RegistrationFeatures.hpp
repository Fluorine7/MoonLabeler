// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Internal.hpp"
#include "TriangleIndex.hpp"
#include <algorithm>
#include <array>
#include <limits>
#ifdef _WIN32
#include <future>
#include <thread>
#endif
#if defined(__ARM_NEON) && defined(__ARM_FEATURE_DOTPROD)
#include <arm_neon.h>
#elif defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace mn::features {
#ifdef _WIN32
inline std::atomic_flag batchRunning=ATOMIC_FLAG_INIT;
#endif

// MinGW's OpenCV can be built without a parallel backend. Bound the fallback
// to one batch at a time and divide only independent output rows. Futures
// join even if cancellation or an exception interrupts a batch.
template<class Work>
void parallel(int count,int minimumBatch,const Work &work) {
    if(count<minimumBatch*2) {
        work(cv::Range(0,count));
        return;
    }
#ifdef _WIN32
    if(cv::getNumThreads()==1) {
        const int threads=std::min({6,int(std::thread::hardware_concurrency()),count/minimumBatch});
        if(threads>1 && !batchRunning.test_and_set(std::memory_order_acquire)) {
            struct Release { ~Release(){batchRunning.clear(std::memory_order_release);} } release;
            std::array<std::future<void>,5> jobs;
            int first=0;
            for(int i=1;i<threads;++i) {
                const int stop=count*i/threads;
                try { jobs[i-1]=std::async(std::launch::async,work,cv::Range(first,stop)); }
                catch(const std::system_error &) { break; }
                first=stop;
            }
            work(cv::Range(first,count));
            for(auto &job:jobs)if(job.valid())job.get();
            return;
        }
    }
#endif
    cv::parallel_for_(cv::Range(0,count),work);
}

// OpenCV's SIFT rounds each descriptor bin to 0..255 even for CV_32F.
// Request those exact bytes directly to reduce memory traffic.
inline auto sift(double contrast) {
    return cv::SIFT::create(10000,3,contrast,10,1.6,CV_8U);
}

// Squared L2 over 128 bins is at most 8,323,200. Integer accumulation
// gives the same exact sum regardless of the SIMD width or reduction order.
inline int squaredDistance(const uint8_t *a,const uint8_t *b) {
#if defined(__ARM_NEON) && defined(__ARM_FEATURE_DOTPROD)
    auto sum=vdupq_n_u32(0);
    for(int i=0;i<128;i+=16) {
        const auto d=vabdq_u8(vld1q_u8(a+i),vld1q_u8(b+i));
        sum=vdotq_u32(sum,d,d);
    }
    return int(vaddvq_u32(sum));
#elif defined(__SSE2__) || defined(_M_X64)
    const auto zero=_mm_setzero_si128();
    auto sum=zero;
    for(int i=0;i<128;i+=16) {
        const auto x=_mm_loadu_si128(reinterpret_cast<const __m128i *>(a+i));
        const auto y=_mm_loadu_si128(reinterpret_cast<const __m128i *>(b+i));
        const auto d=_mm_or_si128(_mm_subs_epu8(x,y),_mm_subs_epu8(y,x));
        const auto lo=_mm_unpacklo_epi8(d,zero),hi=_mm_unpackhi_epi8(d,zero);
        sum=_mm_add_epi32(sum,_mm_add_epi32(_mm_madd_epi16(lo,lo),_mm_madd_epi16(hi,hi)));
    }
    sum=_mm_add_epi32(sum,_mm_srli_si128(sum,8));
    return _mm_cvtsi128_si32(_mm_add_epi32(sum,_mm_srli_si128(sum,4)));
#else
    int sum=0;
    for(int i=0;i<128;++i){const int d=a[i]-b[i];sum+=d*d;}
    return sum;
#endif
}

#if defined(__ARM_NEON) && defined(__ARM_FEATURE_DOTPROD)
#include "RegistrationDot.inl"
#elif defined(__SSE2__) || defined(_M_X64)
#include "RegistrationSSE.inl"
#endif

inline std::vector<cv::DMatch> directed(const cv::Mat &a,const cv::Mat &b,double ratio,MNTask *task) {
    CV_Assert(a.type()==CV_8U && b.type()==CV_8U && a.cols==128 && b.cols==128);
#if defined(__ARM_NEON) && defined(__ARM_FEATURE_DOTPROD)
    if(a.rows>=1024 && b.rows>=32)return directedDot(a,b,ratio,task);
#elif defined(__SSE2__) || defined(_M_X64)
    if(a.rows>=128 && b.rows>=128)return directedSse2(a,b,ratio,task);
#endif
    std::vector<cv::DMatch> matches(a.rows);
    parallel(a.rows,std::max(16,100000/b.rows),[&](const cv::Range &rows) {
        for(int i=rows.start;i<rows.end;++i) {
            if((i-rows.start)%16==0)check(task);
            int index=-1,first=std::numeric_limits<int>::max(),second=first;
            const auto *query=a.ptr<uint8_t>(i);
            for(int j=0;j<b.rows;++j) {
                const int distance=squaredDistance(query,b.ptr<uint8_t>(j));
                if(distance<second) {
                    if(distance<first){second=first;first=distance;index=j;}
                    else second=distance;
                }
            }
            // Keep the same square-root rounding and strict ratio as NORM_L2.
            const float distance=std::sqrt(float(first));
            if(distance<ratio*std::sqrt(float(second)))matches[i]=cv::DMatch(i,index,distance);
        }
    });
    check(task);
    return matches;
}

// Only a photograph descriptor reached by a passing forward match can
// contribute a reverse match.
inline std::vector<cv::DMatch> symmetric(const std::vector<cv::KeyPoint> &keypoints,
                                         const cv::Mat &reference,const cv::Mat &photo,
                                         double ratio,MNTask *task) {
    std::vector<cv::DMatch> result;
    if(reference.rows<2 || photo.rows<2)return result;
    check(task);
    const auto forward=directed(reference,photo,ratio,task);
    std::vector<int> rows(photo.rows,-1);
    int count=0;
    for(const auto &match:forward)
        if(match.trainIdx>=0 && rows[match.trainIdx]<0)rows[match.trainIdx]=count++;
    if(!count)return result;
    cv::Mat queries(count,photo.cols,photo.type());
    for(int i=0;i<photo.rows;++i)
        if(rows[i]>=0)photo.row(i).copyTo(queries.row(rows[i]));
    const auto reverse=directed(queries,reference,ratio,task);
    for(const auto &match:forward)
        if(match.trainIdx>=0 && reverse[rows[match.trainIdx]].trainIdx==match.queryIdx)result.push_back(match);
    // SIFT sorts its unique keypoints spatially, but retainBest subsequently
    // partitions them using std::nth_element. The unspecified partition order
    // would change which points RANSAC samples for a given seed. Restoring
    // the native spatial order only for mutual matches avoids reordering the
    // much larger descriptor arrays.
    auto spatial=[&](const cv::DMatch &a,const cv::DMatch &b) {
        const auto &x=keypoints[a.queryIdx],&y=keypoints[b.queryIdx];
        if(x.pt.x!=y.pt.x)return x.pt.x<y.pt.x;
        if(x.pt.y!=y.pt.y)return x.pt.y<y.pt.y;
        if(x.size!=y.size)return x.size>y.size;
        return x.angle<y.angle;
    };
    if(!std::is_sorted(result.begin(),result.end(),spatial))std::sort(result.begin(),result.end(),spatial);
    return result;
}

} // namespace mn::features
