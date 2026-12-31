// SPDX-License-Identifier: GPL-3.0-or-later
// SIFT only needs the Gaussian layers of a single octave at detection.
// MoonDifference computes DoG samples directly from their source layers.
const int n = nOctaveLayers;
size_t offset = 0;
gpyr.resize(nOctaves * (n + 3));
keypoints.clear();
for (int octave = 0; octave < nOctaves; ++octave)
{
    std::vector<Mat> g(n + 3);
    const bool split = useWorkspace && splitLast && octave == 0;
    if (useWorkspace)
    {
        // Keep descriptor layers 1..3 at the front. Base, 4 and 5 expire
        // after detection. The next six planes need at most 6/4 of one
        // full plane, even when a dimension is odd.
        if (split) g.reserve(8); // Extra headers for kernel and source band.
        const size_t count = base.total();
        for (int i = 1; i <= n; ++i)
            g[i] = plane(base.size(), offset + (i-1)*count);
        g[n+1] = plane(base.size(), offset + (n+1)*count);
        const Size last(base.cols, split ? base.rows/2 : base.rows);
        g[n+2] = plane(last, offset + (n+2)*count);
        offset += n * count;
    }
    buildGaussianPyramid(base, g, 1);
    base.release();
    CV_Assert(g[0].type() == CV_32FC1);
    std::vector<KeyPoint> local;
    if (split)
    {
        // Layer five is only needed as the upper neighbour. The image
        // border leaves room for four extra rows on each side of the seam.
        const int half = g[5].rows, halo = SIFT_IMG_BORDER - 1;
        CV_Assert(g.size() == 7);
        const int threshold = cvFloor(0.5 * contrastThreshold / n * 255 * SIFT_FIXPT_SCALE);
        TLSDataAccumulator<std::vector<KeyPoint> > bins;
        for (int part = 0; part < 2; ++part)
        {
            const int first = part ? half : SIFT_IMG_BORDER;
            const int stop = part ? 2*half-SIFT_IMG_BORDER : half;
            const int y = part ? half-halo : halo;
            moonGaussTiles<13>(g[4], g[5], g[6].ptr<float>(), y);
            // Pair the upper neighbour with the corresponding source view.
            g.push_back(g[4].rowRange(y, y+half));
            // Keep the three scales of each row range on the same worker.
            parallel_for_(Range(first,stop), [&](const Range& range) {
                for (int layer = 1; layer <= n; ++layer)
                    findScaleSpaceExtremaComputer(0, layer, threshold, layer, int(g[4].step1()), g[4].cols,
                        n, contrastThreshold, edgeThreshold, sigma, g, g, bins)(range);
            });
            g.pop_back();
        }
        std::vector<std::vector<KeyPoint>*> chunks;
        bins.gather(chunks);
        for (const auto *chunk : chunks) local.insert(local.end(), chunk->begin(), chunk->end());
    }
    else findScaleSpaceExtrema(g, g, local);
    g[0].release();
    g[n+1].release();
    g[n+2].release();
    const float factor = float(1 << octave);
    for (auto &point : local)
    {
        // Restoring the power-of-two scale is exact. Keep the fractional
        // layer bits and apply the feature limit only after the global sort.
        point.octave += octave;
        point.pt *= factor;
        point.size *= factor;
    }
    keypoints.insert(keypoints.end(), local.begin(), local.end());
    if (octave + 1 < nOctaves)
    {
        const Size smaller(g[n].cols / 2, g[n].rows / 2);
        base = plane(smaller, offset + n * size_t(smaller.width) * smaller.height);
        resize(g[n], base, smaller, 0, 0, INTER_NEAREST);
    }
    if (_descriptors.needed())
        for (int i = 1; i <= n; ++i)
            gpyr[octave * (n + 3) + i] = g[i];
}
