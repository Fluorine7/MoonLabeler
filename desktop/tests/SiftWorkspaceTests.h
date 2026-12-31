// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../../swift/Native/RegistrationFeatures.hpp"
#include <QtTest/QtTest>
#include <algorithm>
#include <cstring>
#include <vector>

inline void testSiftWorkspace() {
    struct Frame {
        const char *name;
        cv::Mat image, mask;
        std::vector<cv::KeyPoint> points;
        cv::Mat descriptors;
    };
    cv::RNG rng(2961);
    auto noise = [&](int rows, int cols) {
        cv::Mat image(rows,cols,CV_8UC1);
        rng.fill(image,cv::RNG::UNIFORM,0,256);
        return image;
    };
    auto fresh = [](const char *name, const cv::Mat &image, const cv::Mat &mask = {}) {
        Frame frame{name,image,mask,{},{}};
        mn::features::sift(.02)->detectAndCompute(image,mask,frame.points,frame.descriptors);
        return frame;
    };

    const auto odd = fresh("odd dimensions",noise(223,313));
    const auto other = fresh("different pixels and stride",noise(225,321)(cv::Rect(3,1,313,223)));
    const auto portrait = fresh("same area, different shape",noise(313,223));
    const auto compact = fresh("smaller workspace",noise(151,127));
    const auto small = fresh("small-image fallback",noise(55,61));
    cv::Mat mask(odd.image.size(),CV_8UC1,cv::Scalar(255));
    mask.rowRange(0,mask.rows/2).setTo(0);
    const auto masked = fresh("partial mask",odd.image,mask);
    const auto empty = fresh("no selected pixels",odd.image,cv::Mat::zeros(mask.size(),CV_8UC1));
    QVERIFY(!other.points.empty() && !portrait.points.empty() && !compact.points.empty() && !small.points.empty());
    QVERIFY(!masked.points.empty() && masked.points.size()<odd.points.size());
    QVERIFY(empty.points.empty() && empty.descriptors.empty());
    QCOMPARE(odd.descriptors.type(),CV_8UC1);
    QCOMPARE(odd.descriptors.cols,128);

    const auto sift = mn::features::sift(.02);
    std::vector<cv::KeyPoint> points;
    cv::Mat descriptors;
    auto compare = [&](const Frame &expected) {
        QVERIFY2(points.size()==expected.points.size(),expected.name);
        QCOMPARE(descriptors.rows,int(points.size()));
        if (points.empty()) {
            QVERIFY(descriptors.empty());
            return;
        }
        QCOMPARE(descriptors.rows,expected.descriptors.rows);
        QCOMPARE(descriptors.type(),expected.descriptors.type());
        QCOMPARE(descriptors.cols,expected.descriptors.cols);
        for (int i=0; i<descriptors.rows; ++i) {
            const auto &a=points[i], &b=expected.points[i];
            // Compare every field exactly, without relying on class padding.
            QVERIFY2(a.pt==b.pt && a.size==b.size && a.angle==b.angle && a.response==b.response &&
                     a.octave==b.octave && a.class_id==b.class_id,expected.name);
            QVERIFY2(std::memcmp(descriptors.ptr(i),expected.descriptors.ptr(i),
                                 descriptors.cols*descriptors.elemSize())==0,expected.name);
        }
    };

    // Reuse both the detector and its output objects. Exercise stale pixels,
    // dimension changes, mask removal and returning to a previous allocation.
    for (const auto *frame : {&compact,&odd,&odd,&other,&masked,&empty,&odd,&portrait,&compact,&small,&odd}) {
        sift->detectAndCompute(frame->image,frame->mask,points,descriptors);
        compare(*frame);
    }
    // The provided-keypoint path builds its own pyramid. An octave of -1
    // ensures compute() starts from the same doubled image as detection.
    QVERIFY(std::any_of(odd.points.begin(),odd.points.end(),
                        [](const cv::KeyPoint &p){ return (p.octave & 255)==255; }));
    sift->detect(odd.image,points);
    descriptors.release();
    sift->compute(odd.image,points,descriptors);
    compare(odd);
    sift->detectAndCompute(other.image,other.mask,points,descriptors);
    compare(other);
}
