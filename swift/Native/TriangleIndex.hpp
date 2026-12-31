// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <opencv2/core.hpp>

namespace mn { namespace features {
// Built alongside the pinned FLANN implementation in desktop/cmake/opencv.
void triangleNeighbours(const cv::Mat &train, const cv::Mat &query, int k, int checks,
                        cv::Mat &indices, cv::Mat &distances, const std::atomic_bool *cancelled);
}}
