// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../../swift/Native/RegistrationFeatures.hpp"
#include <opencv2/flann/miniflann.hpp>
#include <QScopedValueRollback>
#include <QtTest/QtTest>
#include <atomic>
#include <cstring>

inline void testRegistrationMatches() {
    // The same seed used to select different KD-tree split axes on Windows
    // and macOS. A small search budget makes the divergence visible.
    {
        QScopedValueRollback<cv::RNG> restore(cv::theRNG());
        cv::setRNGSeed(0);
        cv::RNG values(12345);
        cv::Mat points(1000,5,CV_32F),indices,distances;
        for (int i=0;i<5000;++i) points.ptr<float>()[i]=float(values.next()&255);
        cv::flann::Index tree(points,cv::flann::KDTreeIndexParams(4));
        cv::Mat query(1,5,CV_32F,cv::Scalar(10));
        tree.knnSearch(query,indices,distances,2,cv::flann::SearchParams(8));
        QCOMPARE(indices.at<int>(0,0),582);
        QCOMPARE(indices.at<int>(0,1),692);
        QCOMPARE(distances.at<float>(0,0),6828.f);
        QCOMPARE(distances.at<float>(0,1),7302.f);
    }
    // The two crater searches use different neighbour counts and budgets.
    // The larger forest splits into parallel jobs. Tied descriptors must
    // keep FLANN's ordering, and the following search must see the same RNG.
    const auto compareTrees=[](int rows,int k,int checks) {
        QScopedValueRollback<cv::RNG> restore(cv::theRNG());
        cv::RNG values(713);
        cv::Mat train(rows,5,CV_32F),query(37,5,CV_32F);
        for (auto *m:{&train,&query})
            for (int i=0;i<m->rows;++i)
                for (int j=0;j<5;++j)
                    m->at<float>(i,j)=float(int(values.next()&4095)-2048)/4096.f;
        for (int i=1;i<rows;i+=8) train.row(i-1).copyTo(train.row(i));
        train.row(0).copyTo(query.row(0));

        cv::Mat expected,expectedDistances,actual,distances;
        cv::setRNGSeed(371);
        cv::flann::Index tree(train,cv::flann::KDTreeIndexParams(4));
        tree.knnSearch(query,expected,expectedDistances,k,cv::flann::SearchParams(checks));
        const auto state=cv::theRNG().state;
        cv::setRNGSeed(371);
        mn::features::triangleNeighbours(train,query,k,checks,actual,distances,nullptr);
        QCOMPARE(cv::theRNG().state,state);
        QCOMPARE(actual.type(),CV_32S);
        QCOMPARE(distances.type(),CV_32F);
        QVERIFY(actual.size()==expected.size() && distances.size()==expectedDistances.size());
        for (int i=0;i<query.rows;++i) {
            QVERIFY(std::memcmp(actual.ptr(i),expected.ptr(i),k*sizeof(int))==0);
            QVERIFY(std::memcmp(distances.ptr(i),expectedDistances.ptr(i),k*sizeof(float))==0);
        }

        const std::atomic_bool cancelled{true};
        cv::Mat unusedIndices,unusedDistances;
        mn::features::triangleNeighbours(train,query,k,checks,unusedIndices,unusedDistances,&cancelled);
        QVERIFY(unusedIndices.empty() && unusedDistances.empty());
        QCOMPARE(cv::theRNG().state,state);
    };
    compareTrees(1000,8,64);
    compareTrees(65537,128,512);
    // A tiny catalogue after a larger one must not depend on the previous
    // search's thread-local FLANN queue capacity.
    compareTrees(8,8,64);
    compareTrees(31,8,64);
    // Strided, unaligned rows, a partial final tile and the large-input path.
    cv::Mat source(1031,141,CV_8U),train(193,139,CV_8U);
    cv::RNG rng(15926);
    rng.fill(source,cv::RNG::UNIFORM,0,256);
    rng.fill(train,cv::RNG::UNIFORM,0,256);
    auto a=source.colRange(5,133),b=train.colRange(3,131);
    a.row(0).setTo(0);
    for(int j:{3,4}) { b.row(j).setTo(0); b.ptr(j)[0]=j+1; } // 4/5 exactly at threshold
    a.row(1).setTo(255);
    for(int j:{7,8}) { b.row(j).setTo(255); b.ptr(j)[0]=251; } // same distance across SIMD lanes
    a.row(2).setTo(127);
    for(int j:{33,37}) { b.row(j).setTo(127); b.ptr(j)[0]=126; } // same lane, different row
    b.row(b.rows-1).copyTo(a.row(a.rows-1));

    const double ratios[]={.8,std::nextafter(.8,1.),1.,1.01};
    std::vector<std::vector<cv::DMatch>> actual;
    for(double ratio:ratios)actual.push_back(mn::features::directed(a,b,ratio,nullptr));
    QCOMPARE(actual[0][0].trainIdx,-1);
    QCOMPARE(actual[1][0].trainIdx,3);
    QCOMPARE(actual[2][1].trainIdx,-1);
    QCOMPARE(actual[3][1].trainIdx,7);
    QCOMPARE(actual[3][2].trainIdx,33);
    QCOMPARE(actual[0].back().trainIdx,b.rows-1);

    for(int i=0;i<a.rows;++i) {
        int first=std::numeric_limits<int>::max(),second=first,index=-1;
        for(int j=0;j<b.rows;++j) {
            int sum=0;
            for(int k=0;k<128;++k) {
                const int d=int(a.ptr(i)[k])-int(b.ptr(j)[k]);
                sum+=d*d;
            }
            if(sum<first) { second=first; first=sum; index=j; }
            else if(sum<second)second=sum;
        }
        const float distance=std::sqrt(float(first));
        for(size_t r=0;r<actual.size();++r) {
            const bool pass=distance<ratios[r]*std::sqrt(float(second));
            const auto &match=actual[r][i];
            QCOMPARE(match.queryIdx,pass?i:-1);
            QCOMPARE(match.trainIdx,pass?index:-1);
            if(pass)QVERIFY(std::memcmp(&match.distance,&distance,sizeof(float))==0);
        }
    }
    MNTask stop;
    stop.cancelled=true;
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,mn::features::directed(a,b,.8,&stop));
}
